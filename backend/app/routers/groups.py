"""Groups and membership.

Owner-only: rename, delete, restore, add member, remove member, transfer
ownership, rotate the share code.
Any member: read the group, leave it, and everything under files/tags/notes.

Deleting is never immediate. A deleted group is hidden from every member for
``GROUP_PURGE_AFTER``, during which its owner can restore it untouched; only
then does :func:`purge_deleted_groups` drop it. An owner who leaves hands the
group to the longest-standing member instead, so a group only ends up deleted
when its owner asks for that or is the last one left.

There are two ways into a group. The owner can add someone by email, or anyone
can redeem the group's **share code** — an opaque random string that is itself
the authorisation, so it is only ever handed out to people who already belong.
"""

from __future__ import annotations

import logging
from datetime import datetime

from fastapi import APIRouter, BackgroundTasks, status
from sqlalchemy import delete, exists, func, select, update
from sqlalchemy.dialects.postgresql import insert as pg_insert
from sqlalchemy.orm import Session

from ..deps import CurrentUser, DbSession, group_or_404, ownership_or_403
from ..errors import ApiError, bad_request, forbidden, not_found
from ..models import (
    GROUP_PURGE_AFTER,
    ROLE_MEMBER,
    ROLE_OWNER,
    File,
    Group,
    GroupFile,
    GroupMember,
    NoteImage,
    User,
    new_share_code,
    normalize_share_code,
    utcnow,
)
from ..schemas import (
    GroupCreate,
    GroupJoin,
    GroupOut,
    GroupUpdate,
    MemberAdd,
    MemberOut,
    OwnerTransfer,
)
from ..storage import object_name_for, storage
from .ws import notify, notify_user

log = logging.getLogger(__name__)

router = APIRouter(prefix="/groups", tags=["groups"])


def _to_out(db: Session, group: Group, role: str) -> GroupOut:
    member_count = db.execute(
        select(func.count())
        .select_from(GroupMember)
        .where(GroupMember.group_id == group.id)
    ).scalar_one()
    file_count = db.execute(
        select(func.count())
        .select_from(GroupFile)
        .where(GroupFile.group_id == group.id)
    ).scalar_one()
    return GroupOut(
        id=group.id,
        name=group.name,
        owner_id=group.owner_id,
        is_personal=group.is_personal,
        created_at=group.created_at,
        my_role=role,
        member_count=member_count,
        file_count=file_count,
        # Withheld for a personal group: it cannot be joined, so a code on
        # screen would only invite someone to try.
        share_code=None if group.is_personal else group.share_code,
        deleted_at=group.deleted_at,
        purge_at=group.deleted_at + GROUP_PURGE_AFTER if group.deleted_at else None,
    )


def _lock_group(db: Session, group_id: int) -> None:
    """Serialise membership changes on one group for the rest of the transaction.

    Leaving and handing over ownership both read the roster and then change it;
    without this, the owner and the last other member leaving at once could each
    see the other still there and leave the group with nobody in it.
    """
    db.execute(select(Group.id).where(Group.id == group_id).with_for_update())


def purge_deleted_groups(db: Session, now: datetime | None = None) -> int:
    """Hard-delete groups whose restore window has passed. Returns how many.

    A group that cannot be purged right now (Backblaze refusing a delete) is
    left exactly as it was and retried on the next sweep.
    """
    cutoff = (now or utcnow()) - GROUP_PURGE_AFTER
    expired = db.execute(
        select(Group.id).where(Group.deleted_at.is_not(None), Group.deleted_at < cutoff)
    ).scalars().all()

    purged = 0
    for group_id in expired:
        try:
            _purge_group(db, group_id)
            purged += 1
        except Exception:  # noqa: BLE001 - one stuck group must not block the rest
            db.rollback()
            log.exception("Could not purge group %s; retrying next sweep", group_id)
    return purged


