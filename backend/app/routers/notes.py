"""Notes (comments) on a file within a group.

Concurrency policy, per the product decision, and the mirror image of the tag
policy:

* Anyone in the group may read notes and write new ones.
* **Only the author may edit or delete their own note.** The group owner is
  not exempt — ownership governs the group, not other people's words.
* Edits carry the version the client last read. If the note moved on in the
  meantime (the same author editing from a second machine), the write is
  rejected with 409 and the current note comes back in the error payload so
  the client can show what it lost rather than silently overwriting.
* Resolving or reopening a thread is a group act: any member may do it.
* Every write takes a fresh ``rev``, so ``?since=<rev>`` returns exactly what
  changed, deletions included.
"""

from __future__ import annotations

from datetime import datetime, timezone

from fastapi import APIRouter, status, BackgroundTasks, Response
from sqlalchemy import or_, select, update
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session

from ..deps import CurrentUser, DbSession, group_file_or_404, group_or_404
from ..errors import bad_request, conflict, forbidden, not_found
from ..models import GroupFile, Note, User, notes_rev_seq
from ..schemas import NoteCreate, NoteOut, NoteResolve, NoteUpdate
from .images import prune
from .ws import notify

router = APIRouter(tags=["notes"])


def _to_out(
    note: Note, author: User, viewer_id: int, current_file_id: int | None = None
) -> NoteOut:
    deleted = note.deleted_at is not None
    return NoteOut(
        id=note.id,
        group_id=note.group_id,
        file_id=note.group_file_id,
        author_id=note.author_id,
        author_name=author.display_name,
        body="" if deleted else note.body,
        version=note.version,
        created_at=note.created_at,
        updated_at=note.updated_at,
        editable=note.author_id == viewer_id and not deleted,
        client_id=note.client_id,
        parent_id=note.parent_id,
        kind=note.kind,
        page=note.page,
        geometry=None if deleted else note.geometry,
        quote=None if deleted else note.quote,
        color=note.color,
        resolved_at=note.resolved_at,
        anchor_current=(
            note.anchor_file_id is None
            or current_file_id is None
            or note.anchor_file_id == current_file_id
        ),
        ai=note.ai,
        rev=note.rev,
        deleted=deleted,
    )


def _current_file_id(db: Session, note: Note) -> int | None:
    link = db.get(GroupFile, note.group_file_id)
    return link.file_id if link else None


def _bump(note: Note) -> None:
    note.rev = notes_rev_seq.next_value()
    note.updated_at = datetime.now(timezone.utc)


def _load(db: Session, note_id: int) -> tuple[Note, User]:
    row = db.execute(
        select(Note, User)
        .join(User, User.id == Note.author_id)
        .where(Note.id == note_id, Note.deleted_at.is_(None))
    ).first()
    if row is None:
        raise not_found("That note")
    return row[0], row[1]


@router.get("/groups/{group_id}/files/{file_id}/notes", response_model=list[NoteOut])
def list_notes(
    group_id: int,
    file_id: int,
    user: CurrentUser,
    db: DbSession,
    since: int | None = None,
) -> list[NoteOut]:
    group_or_404(db, group_id, user)
    _, link = group_file_or_404(db, group_id, file_id)

    query = (
        select(Note, User)
        .join(User, User.id == Note.author_id)
        .where(Note.group_id == group_id, Note.group_file_id == file_id)
    )
    if since is None:
        query = query.where(Note.deleted_at.is_(None)).order_by(Note.created_at, Note.id)
    else:
        query = query.where(Note.rev > since).order_by(Note.rev)
    rows = db.execute(query).all()
    return [_to_out(note, author, user.id, link.file_id) for note, author in rows]


