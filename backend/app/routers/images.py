"""Pictures attached to comments.

A comment's Markdown refers to a picture as ``image:<sha256>.<ext>``; the
client uploads the bytes here before the comment and fetches them on other
computers. Only pictures are taken: PNG, JPEG or GIF, at most 10 MB.
"""

from __future__ import annotations

import logging
import re

from fastapi import APIRouter, File as UploadField, Response, UploadFile, status
from sqlalchemy import delete, exists, select
from sqlalchemy.dialects.postgresql import insert as pg_insert
from sqlalchemy.orm import Session

from ..deps import CurrentUser, DbSession, group_or_404
from ..errors import ApiError, bad_request, not_found
from ..models import Note, NoteImage
from ..storage import sha256_of, storage

router = APIRouter(tags=["images"])
log = logging.getLogger(__name__)

MAX_IMAGE_BYTES = 10 * 1024 * 1024
NAME = re.compile(r"^([0-9a-f]{64})\.(png|jpg|gif)$")
MAGIC = {
    "png": (b"\x89PNG\r\n\x1a\n",),
    "jpg": (b"\xff\xd8\xff",),
    "gif": (b"GIF87a", b"GIF89a"),
}
MEDIA = {"png": "image/png", "jpg": "image/jpeg", "gif": "image/gif"}
REF = re.compile(r"image:([0-9a-f]{64}\.(?:png|jpg|gif))")


def prune(db: Session, group_id: int, bodies: list[str]) -> None:
    """Delete the pictures named in ``bodies`` that no live note in the group still uses.

    Called after a note's text changes or it is deleted. A note restored later
    (undo) uploads its pictures again.
    """
    names = {name for body in bodies for name in REF.findall(body or "")}
    for name in sorted(names):
        image = db.get(NoteImage, (group_id, name))
        if image is None:
            continue
        used = db.execute(
            select(
                exists().where(
                    Note.group_id == group_id,
                    Note.deleted_at.is_(None),
                    Note.body.contains(name),
                )
            )
        ).scalar()
        if used:
            continue
        try:
            storage.delete(image.b2_file_id, image.b2_file_name)
        except Exception:  # noqa: BLE001 - the note change stands; the blob waits for a later prune
            log.exception("Could not delete picture %s of group %s", name, group_id)
            continue
        db.execute(delete(NoteImage).where(NoteImage.group_id == group_id, NoteImage.name == name))
        db.commit()


def _parse(name: str) -> tuple[str, str]:
    match = NAME.match(name)
    if not match:
        raise bad_request("An image is named by its SHA-256 and .png, .jpg or .gif.")
    return match.group(1), match.group(2)


@router.put("/groups/{group_id}/images/{name}", status_code=status.HTTP_204_NO_CONTENT)
def upload_image(
    group_id: int,
    name: str,
    user: CurrentUser,
    db: DbSession,
    content: UploadFile = UploadField(...),
) -> Response:
    group_or_404(db, group_id, user)
    digest, ext = _parse(name)
    if db.get(NoteImage, (group_id, name)) is not None:
        return Response(status_code=status.HTTP_204_NO_CONTENT)

    payload = content.file.read(MAX_IMAGE_BYTES + 1)
    if len(payload) > MAX_IMAGE_BYTES:
        raise ApiError(
            status.HTTP_413_REQUEST_ENTITY_TOO_LARGE,
            "too_large",
            "Images attached to comments can be at most 10 MB.",
        )
    if not payload.startswith(MAGIC[ext]):
        raise bad_request(f"That is not a .{ext} picture.")
    if sha256_of(payload) != digest:
        raise bad_request("The image's bytes do not match its name.")

    object_name = f"images/{group_id}/{name}"
    b2_file_id = storage.upload(payload, object_name)
    db.execute(
        pg_insert(NoteImage)
        .values(
            group_id=group_id,
            name=name,
            b2_file_id=b2_file_id,
            b2_file_name=object_name,
            size=len(payload),
            uploaded_by=user.id,
        )
        .on_conflict_do_nothing()
    )
    db.commit()
    return Response(status_code=status.HTTP_204_NO_CONTENT)


@router.get("/groups/{group_id}/images/{name}")
def download_image(group_id: int, name: str, user: CurrentUser, db: DbSession) -> Response:
    group_or_404(db, group_id, user)
    digest, ext = _parse(name)
    image = db.get(NoteImage, (group_id, name))
    if image is None:
        raise not_found("That image")
    payload = storage.download(image.b2_file_id)
    if sha256_of(payload) != digest:
        raise ApiError(
            status.HTTP_502_BAD_GATEWAY,
            "storage_corrupt",
            "The stored image does not match its checksum, so it was not served.",
        )
    return Response(
        content=payload,
        media_type=MEDIA[ext],
        headers={"Cache-Control": "private, max-age=31536000, immutable"},
    )