def _purge_group(db: Session, group_id: int) -> None:
    # Locked so a concurrent registration cannot attach another group to one of
    # these files between the "anyone else?" check and the blob delete.
    files = db.execute(
        select(File)
        .join(GroupFile, GroupFile.file_id == File.id)
        .where(GroupFile.group_id == group_id)
        .with_for_update(of=File)
    ).scalars().unique().all()

    # Blobs are deduplicated by content: only those no other group holds go.
    orphans = [
        file
        for file in files
        if not db.execute(
            select(
                exists().where(
                    GroupFile.file_id == file.id, GroupFile.group_id != group_id
                )
            )
        ).scalar()
    ]
    # Storage first: if Backblaze refuses, the rollback leaves the group whole
    # for the next sweep, and blobs already deleted count as gone on retry.
    for file in orphans:
        if file.b2_file_id is not None:
            storage.delete(
                file.b2_file_id,
                file.b2_file_name or object_name_for(file.content_hash),
            )

    for image in db.execute(
        select(NoteImage).where(NoteImage.group_id == group_id)
    ).scalars():
        storage.delete(image.b2_file_id, image.b2_file_name)

    # Cascades remove memberships, group_files, tags, notes and note images.
    db.execute(delete(Group).where(Group.id == group_id))
    for file in orphans:
        db.delete(file)
    db.commit()


@router.get("", response_model=list[GroupOut])
def list_groups(user: CurrentUser, db: DbSession) -> list[GroupOut]:
    rows = db.execute(
        select(Group, GroupMember.role)
        .join(GroupMember, GroupMember.group_id == Group.id)
        .where(GroupMember.user_id == user.id, Group.deleted_at.is_(None))
        .order_by(Group.is_personal.desc(), Group.name)
    ).all()
    return [_to_out(db, group, role) for group, role in rows]


@router.get("/deleted", response_model=list[GroupOut])
def list_deleted_groups(user: CurrentUser, db: DbSession) -> list[GroupOut]:
    """Groups this user belongs to that are pending deletion.

    Members see them too, so their folders can wait for a possible restore
    instead of moving on to a new group. Only the owner may restore.
    """
    rows = db.execute(
        select(Group, GroupMember.role)
        .join(GroupMember, GroupMember.group_id == Group.id)
        .where(GroupMember.user_id == user.id, Group.deleted_at.is_not(None))
        .order_by(Group.deleted_at.desc())
    ).all()
    return [_to_out(db, group, role) for group, role in rows]


@router.post("", response_model=GroupOut, status_code=status.HTTP_201_CREATED)
def create_group(payload: GroupCreate, user: CurrentUser, db: DbSession) -> GroupOut:
    group = Group(name=payload.name.strip(), owner_id=user.id, is_personal=False)
    db.add(group)
    db.flush()
    db.add(GroupMember(group_id=group.id, user_id=user.id, role=ROLE_OWNER))
    db.commit()
    db.refresh(group)
    return _to_out(db, group, ROLE_OWNER)


@router.post("/join", response_model=GroupOut)
def join_group(payload: GroupJoin, user: CurrentUser, db: DbSession) -> GroupOut:
    """Redeem a share code and become a member.

    Idempotent on purpose: someone who already belongs gets the group back
    unchanged rather than an error, so re-running the join to recreate a local
    folder they deleted just works.
    """
    code = normalize_share_code(payload.share_code)
    if code is None:
        raise bad_request(
            "That does not look like a share code. They look like "
            "PDFORG-7K2M-9QX4-H3TB."
        )

    group = db.execute(
        select(Group).where(Group.share_code == code)
    ).scalar_one_or_none()
    if group is None or group.deleted_at is not None:
        raise ApiError(
            status.HTTP_404_NOT_FOUND,
            "share_code_not_found",
            "No group uses that share code. Check it with whoever sent it — it "
            "may have been replaced since.",
        )
    if group.is_personal:
        raise forbidden("That group is private and cannot be joined.")

    existing = db.get(GroupMember, {"group_id": group.id, "user_id": user.id})
    if existing is not None:
        return _to_out(db, group, existing.role)

    db.execute(
        pg_insert(GroupMember)
        .values(group_id=group.id, user_id=user.id, role=ROLE_MEMBER)
        .on_conflict_do_nothing(index_elements=["group_id", "user_id"])
    )
    db.commit()

    member = db.get(GroupMember, {"group_id": group.id, "user_id": user.id})
    assert member is not None
    return _to_out(db, group, member.role)


