"""Pictures attached to comments.

A comment's Markdown refers to a picture as ``image:<sha256>.<ext>``; the
client uploads the bytes here before the comment and fetches them on other
computers. Only pictures are taken: PNG, JPEG or GIF, at most 10 MB.
"""

from __future__ import annotations

import re

from fastapi import APIRouter, File as UploadField, Response, UploadFile, status
from sqlalchemy.dialects.postgresql import insert as pg_insert

from ..deps import CurrentUser, DbSession, group_or_404
from ..errors import ApiError, bad_request, not_found
from ..models import NoteImage
from ..storage import sha256_of, storage

router = APIRouter(tags=["images"])

MAX_IMAGE_BYTES = 10 * 1024 * 1024
NAME = re.compile(r"^([0-9a-f]{64})\.(png|jpg|gif)$")
MAGIC = {
    "png": (b"\x89PNG\r\n\x1a\n",),
    "jpg": (b"\xff\xd8\xff",),
    "gif": (b"GIF87a", b"GIF89a"),
}
MEDIA = {"png": "image/png", "jpg": "image/jpeg", "gif": "image/gif"}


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