@router.post(
    "/groups/{group_id}/files/{file_id}/notes",
    response_model=NoteOut,
    status_code=status.HTTP_201_CREATED,
)
def create_note(
    group_id: int,
    file_id: int,
    payload: NoteCreate,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> NoteOut:
    group_or_404(db, group_id, user)
    _, link = group_file_or_404(db, group_id, file_id)

    if payload.client_id:
        existing = _by_client_id(db, group_id, payload.client_id)
        if existing is not None:
            return _existing_or_conflict(existing, file_id, user, link.file_id)

    body = payload.body.strip()
    anchored = payload.page is not None
    if not body and (payload.parent_id is not None or not anchored):
        raise bad_request("A note cannot be empty.")

    parent_id = payload.parent_id
    if parent_id is not None:
        parent = db.get(Note, parent_id)
        if (
            parent is None
            or parent.deleted_at is not None
            or parent.group_id != group_id
            or parent.group_file_id != file_id
        ):
            raise not_found("That thread")
        # Threads are one level deep: a reply to a reply joins the thread.
        parent_id = parent.parent_id or parent.id

    note = Note(
        group_id=group_id,
        group_file_id=file_id,
        author_id=user.id,
        body=body,
        version=1,
        client_id=payload.client_id,
        parent_id=parent_id,
        kind=payload.kind,
        page=payload.page,
        geometry=[[list(point) for point in shape] for shape in payload.geometry]
        if payload.geometry is not None
        else None,
        quote=payload.quote,
        color=payload.color,
        ai=payload.ai,
        anchor_file_id=link.file_id if anchored else None,
    )
    db.add(note)
    try:
        db.commit()
    except IntegrityError:
        # The same client_id raced in from a retry; the first one won.
        db.rollback()
        existing = _by_client_id(db, group_id, payload.client_id or "")
        if existing is None:
            raise
        return _existing_or_conflict(existing, file_id, user, link.file_id)
    db.refresh(note)
    notify(
        background_tasks,
        group_id,
        "note_created",
        file_id=file_id,
        note_id=note.id,
        actor_id=user.id,
    )
    return _to_out(note, user, user.id, link.file_id)


def _by_client_id(db: Session, group_id: int, client_id: str) -> Note | None:
    return db.execute(
        select(Note).where(Note.group_id == group_id, Note.client_id == client_id)
    ).scalar_one_or_none()


def _existing_or_conflict(
    note: Note, file_id: int, user: User, current_file_id: int
) -> NoteOut:
    if note.author_id != user.id or note.group_file_id != file_id:
        raise conflict(
            "client_id_taken", "That note id is already in use. Generate a new one."
        )
    return _to_out(note, user, user.id, current_file_id)


@router.patch("/notes/{note_id}", response_model=NoteOut)
def update_note(
    note_id: int,
    payload: NoteUpdate,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> NoteOut:
    note, author = _load(db, note_id)
    # Membership is still required to even see the note...
    group_or_404(db, note.group_id, user)
    # ...but authorship is what allows changing it.
    if note.author_id != user.id:
        raise forbidden(
            f"This note was written by {author.display_name}. Only its author "
            "can edit it."
        )

    if payload.version is not None and payload.version != note.version:
        raise conflict(
            "stale_note",
            "This note was changed somewhere else since you opened it. "
            "Reload it and reapply your edit.",
            {
                "current_version": note.version,
                "current_body": note.body,
                "updated_at": note.updated_at.isoformat(),
            },
        )

    old_body = note.body
    if payload.body is not None:
        body = payload.body.strip()
        if not body and (note.parent_id is not None or note.page is None):
            raise bad_request("A note cannot be empty.")
        note.body = body
    if payload.color is not None:
        note.color = payload.color
    note.version += 1
    _bump(note)
    db.commit()
    db.refresh(note)
    if old_body != note.body:
        prune(db, note.group_id, [old_body])
    notify(
        background_tasks,
        note.group_id,
        "note_updated",
        file_id=note.group_file_id,
        note_id=note.id,
        actor_id=user.id,
    )
    return _to_out(note, author, user.id, _current_file_id(db, note))


@router.delete("/notes/{note_id}", status_code=status.HTTP_204_NO_CONTENT)
def delete_note(
    note_id: int,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> Response:
    note, author = _load(db, note_id)
    group_or_404(db, note.group_id, user)
    if note.author_id != user.id:
        raise forbidden(
            f"This note was written by {author.display_name}. Only its author "
            "can delete it."
        )

    # Soft delete keeps the row as a tombstone for clients syncing by rev.
    # Deleting a thread takes its replies with it.
    now = datetime.now(timezone.utc)
    bodies = list(
        db.execute(
            select(Note.body).where(
                or_(Note.id == note.id, Note.parent_id == note.id), Note.deleted_at.is_(None)
            )
        ).scalars()
    )
    db.execute(
        update(Note)
        .where(
            or_(Note.id == note.id, Note.parent_id == note.id),
            Note.deleted_at.is_(None),
        )
        .values(deleted_at=now, updated_at=now, rev=notes_rev_seq.next_value())
        .execution_options(synchronize_session=False)
    )
    db.commit()
    prune(db, note.group_id, bodies)
    notify(
        background_tasks,
        note.group_id,
        "note_deleted",
        file_id=note.group_file_id,
        note_id=note.id,
        actor_id=user.id,
    )
    return Response(status_code=status.HTTP_204_NO_CONTENT)


@router.post("/notes/{note_id}/resolve", response_model=NoteOut)
def resolve_note(
    note_id: int,
    payload: NoteResolve,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> NoteOut:
    note, author = _load(db, note_id)
    group_or_404(db, note.group_id, user)
    if note.parent_id is not None:
        raise bad_request("Resolve the thread, not a reply in it.")

    resolved = note.resolved_at is not None
    if payload.resolved != resolved:
        note.resolved_at = datetime.now(timezone.utc) if payload.resolved else None
        _bump(note)
        db.commit()
        db.refresh(note)
        notify(
            background_tasks,
            note.group_id,
            "note_updated",
            file_id=note.group_file_id,
            note_id=note.id,
            actor_id=user.id,
        )
    return _to_out(note, author, user.id, _current_file_id(db, note))