@router.get("/{group_id}", response_model=GroupOut)
def get_group(group_id: int, user: CurrentUser, db: DbSession) -> GroupOut:
    group, member = group_or_404(db, group_id, user)
    return _to_out(db, group, member.role)


@router.post("/{group_id}/share-code/rotate", response_model=GroupOut)
def rotate_share_code(group_id: int, user: CurrentUser, db: DbSession) -> GroupOut:
    """Invalidate the old code. Members already in the group keep their access."""
    ownership_or_403(db, group_id, user)
    group = db.get(Group, group_id)
    if group is None:
        raise not_found("That group")
    if group.is_personal:
        raise bad_request("Your personal group has no share code.")

    group.share_code = new_share_code()
    db.commit()
    db.refresh(group)
    return _to_out(db, group, ROLE_OWNER)


@router.patch("/{group_id}", response_model=GroupOut)
def rename_group(
    group_id: int, payload: GroupUpdate, user: CurrentUser, db: DbSession
) -> GroupOut:
    ownership_or_403(db, group_id, user)
    group = db.get(Group, group_id)
    if group is None:
        raise not_found("That group")
    if group.is_personal:
        raise bad_request("Your personal group cannot be renamed.")

    group.name = payload.name.strip()
    db.commit()
    db.refresh(group)
    return _to_out(db, group, ROLE_OWNER)


@router.delete("/{group_id}", status_code=status.HTTP_204_NO_CONTENT)
def delete_group(
    group_id: int,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> None:
    """Hide the group from everyone; its owner can restore it until it is purged."""
    ownership_or_403(db, group_id, user)
    group = db.get(Group, group_id)
    if group is None:
        raise not_found("That group")
    if group.is_personal:
        raise bad_request("Your personal group cannot be deleted.")

    group.deleted_at = utcnow()
    db.commit()
    notify(background_tasks, group_id, "group_deleted", actor_id=user.id)


@router.post("/{group_id}/restore", response_model=GroupOut)
def restore_group(
    group_id: int,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> GroupOut:
    # Not ownership_or_403: that treats a deleted group as missing, which is
    # exactly the state this endpoint exists for.
    member = db.get(GroupMember, {"group_id": group_id, "user_id": user.id})
    group = db.get(Group, group_id)
    if member is None or group is None:
        raise not_found("That group")
    if member.role != ROLE_OWNER:
        raise forbidden("Only the group owner can restore it.")

    if group.deleted_at is not None:
        group.deleted_at = None
        db.commit()
        db.refresh(group)
        notify(background_tasks, group_id, "group_restored", actor_id=user.id)
    return _to_out(db, group, ROLE_OWNER)


# ── Membership ────────────────────────────────────────────────────────────────


@router.get("/{group_id}/members", response_model=list[MemberOut])
def list_members(group_id: int, user: CurrentUser, db: DbSession) -> list[MemberOut]:
    group_or_404(db, group_id, user)
    rows = db.execute(
        select(GroupMember, User)
        .join(User, User.id == GroupMember.user_id)
        .where(GroupMember.group_id == group_id)
        .order_by(GroupMember.role, User.display_name)
    ).all()
    return [
        MemberOut(
            user_id=member.user_id,
            email=account.email,
            display_name=account.display_name,
            role=member.role,
            joined_at=member.joined_at,
        )
        for member, account in rows
    ]


@router.post(
    "/{group_id}/members", response_model=MemberOut, status_code=status.HTTP_200_OK
)
def add_member(
    group_id: int,
    payload: MemberAdd,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> MemberOut:
    ownership_or_403(db, group_id, user)
    group = db.get(Group, group_id)
    if group is None:
        raise not_found("That group")
    if group.is_personal:
        raise bad_request("Your personal group cannot have other members.")

    email = payload.email.strip().lower()
    invitee = db.execute(
        select(User).where(func.lower(User.email) == email)
    ).scalar_one_or_none()
    if invitee is None:
        raise ApiError(
            status.HTTP_404_NOT_FOUND,
            "user_not_found",
            f"No account exists for {email}. They need to sign up first.",
        )

    # Idempotent: two owners inviting the same person concurrently both succeed.
    db.execute(
        pg_insert(GroupMember)
        .values(group_id=group_id, user_id=invitee.id, role=ROLE_MEMBER)
        .on_conflict_do_nothing(index_elements=["group_id", "user_id"])
    )
    db.commit()

    member = db.get(GroupMember, {"group_id": group_id, "user_id": invitee.id})
    assert member is not None
    notify(
        background_tasks,
        group_id,
        "group_member_added",
        user_id=invitee.id,
        actor_id=user.id,
    )
    return MemberOut(
        user_id=invitee.id,
        email=invitee.email,
        display_name=invitee.display_name,
        role=member.role,
        joined_at=member.joined_at,
    )


@router.delete(
    "/{group_id}/members/{user_id}", status_code=status.HTTP_204_NO_CONTENT
)
def remove_member(
    group_id: int,
    user_id: int,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> None:
    """Remove a member, or leave. An owner leaving hands the group on.

    The new owner is whoever has been in the group longest. An owner who is the
    last one left deletes the group instead — restorably, see ``delete_group``.
    """
    # Locked before the roster is read, so the role checked here is still the
    # caller's role when the change below is written.
    _lock_group(db, group_id)
    group, caller = group_or_404(db, group_id, user)

    # The owner may remove anyone; anyone else may only remove themselves.
    if caller.role != ROLE_OWNER and user_id != user.id:
        raise forbidden("Only the group owner can remove other members.")

    if user_id == group.owner_id:
        if group.is_personal:
            raise bad_request("You cannot leave your personal group.")
        successor = db.execute(
            select(GroupMember)
            .where(GroupMember.group_id == group_id, GroupMember.user_id != user_id)
            .order_by(GroupMember.joined_at, GroupMember.user_id)
            .limit(1)
        ).scalar_one_or_none()
        if successor is None:
            # Last one out. The membership stays so the owner can still restore.
            group.deleted_at = utcnow()
            db.commit()
            notify(background_tasks, group_id, "group_deleted", actor_id=user.id)
            return
        successor.role = ROLE_OWNER
        group.owner_id = successor.user_id

    result = db.execute(
        delete(GroupMember).where(
            GroupMember.group_id == group_id, GroupMember.user_id == user_id
        )
    )
    if result.rowcount == 0:
        raise not_found("That member")
    db.commit()
    # The rest of the group updates its roster; the person removed is no longer
    # on it, so they are told directly and drop the group straight away.
    notify(
        background_tasks,
        group_id,
        "group_member_removed",
        user_id=user_id,
        actor_id=user.id,
    )
    if user_id != user.id:
        notify_user(
            background_tasks,
            user_id,
            group_id,
            "group_member_removed",
            user_id=user_id,
            actor_id=user.id,
        )
    if user_id == user.id and caller.role == ROLE_OWNER:
        notify(
            background_tasks,
            group_id,
            "group_owner_changed",
            owner_id=group.owner_id,
            actor_id=user.id,
        )


@router.post("/{group_id}/owner", response_model=GroupOut)
def transfer_ownership(
    group_id: int,
    payload: OwnerTransfer,
    user: CurrentUser,
    db: DbSession,
    background_tasks: BackgroundTasks,
) -> GroupOut:
    """Make another member the owner. The caller stays on as a member."""
    _lock_group(db, group_id)
    ownership_or_403(db, group_id, user)
    group = db.get(Group, group_id)
    assert group is not None
    if group.is_personal:
        raise bad_request("Your personal group cannot change hands.")
    if payload.user_id == user.id:
        return _to_out(db, group, ROLE_OWNER)

    target = db.get(GroupMember, {"group_id": group_id, "user_id": payload.user_id})
    if target is None:
        raise not_found("That member")

    db.execute(
        update(GroupMember)
        .where(GroupMember.group_id == group_id, GroupMember.user_id == user.id)
        .values(role=ROLE_MEMBER)
    )
    target.role = ROLE_OWNER
    group.owner_id = payload.user_id
    db.commit()
    db.refresh(group)
    notify(
        background_tasks,
        group_id,
        "group_owner_changed",
        owner_id=payload.user_id,
        actor_id=user.id,
    )
    return _to_out(db, group, ROLE_MEMBER)
