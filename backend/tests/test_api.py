"""End-to-end coverage of the authorization and concurrency rules.

The rules under test, in the words they were specified in:

* only actions performed by authorized users within the group
* allow only the creator of a note to edit or delete it, not others
* do not do this for tags
* handle the race conditions for tags gracefully — if a person wants to add a
  tag that has been already added by another person then just leave them be
"""

from __future__ import annotations

import hashlib
import uuid as uuid_module

HASH_A = hashlib.sha256(b"pdf-a").hexdigest()
HASH_B = hashlib.sha256(b"pdf-b").hexdigest()


def shared_group(owner, *members):
    """Create a group owned by ``owner`` with ``members`` invited."""
    response = owner.post("/groups", json={"name": "Research"})
    assert response.status_code == 201, response.text
    group_id = response.json()["id"]
    for member in members:
        invited = owner.post(f"/groups/{group_id}/members", json={"email": member.email})
        assert invited.status_code == 200, invited.text
    return group_id


def register_file(account, group_id, content_hash=HASH_A, name="paper.pdf", uuid=None):
    """Register a file as a fresh client would: a uuid it has never used before,
    unless the caller passes one to simulate the same client re-registering."""
    response = account.post(
        f"/groups/{group_id}/files",
        json={
            "uuid": uuid or str(uuid_module.uuid4()),
            "content_hash": content_hash,
            "file_name": name,
            "file_size_bytes": 1234,
            "page_count": 10,
        },
    )
    assert response.status_code == 200, response.text
    return response.json()


# ── Accounts and personal groups ──────────────────────────────────────────────


def test_signup_creates_a_personal_group(alice):
    groups = alice.get("/groups").json()
    assert len(groups) == 1
    assert groups[0]["is_personal"] is True
    assert groups[0]["my_role"] == "owner"


def test_duplicate_email_is_rejected(client, alice):
    response = client.post(
        "/auth/register",
        json={
            "email": alice.email,
            "password": "hunter2hunter2",
            "display_name": "Impostor",
        },
    )
    assert response.status_code == 409
    assert response.json()["code"] == "email_taken"


def test_login_and_refresh(client, alice):
    login = client.post(
        "/auth/login", json={"email": alice.email, "password": "hunter2hunter2"}
    )
    assert login.status_code == 200

    bad = client.post(
        "/auth/login", json={"email": alice.email, "password": "wrong-password"}
    )
    assert bad.status_code == 401

    refreshed = client.post(
        "/auth/refresh", json={"refresh_token": alice.refresh_token}
    )
    assert refreshed.status_code == 200
    assert refreshed.json()["user"]["id"] == alice.id


def test_requests_without_a_token_are_rejected(client):
    assert client.get("/groups").status_code == 401


# ── Group authorization ───────────────────────────────────────────────────────


def test_non_members_cannot_see_or_touch_a_group(alice, bob):
    group_id = shared_group(alice)

    assert bob.get(f"/groups/{group_id}").status_code == 404
    assert bob.get(f"/groups/{group_id}/files").status_code == 404
    assert bob.get(f"/groups/{group_id}/tags").status_code == 404
    assert (
        bob.post(f"/groups/{group_id}/tags", json={"name": "sneaky"}).status_code == 404
    )


def test_members_can_write_content_but_not_administer(alice, bob):
    group_id = shared_group(alice, bob)

    # Bob is a member: content operations work.
    file = register_file(bob, group_id)
    assert bob.post(
        f"/groups/{group_id}/files/{file['id']}/tags", json={"name": "physics"}
    ).status_code == 200

    # ...but administration is the owner's alone.
    assert bob.patch(f"/groups/{group_id}", json={"name": "Bob's"}).status_code == 403
    assert bob.delete(f"/groups/{group_id}").status_code == 403
    assert (
        bob.post(
            f"/groups/{group_id}/members", json={"email": "carol@example.com"}
        ).status_code
        == 403
    )


def test_owner_manages_membership(alice, bob, carol):
    group_id = shared_group(alice, bob)

    members = alice.get(f"/groups/{group_id}/members").json()
    assert {m["email"] for m in members} == {alice.email, bob.email}

    # Inviting the same person twice is a no-op, not an error.
    again = alice.post(f"/groups/{group_id}/members", json={"email": bob.email})
    assert again.status_code == 200
    assert len(alice.get(f"/groups/{group_id}/members").json()) == 2

    # Unknown addresses are reported clearly.
    missing = alice.post(f"/groups/{group_id}/members", json={"email": "nope@example.com"})
    assert missing.status_code == 404
    assert missing.json()["code"] == "user_not_found"

    # A member cannot remove the owner.
    assert bob.delete(f"/groups/{group_id}/members/{alice.id}").status_code == 403

    # Removing a member revokes their access immediately.
    assert alice.delete(f"/groups/{group_id}/members/{bob.id}").status_code == 204
    assert bob.get(f"/groups/{group_id}/files").status_code == 404

    # A member may remove themselves.
    alice.post(f"/groups/{group_id}/members", json={"email": carol.email})
    assert carol.delete(f"/groups/{group_id}/members/{carol.id}").status_code == 204


def test_personal_group_is_protected(alice):
    personal = alice.get("/groups").json()[0]
    assert alice.patch(f"/groups/{personal['id']}", json={"name": "x"}).status_code == 400
    assert alice.delete(f"/groups/{personal['id']}").status_code == 400
    assert (
        alice.post(
            f"/groups/{personal['id']}/members", json={"email": "bob@example.com"}
        ).status_code
        == 400
    )


# ── Leaving, ownership and deletion ───────────────────────────────────────────


def group_ids(account):
    return {g["id"] for g in account.get("/groups").json()}


def test_an_owner_leaving_hands_the_group_to_the_longest_standing_member(
    alice, bob, carol
):
    group_id = shared_group(alice, bob, carol)
    register_file(alice, group_id)

    assert alice.delete(f"/groups/{group_id}/members/{alice.id}").status_code == 204

    assert group_id not in group_ids(alice)
    group = bob.get(f"/groups/{group_id}").json()
    assert group["owner_id"] == bob.id and group["my_role"] == "owner"
    assert carol.get(f"/groups/{group_id}").json()["my_role"] == "member"
    # Nothing in the group was lost on the way.
    assert len(carol.get(f"/groups/{group_id}/files").json()) == 1


def test_a_member_leaving_affects_only_them(alice, bob):
    group_id = shared_group(alice, bob)
    assert bob.delete(f"/groups/{group_id}/members/{bob.id}").status_code == 204
    assert group_id not in group_ids(bob)
    assert alice.get(f"/groups/{group_id}").json()["member_count"] == 1


def test_the_last_one_out_deletes_the_group_restorably(alice):
    group_id = shared_group(alice)
    register_file(alice, group_id)

    assert alice.delete(f"/groups/{group_id}/members/{alice.id}").status_code == 204
    assert group_id not in group_ids(alice)
    assert alice.get(f"/groups/{group_id}/files").status_code == 404

    pending = alice.get("/groups/deleted").json()
    assert [g["id"] for g in pending] == [group_id]
    assert pending[0]["purge_at"] is not None

    restored = alice.post(f"/groups/{group_id}/restore")
    assert restored.status_code == 200, restored.text
    assert restored.json()["deleted_at"] is None
    assert len(alice.get(f"/groups/{group_id}/files").json()) == 1


def test_a_deleted_group_is_hidden_from_everyone_until_restored(alice, bob):
    group_id = shared_group(alice, bob)
    register_file(alice, group_id)
    alice.post(f"/groups/{group_id}/tags", json={"name": "ml"})
    code = alice.get(f"/groups/{group_id}").json()["share_code"]

    assert alice.delete(f"/groups/{group_id}").status_code == 204

    assert group_id not in group_ids(bob)
    assert bob.get(f"/groups/{group_id}/files").status_code == 404
    assert bob.get("/tags").json() == []
    assert bob.post("/groups/join", json={"share_code": code}).status_code == 404
    # Members see it pending, so their folders can wait; only the owner restores.
    pending = bob.get("/groups/deleted").json()
    assert [(g["id"], g["my_role"]) for g in pending] == [(group_id, "member")]
    assert bob.post(f"/groups/{group_id}/restore").status_code == 403

    assert alice.post(f"/groups/{group_id}/restore").status_code == 200
    assert group_id in group_ids(bob)
    assert [t["name"] for t in bob.get("/tags").json()] == ["ml"]


def test_purge_removes_only_groups_past_the_restore_window(alice):
    from datetime import timedelta

    from app.db import SessionLocal
    from app.models import GROUP_PURGE_AFTER, Group, utcnow
    from app.routers.groups import purge_deleted_groups

    old_id = shared_group(alice)
    recent_id = shared_group(alice)
    alice.delete(f"/groups/{old_id}")
    alice.delete(f"/groups/{recent_id}")

    db = SessionLocal()
    try:
        db.get(Group, old_id).deleted_at = utcnow() - GROUP_PURGE_AFTER - timedelta(
            minutes=1
        )
        db.commit()
        assert purge_deleted_groups(db) == 1
        assert db.get(Group, old_id) is None
        assert db.get(Group, recent_id) is not None
    finally:
        db.close()

    assert alice.post(f"/groups/{old_id}/restore").status_code == 404
    assert alice.post(f"/groups/{recent_id}/restore").status_code == 200


def _expire(group_id):
    from datetime import timedelta

    from app.db import SessionLocal
    from app.models import GROUP_PURGE_AFTER, Group, utcnow

    db = SessionLocal()
    try:
        db.get(Group, group_id).deleted_at = utcnow() - GROUP_PURGE_AFTER - timedelta(
            minutes=1
        )
        db.commit()
    finally:
        db.close()


def _purge():
    from app.db import SessionLocal
    from app.routers.groups import purge_deleted_groups

    db = SessionLocal()
    try:
        return purge_deleted_groups(db)
    finally:
        db.close()


def test_purge_deletes_blobs_no_other_group_holds(alice, monkeypatch):
    from app import storage as storage_module

    doomed = shared_group(alice)
    keeper = shared_group(alice)
    _stored_file(alice, doomed, monkeypatch)  # HASH_A, uploaded
    register_file(alice, keeper, content_hash=HASH_A)  # shared with keeper
    register_file(alice, doomed, content_hash=HASH_B, name="b.pdf")

    deleted: list[tuple[str, str]] = []
    monkeypatch.setattr(
        storage_module.storage,
        "delete",
        lambda file_id, file_name: deleted.append((file_id, file_name)),
    )

    alice.delete(f"/groups/{doomed}")
    _expire(doomed)
    assert _purge() == 1

    # HASH_A is still held by keeper, so its blob stays; HASH_B was never
    # uploaded, so there is no blob to delete, only its record.
    assert deleted == []
    assert len(alice.get(f"/groups/{keeper}/files").json()) == 1

    alice.delete(f"/groups/{keeper}")
    _expire(keeper)
    assert _purge() == 1
    assert deleted == [("b2-file-id", f"files/{HASH_A[:2]}/{HASH_A}.pdf")]

    from app.db import SessionLocal
    from app.models import File

    db = SessionLocal()
    try:
        assert db.query(File).count() == 0
    finally:
        db.close()


def test_a_refused_blob_delete_keeps_the_group_for_the_next_sweep(alice, monkeypatch):
    from app import storage as storage_module
    from app.storage import B2Error

    group_id = shared_group(alice)
    _stored_file(alice, group_id, monkeypatch)
    alice.delete(f"/groups/{group_id}")
    _expire(group_id)

    def refuse(file_id, file_name):
        raise B2Error("nope")

    monkeypatch.setattr(storage_module.storage, "delete", refuse)
    assert _purge() == 0
    assert [g["id"] for g in alice.get("/groups/deleted").json()] == [group_id]

    monkeypatch.setattr(storage_module.storage, "delete", lambda *_: None)
    assert _purge() == 1
    assert alice.get("/groups/deleted").json() == []


def test_owner_can_transfer_ownership(alice, bob, carol):
    group_id = shared_group(alice, bob)

    assert bob.post(f"/groups/{group_id}/owner", json={"user_id": bob.id}).status_code == 403
    assert (
        alice.post(f"/groups/{group_id}/owner", json={"user_id": carol.id}).status_code
        == 404
    )

    moved = alice.post(f"/groups/{group_id}/owner", json={"user_id": bob.id})
    assert moved.status_code == 200, moved.text
    assert moved.json()["owner_id"] == bob.id
    assert moved.json()["my_role"] == "member"
    assert bob.get(f"/groups/{group_id}").json()["my_role"] == "owner"
    # The old owner is now an ordinary member.
    assert alice.delete(f"/groups/{group_id}").status_code == 403


def test_the_personal_group_cannot_be_left(alice):
    personal = alice.get("/groups").json()[0]
    assert alice.delete(f"/groups/{personal['id']}/members/{alice.id}").status_code == 400


# ── Share codes and joining ───────────────────────────────────────────────────


def test_a_new_group_gets_a_share_code_and_a_personal_one_does_not(alice):
    personal = alice.get("/groups").json()[0]
    assert personal["is_personal"] is True
    assert personal["share_code"] is None

    group_id = shared_group(alice)
    code = alice.get(f"/groups/{group_id}").json()["share_code"]
    assert code.startswith("PDFORG-")
    assert len(code) == len("PDFORG-XXXX-XXXX-XXXX")


def test_two_groups_never_share_a_code(alice):
    first = alice.post("/groups", json={"name": "One"}).json()["share_code"]
    second = alice.post("/groups", json={"name": "Two"}).json()["share_code"]
    assert first != second


def test_redeeming_a_code_grants_membership_and_access(alice, bob):
    group_id = shared_group(alice)
    register_file(alice, group_id, HASH_A, "a.pdf")
    code = alice.get(f"/groups/{group_id}").json()["share_code"]

    # Bob was never invited; the code alone is the authorization.
    assert bob.get(f"/groups/{group_id}").status_code == 404

    joined = bob.post("/groups/join", json={"share_code": code})
    assert joined.status_code == 200, joined.text
    body = joined.json()
    assert body["id"] == group_id
    assert body["name"] == "Research"
    assert body["my_role"] == "member"
    assert body["file_count"] == 1

    listed = bob.get(f"/groups/{group_id}/files").json()
    assert [f["file_name"] for f in listed] == ["a.pdf"]


def test_a_code_is_accepted_however_it_was_retyped(alice, bob):
    group_id = shared_group(alice)
    code = alice.get(f"/groups/{group_id}").json()["share_code"]
    body = code.removeprefix("PDFORG-").replace("-", "")

    # Lower-cased, unprefixed, spaced instead of hyphenated — all the shapes a
    # code arrives in after a trip through a chat window.
    for variant in (code.lower(), body, f"{body[:4]} {body[4:8]} {body[8:]}"):
        response = bob.post("/groups/join", json={"share_code": variant})
        assert response.status_code == 200, f"{variant}: {response.text}"
        assert response.json()["id"] == group_id


def test_joining_a_group_you_are_already_in_changes_nothing(alice, bob):
    group_id = shared_group(alice, bob)
    code = alice.get(f"/groups/{group_id}").json()["share_code"]

    again = bob.post("/groups/join", json={"share_code": code})
    assert again.status_code == 200
    assert again.json()["member_count"] == 2

    # And the owner redeeming their own code stays the owner.
    mine = alice.post("/groups/join", json={"share_code": code})
    assert mine.json()["my_role"] == "owner"
    assert mine.json()["member_count"] == 2


def test_a_malformed_code_is_told_apart_from_an_unknown_one(bob):
    malformed = bob.post("/groups/join", json={"share_code": "not-a-code"})
    assert malformed.status_code == 400
    assert "PDFORG-" in malformed.json()["message"]

    # Well-formed but nobody's: only the alphabet and length are checked locally.
    unknown = bob.post("/groups/join", json={"share_code": "PDFORG-2345-6789-ABCD"})
    assert unknown.status_code == 404
    assert unknown.json()["code"] == "share_code_not_found"


def test_a_personal_group_cannot_be_joined_even_with_its_code(alice, bob):
    from app.db import SessionLocal
    from app.models import Group

    personal_id = alice.get("/groups").json()[0]["id"]
    with SessionLocal() as db:
        code = db.get(Group, personal_id).share_code

    response = bob.post("/groups/join", json={"share_code": code})
    assert response.status_code == 403
    assert bob.get(f"/groups/{personal_id}").status_code == 404


def test_rotating_a_code_locks_out_the_old_one_but_keeps_members(alice, bob, carol):
    group_id = shared_group(alice, bob)
    old_code = alice.get(f"/groups/{group_id}").json()["share_code"]

    rotated = alice.post(f"/groups/{group_id}/share-code/rotate")
    assert rotated.status_code == 200
    new_code = rotated.json()["share_code"]
    assert new_code != old_code

    assert carol.post("/groups/join", json={"share_code": old_code}).status_code == 404
    assert carol.post("/groups/join", json={"share_code": new_code}).status_code == 200
    # Bob joined before the rotation and is unaffected by it.
    assert bob.get(f"/groups/{group_id}").status_code == 200


def test_only_the_owner_can_rotate_a_code(alice, bob):
    group_id = shared_group(alice, bob)
    assert bob.post(f"/groups/{group_id}/share-code/rotate").status_code == 403


def test_a_non_member_cannot_rotate_or_read_a_code(alice, bob):
    group_id = shared_group(alice)
    # Same 404 as any other probe of a group you are not in.
    assert bob.post(f"/groups/{group_id}/share-code/rotate").status_code == 404
    assert bob.get(f"/groups/{group_id}").status_code == 404


# ── Files ─────────────────────────────────────────────────────────────────────


def test_same_pdf_registered_twice_resolves_to_one_record(alice, bob):
    group_id = shared_group(alice, bob)

    mine = register_file(alice, group_id, name="paper.pdf")
    theirs = register_file(bob, group_id, name="paper-copy.pdf")

    # Same content hash, so the same file, and the group lists it once.
    assert mine["id"] == theirs["id"]
    assert len(alice.get(f"/groups/{group_id}/files").json()) == 1


def test_reregistering_the_same_uuid_with_new_content_keeps_tags_and_notes(alice):
    """Annotating a PDF changes its bytes, and so its content hash — but a
    client re-registering it with the uuid it already tracked must land on the
    same listing, not a second one that orphans the tags and notes."""
    group_id = shared_group(alice)
    client_uuid = str(uuid_module.uuid4())
    file = register_file(alice, group_id, HASH_A, "a.pdf", uuid=client_uuid)

    alice.post(f"/groups/{group_id}/files/{file['id']}/tags", json={"name": "kept"})
    alice.post(f"/groups/{group_id}/files/{file['id']}/notes", json={"body": "kept note"})

    reregistered = register_file(alice, group_id, HASH_B, "a.pdf", uuid=client_uuid)

    # Same listing, repointed at the new content.
    assert reregistered["id"] == file["id"]
    assert reregistered["uuid"] == client_uuid
    assert reregistered["content_hash"] == HASH_B

    tags = alice.get(f"/groups/{group_id}/files/{file['id']}/tags").json()
    assert [t["name"] for t in tags] == ["kept"]
    notes = alice.get(f"/groups/{group_id}/files/{file['id']}/notes").json()
    assert [n["body"] for n in notes] == ["kept note"]

    # Not a duplicate listing.
    assert len(alice.get(f"/groups/{group_id}/files").json()) == 1


def test_removing_a_file_from_a_group_leaves_other_groups_alone(alice):
    first = shared_group(alice)
    second = alice.post("/groups", json={"name": "Second"}).json()["id"]

    file = register_file(alice, first)
    other_listing = register_file(alice, second)

    alice.post(f"/groups/{first}/files/{file['id']}/tags", json={"name": "keep"})
    alice.post(f"/groups/{second}/files/{other_listing['id']}/tags", json={"name": "keep"})

    removed = alice.delete(f"/groups/{first}/files/{file['id']}")
    assert removed.status_code == 200, removed.text
    assert removed.json()["detached"] is True
    assert removed.json()["purged"] is False
    assert alice.get(f"/groups/{first}/files").json() == []
    assert len(alice.get(f"/groups/{second}/files").json()) == 1
    assert len(alice.get(f"/groups/{second}/files/{other_listing['id']}/tags").json()) == 1


# ── Removing a file: detaching and destroying are different acts ──────────────


def _stored_file(account, group_id, monkeypatch, content_hash=HASH_A, name="a.pdf"):
    """Register and upload one file, with B2 stubbed out. Returns the file."""
    from app import storage as storage_module

    monkeypatch.setattr(
        storage_module.storage, "upload", lambda content, name: "b2-file-id"
    )
    file = register_file(account, group_id, content_hash, name)
    uploaded = account.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": (name, b"pdf-a", "application/pdf")},
    )
    assert uploaded.status_code == 200, uploaded.text
    return file


def test_purging_deletes_the_stored_blob_and_the_record(alice, monkeypatch):
    from app import storage as storage_module

    group_id = shared_group(alice)
    file = _stored_file(alice, group_id, monkeypatch)

    deleted: list[tuple[str, str]] = []
    monkeypatch.setattr(
        storage_module.storage,
        "delete",
        lambda file_id, file_name: deleted.append((file_id, file_name)),
    )

    response = alice.delete(f"/groups/{group_id}/files/{file['id']}?purge=true")
    assert response.status_code == 200, response.text
    body = response.json()
    assert body["purged"] is True
    assert body["still_referenced"] is False
    assert deleted == [("b2-file-id", f"files/{HASH_A[:2]}/{HASH_A}.pdf")]
    assert alice.get(f"/groups/{group_id}/files").json() == []


def test_only_the_owner_may_delete_the_stored_copy(alice, bob, monkeypatch):
    from app import storage as storage_module

    group_id = shared_group(alice, bob)
    file = _stored_file(alice, group_id, monkeypatch)

    deleted: list[str] = []
    monkeypatch.setattr(
        storage_module.storage,
        "delete",
        lambda file_id, file_name: deleted.append(file_id),
    )

    refused = bob.delete(f"/groups/{group_id}/files/{file['id']}?purge=true")
    assert refused.status_code == 403
    assert refused.json()["code"] == "forbidden"
    # Refused before anything happened: the group still lists it and the blob
    # was never touched.
    assert deleted == []
    assert len(alice.get(f"/groups/{group_id}/files").json()) == 1

    # Detaching without a purge is still an everyday act for a member.
    plain = bob.delete(f"/groups/{group_id}/files/{file['id']}")
    assert plain.status_code == 200, plain.text
    assert plain.json()["purged"] is False
    assert deleted == []


def test_a_purge_spares_a_blob_another_group_still_shares(alice, monkeypatch):
    from app import storage as storage_module

    first = shared_group(alice)
    second = alice.post("/groups", json={"name": "Second"}).json()["id"]
    file = _stored_file(alice, first, monkeypatch)
    register_file(alice, second, HASH_A, "a.pdf")

    deleted: list[str] = []
    monkeypatch.setattr(
        storage_module.storage,
        "delete",
        lambda file_id, file_name: deleted.append(file_id),
    )

    response = alice.delete(f"/groups/{first}/files/{file['id']}?purge=true")
    assert response.status_code == 200, response.text
    body = response.json()
    assert body["detached"] is True
    assert body["purged"] is False
    assert body["still_referenced"] is True
    assert deleted == []

    # The other group's copy is untouched and still downloadable.
    theirs = alice.get(f"/groups/{second}/files").json()
    assert len(theirs) == 1 and theirs[0]["uploaded"] is True


# ── Tags: races are resolved by leaving things be ─────────────────────────────


def test_two_people_adding_the_same_tag_both_succeed(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/tags"

    first = alice.post(url, json={"name": "urgent"})
    second = bob.post(url, json={"name": "urgent"})

    assert first.status_code == 200
    assert second.status_code == 200
    # One tag, not two, and nobody saw an error.
    assert [t["name"] for t in second.json()] == ["urgent"]


def test_tag_names_collide_case_insensitively(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/tags"

    alice.post(url, json={"name": "Taxes"})
    bob.post(url, json={"name": "taxes"})

    tags = alice.get(f"/groups/{group_id}/tags").json()
    assert len(tags) == 1


def test_creating_an_existing_tag_returns_it_instead_of_conflicting(alice, bob):
    group_id = shared_group(alice, bob)

    mine = alice.post(f"/groups/{group_id}/tags", json={"name": "archive"})
    theirs = bob.post(f"/groups/{group_id}/tags", json={"name": "archive"})

    assert mine.status_code == theirs.status_code == 200
    assert mine.json()["id"] == theirs.json()["id"]


def test_removing_an_already_removed_tag_still_succeeds(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/tags"

    tag_id = alice.post(url, json={"name": "draft"}).json()[0]["id"]
    assert alice.delete(f"{url}/{tag_id}").status_code == 204
    # Bob races Alice to the same removal and is not punished for losing.
    assert bob.delete(f"{url}/{tag_id}").status_code == 204


def test_set_file_tags_replaces_only_this_groups_tags(alice):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/tags"

    alice.put(url, json={"names": ["alpha", "beta", "gamma"]})
    assert {t["name"] for t in alice.get(url).json()} == {"alpha", "beta", "gamma"}

    alice.put(url, json={"names": ["beta", "delta"]})
    assert {t["name"] for t in alice.get(url).json()} == {"beta", "delta"}

    # Duplicates and blanks in the payload are ignored rather than rejected.
    alice.put(url, json={"names": ["beta", "BETA", "  ", "delta"]})
    assert {t["name"] for t in alice.get(url).json()} == {"beta", "delta"}


def test_renaming_onto_an_existing_tag_is_the_one_tag_conflict(alice):
    group_id = shared_group(alice)
    first = alice.post(f"/groups/{group_id}/tags", json={"name": "one"}).json()
    alice.post(f"/groups/{group_id}/tags", json={"name": "two"})

    clash = alice.patch(
        f"/groups/{group_id}/tags/{first['id']}", json={"name": "two"}
    )
    assert clash.status_code == 409
    assert clash.json()["code"] == "tag_exists"


def test_tag_vocabulary_does_not_leak_across_groups(alice, bob):
    group_id = shared_group(alice, bob)
    alice.post(f"/groups/{group_id}/tags", json={"name": "shared-tag"})

    private = alice.get("/groups").json()
    personal_id = next(g["id"] for g in private if g["is_personal"])
    alice.post(f"/groups/{personal_id}/tags", json={"name": "private-tag"})

    assert {t["name"] for t in alice.get("/tags").json()} == {
        "shared-tag",
        "private-tag",
    }
    # Bob shares only the Research group, so he never sees Alice's private tag.
    assert {t["name"] for t in bob.get("/tags").json()} == {"shared-tag"}


# ── Notes: only the author may edit or delete ─────────────────────────────────


def test_group_members_all_see_notes(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    alice.post(url, json={"body": "Check section 3."})
    bob.post(url, json={"body": "Agreed."})

    seen = bob.get(url).json()
    assert [n["body"] for n in seen] == ["Check section 3.", "Agreed."]
    assert [n["author_name"] for n in seen] == ["Alice", "Bob"]
    # editable marks which ones the client may offer edit/delete on.
    assert [n["editable"] for n in seen] == [False, True]


def test_only_the_author_may_edit_or_delete_a_note(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    note = alice.post(url, json={"body": "Alice's note."}).json()

    blocked_edit = bob.patch(f"/notes/{note['id']}", json={"body": "Bob was here"})
    assert blocked_edit.status_code == 403
    assert "Alice" in blocked_edit.json()["message"]

    blocked_delete = bob.delete(f"/notes/{note['id']}")
    assert blocked_delete.status_code == 403

    # The note is untouched.
    assert alice.get(url).json()[0]["body"] == "Alice's note."

    # The author can do both.
    assert alice.patch(f"/notes/{note['id']}", json={"body": "Edited."}).status_code == 200
    assert alice.delete(f"/notes/{note['id']}").status_code == 204
    assert alice.get(url).json() == []


def test_group_owner_is_not_exempt_from_the_author_rule(alice, bob):
    """Owning the group does not grant authority over other people's words."""
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    bobs_note = bob.post(url, json={"body": "Bob's opinion."}).json()

    assert alice.patch(f"/notes/{bobs_note['id']}", json={"body": "no"}).status_code == 403
    assert alice.delete(f"/notes/{bobs_note['id']}").status_code == 403


def test_a_stale_edit_is_rejected_with_the_current_text(alice):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    note = alice.post(url, json={"body": "v1"}).json()
    assert note["version"] == 1

    # Alice edits from her laptop.
    updated = alice.patch(f"/notes/{note['id']}", json={"body": "v2", "version": 1})
    assert updated.status_code == 200
    assert updated.json()["version"] == 2

    # Her desktop still thinks the note is at v1.
    stale = alice.patch(f"/notes/{note['id']}", json={"body": "v2-other", "version": 1})
    assert stale.status_code == 409
    assert stale.json()["code"] == "stale_note"
    assert stale.json()["detail"]["current_body"] == "v2"

    # Nothing was lost.
    assert alice.get(url).json()[0]["body"] == "v2"


def test_non_members_cannot_read_or_write_notes(alice, bob):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    note = alice.post(url, json={"body": "private"}).json()

    assert bob.get(url).status_code == 404
    assert bob.post(url, json={"body": "intruding"}).status_code == 404
    assert bob.patch(f"/notes/{note['id']}", json={"body": "x"}).status_code == 404
    assert bob.delete(f"/notes/{note['id']}").status_code == 404


def test_notes_do_not_leak_between_groups_sharing_a_file(alice, bob):
    """The same PDF in two groups keeps two separate conversations."""
    shared = shared_group(alice, bob)
    personal_id = next(g["id"] for g in alice.get("/groups").json() if g["is_personal"])

    shared_listing = register_file(alice, shared)
    file = register_file(alice, personal_id)

    alice.post(
        f"/groups/{personal_id}/files/{file['id']}/notes", json={"body": "just for me"}
    )
    alice.post(
        f"/groups/{shared}/files/{shared_listing['id']}/notes", json={"body": "for the team"}
    )

    team_view = bob.get(f"/groups/{shared}/files/{shared_listing['id']}/notes").json()
    assert [n["body"] for n in team_view] == ["for the team"]


# ── Sync ──────────────────────────────────────────────────────────────────────


def test_sync_status_lists_files_awaiting_upload(alice):
    group_id = shared_group(alice)
    register_file(alice, group_id, HASH_A, "a.pdf")
    register_file(alice, group_id, HASH_B, "b.pdf")

    status = alice.get(f"/groups/{group_id}/sync-status").json()
    assert status["total_files"] == 2
    assert status["uploaded_files"] == 0
    assert len(status["pending"]) == 2
    # The full list rides along so a client can work out its download side —
    # which files the group has that this machine does not — in one round trip.
    assert {f["content_hash"] for f in status["files"]} == {HASH_A, HASH_B}


def test_sync_status_separates_uploaded_files_from_pending_ones(alice, monkeypatch):
    group_id = shared_group(alice)
    _stored_file(alice, group_id, monkeypatch, HASH_A, "a.pdf")
    register_file(alice, group_id, HASH_B, "b.pdf")

    status = alice.get(f"/groups/{group_id}/sync-status").json()
    assert status["uploaded_files"] == 1
    assert [f["content_hash"] for f in status["pending"]] == [HASH_B]
    assert len(status["files"]) == 2
    assert {f["content_hash"]: f["uploaded"] for f in status["files"]} == {
        HASH_A: True,
        HASH_B: False,
    }


def test_upload_rejects_bytes_that_do_not_match_the_registration(alice):
    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A)

    response = alice.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": ("a.pdf", b"different bytes", "application/pdf")},
    )
    assert response.status_code == 400
    assert "changed on disk" in response.json()["message"]


def test_upload_reports_missing_storage_configuration_clearly(alice):
    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A)

    response = alice.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": ("a.pdf", b"pdf-a", "application/pdf")},
    )
    # No PDFORG_B2_* set in the test environment, so this is the honest answer.
    assert response.status_code == 503
    assert response.json()["code"] == "storage_unconfigured"


def test_a_file_whose_bytes_were_never_uploaded_cannot_be_downloaded(alice):
    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A, "a.pdf")

    response = alice.get(f"/groups/{group_id}/files/{file['id']}/content")
    assert response.status_code == 409
    assert response.json()["code"] == "not_uploaded"
    assert "a.pdf" in response.json()["message"]


def test_downloading_returns_the_stored_bytes_to_a_member(alice, bob, monkeypatch):
    from app import storage as storage_module

    monkeypatch.setattr(
        storage_module.storage, "upload", lambda content, name: "b2-file-id"
    )
    monkeypatch.setattr(
        storage_module.storage, "download", lambda file_id: b"pdf-a"
    )

    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A, "a.pdf")
    uploaded = alice.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": ("a.pdf", b"pdf-a", "application/pdf")},
    )
    assert uploaded.status_code == 200, uploaded.text

    # The whole point of the share-code flow: Bob holds no copy of this PDF and
    # gets the real bytes from the server.
    code = alice.get(f"/groups/{group_id}").json()["share_code"]
    assert bob.post("/groups/join", json={"share_code": code}).status_code == 200

    response = bob.get(f"/groups/{group_id}/files/{file['id']}/content")
    assert response.status_code == 200, response.text
    assert response.content == b"pdf-a"
    assert response.headers["content-type"] == "application/pdf"
    assert response.headers["x-content-sha256"] == HASH_A
    assert "a.pdf" in response.headers["content-disposition"]


def test_a_non_member_cannot_download(alice, bob, monkeypatch):
    from app import storage as storage_module

    monkeypatch.setattr(
        storage_module.storage, "upload", lambda content, name: "b2-file-id"
    )
    monkeypatch.setattr(
        storage_module.storage, "download", lambda file_id: b"pdf-a"
    )

    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A, "a.pdf")
    alice.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": ("a.pdf", b"pdf-a", "application/pdf")},
    )

    assert bob.get(f"/groups/{group_id}/files/{file['id']}/content").status_code == 404


def test_a_blob_that_does_not_match_its_checksum_is_refused(alice, monkeypatch):
    from app import storage as storage_module

    monkeypatch.setattr(
        storage_module.storage, "upload", lambda content, name: "b2-file-id"
    )
    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A, "a.pdf")
    alice.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": ("a.pdf", b"pdf-a", "application/pdf")},
    )

    # Storage hands back something other than what was stored under this hash.
    monkeypatch.setattr(
        storage_module.storage, "download", lambda file_id: b"tampered"
    )
    response = alice.get(f"/groups/{group_id}/files/{file['id']}/content")
    assert response.status_code == 502
    assert response.json()["code"] == "storage_corrupt"


def test_download_reports_missing_storage_configuration_clearly(alice, monkeypatch):
    from app import storage as storage_module

    monkeypatch.setattr(
        storage_module.storage, "upload", lambda content, name: "b2-file-id"
    )
    group_id = shared_group(alice)
    file = register_file(alice, group_id, HASH_A, "a.pdf")
    alice.post(
        f"/groups/{group_id}/files/{file['id']}/upload",
        files={"content": ("a.pdf", b"pdf-a", "application/pdf")},
    )

    # Real storage, no PDFORG_B2_* in the environment.
    response = alice.get(f"/groups/{group_id}/files/{file['id']}/content")
    assert response.status_code == 503
    assert response.json()["code"] == "storage_unconfigured"


# ── Error shape ───────────────────────────────────────────────────────────────


def test_every_error_carries_code_and_message(client, alice):
    for response in (
        client.get("/groups"),
        alice.get("/groups/99999"),
        client.post("/auth/register", json={"email": "bad", "password": "x"}),
    ):
        body = response.json()
        assert set(body) >= {"code", "message"}
        assert isinstance(body["message"], str) and body["message"]


# ── Highlights, threads and sync ──────────────────────────────────────────────

QUAD = [[0.1, 0.2], [0.5, 0.2], [0.5, 0.22], [0.1, 0.22]]


def highlight(account, url, client_id=None, **extra):
    payload = {
        "kind": "highlight",
        "page": 2,
        "geometry": [QUAD],
        "quote": "sparse attention",
        "client_id": client_id or str(uuid_module.uuid4()),
        **extra,
    }
    response = account.post(url, json=payload)
    assert response.status_code == 201, response.text
    return response.json()


def test_a_highlight_starts_a_thread_everyone_can_reply_to(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    mark = highlight(alice, url)
    assert mark["kind"] == "highlight"
    assert mark["page"] == 2 and mark["geometry"] == [QUAD]
    assert mark["body"] == "" and mark["anchor_current"]

    reply = bob.post(url, json={"body": "Why block-sparse?", "parent_id": mark["id"]}).json()
    nested = alice.post(url, json={"body": "See 4.2", "parent_id": reply["id"]}).json()
    assert reply["parent_id"] == mark["id"]
    # A reply to a reply joins the same thread.
    assert nested["parent_id"] == mark["id"]

    seen = bob.get(url).json()
    assert [n["id"] for n in seen] == [mark["id"], reply["id"], nested["id"]]


def test_sync_by_rev_returns_only_what_changed_including_deletions(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    mark = highlight(alice, url)
    reply = bob.post(url, json={"body": "+1", "parent_id": mark["id"]}).json()
    everything = bob.get(url, params={"since": 0}).json()
    assert [n["id"] for n in everything] == [mark["id"], reply["id"]]
    cursor = max(n["rev"] for n in everything)
    assert bob.get(url, params={"since": cursor}).json() == []

    alice.patch(f"/notes/{mark['id']}", json={"body": "Key idea"})
    changed = bob.get(url, params={"since": cursor}).json()
    assert [(n["id"], n["body"]) for n in changed] == [(mark["id"], "Key idea")]
    cursor = changed[-1]["rev"]

    assert alice.delete(f"/notes/{mark['id']}").status_code == 204
    gone = bob.get(url, params={"since": cursor}).json()
    assert {n["id"] for n in gone} == {mark["id"], reply["id"]}
    assert all(n["deleted"] and n["body"] == "" and n["geometry"] is None for n in gone)
    assert bob.get(url).json() == []


def test_a_retried_create_returns_the_first_copy(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"

    first = highlight(alice, url, client_id="c0ffee-0001")
    again = highlight(alice, url, client_id="c0ffee-0001")
    assert again["id"] == first["id"]
    assert len(alice.get(url).json()) == 1

    stolen = bob.post(url, json={"body": "hi", "client_id": "c0ffee-0001"})
    assert stolen.status_code == 409
    assert stolen.json()["code"] == "client_id_taken"


def test_anchors_are_validated(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    other = register_file(alice, group_id, content_hash=HASH_B, name="other.pdf")
    url = f"/groups/{group_id}/files/{file['id']}/notes"
    mark = highlight(alice, url)

    assert alice.post(url, json={"kind": "highlight"}).status_code == 422
    assert alice.post(url, json={"kind": "ink", "page": 1}).status_code == 422
    outside = {"kind": "highlight", "page": 0, "geometry": [[[1.4, 0.2]]]}
    assert alice.post(url, json=outside).status_code == 422
    anchored_reply = {"body": "x", "parent_id": mark["id"], "page": 0, "geometry": [QUAD]}
    assert alice.post(url, json=anchored_reply).status_code == 422
    assert alice.post(url, json={"body": "   "}).status_code == 400
    assert alice.post(url, json={"body": "", "parent_id": mark["id"]}).status_code == 400

    other_url = f"/groups/{group_id}/files/{other['id']}/notes"
    wrong_file = bob.post(other_url, json={"body": "x", "parent_id": mark["id"]})
    assert wrong_file.status_code == 404

    pinned = alice.post(url, json={"body": "Typo here", "page": 0, "geometry": [[[0.3, 0.4]]]})
    assert pinned.status_code == 201 and pinned.json()["kind"] == "note"


def test_any_member_resolves_a_thread_but_only_the_author_edits_it(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    url = f"/groups/{group_id}/files/{file['id']}/notes"
    mark = highlight(alice, url)
    reply = bob.post(url, json={"body": "done?", "parent_id": mark["id"]}).json()

    resolved = bob.post(f"/notes/{mark['id']}/resolve", json={"resolved": True})
    assert resolved.status_code == 200
    assert resolved.json()["resolved_at"] is not None
    assert resolved.json()["rev"] > mark["rev"]

    assert bob.post(f"/notes/{reply['id']}/resolve", json={"resolved": True}).status_code == 400
    assert bob.patch(f"/notes/{mark['id']}", json={"body": "mine now"}).status_code == 403

    reopened = alice.post(f"/notes/{mark['id']}/resolve", json={"resolved": False}).json()
    assert reopened["resolved_at"] is None


def test_an_anchor_goes_stale_when_the_pdf_changes(alice):
    group_id = shared_group(alice)
    client_uuid = str(uuid_module.uuid4())
    file = register_file(alice, group_id, uuid=client_uuid)
    url = f"/groups/{group_id}/files/{file['id']}/notes"
    highlight(alice, url)
    alice.post(url, json={"body": "about the whole paper"})

    register_file(alice, group_id, content_hash=HASH_B, uuid=client_uuid)
    marks = {n["kind"]: n["anchor_current"] for n in alice.get(url).json()}
    assert marks == {"highlight": False, "note": True}


def _socket(client, account):
    ws = client.websocket_connect("/ws")
    session = ws.__enter__()
    session.send_json({"type": "auth", "token": account.token})
    return ws, session


def test_presence_tells_the_group_who_is_reading(client, alice, bob, carol):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    # One event loop for every socket, so a broadcast can reach the others.
    with client:
        _presence_round_trip(client, alice, bob, carol, group_id, file)


def _presence_round_trip(client, alice, bob, carol, group_id, file):
    alice_ws, alice_socket = _socket(client, alice)
    bob_ws, bob_socket = _socket(client, bob)
    carol_ws, carol_socket = _socket(client, carol)
    try:
        # Carol is not a member, so her claim is ignored rather than broadcast.
        carol_socket.send_json({"type": "viewing", "group_id": group_id, "file_id": file["id"]})
        alice_socket.send_json({"type": "viewing", "group_id": group_id, "file_id": file["id"]})
        event = bob_socket.receive_json()
        assert event["type"] == "presence" and event["file_id"] == file["id"]
        assert event["viewers"] == [{"user_id": alice.id, "name": "Alice"}]

        alice_socket.send_json({"type": "left"})
        assert bob_socket.receive_json()["viewers"] == []
    finally:
        for ws in (alice_ws, bob_ws, carol_ws):
            ws.__exit__(None, None, None)


# ── AI help ───────────────────────────────────────────────────────────────────

import json  # noqa: E402

import httpx  # noqa: E402
import pytest  # noqa: E402

from app.config import get_settings  # noqa: E402
from app.routers import ai as ai_router  # noqa: E402


def _gemini_answer(text):
    return {"candidates": [{"content": {"role": "model", "parts": [{"text": text}]}}]}


@pytest.fixture
def gemini(monkeypatch):
    """A fake Gemini that records what it was sent and answers in turn."""
    settings = get_settings()
    monkeypatch.setattr(settings, "gemini_api_key", "test-key")
    monkeypatch.setattr(settings, "gemini_model", "test-model")
    monkeypatch.setattr(settings, "ai_requests_per_hour", 60)
    ai_router._calls.clear()

    class Fake:
        sent: list[httpx.Request] = []
        replies: list[httpx.Response] = []

        def payload(self, index=-1):
            return json.loads(self.sent[index].content)

    fake = Fake()
    fake.sent = []
    fake.replies = []

    def handle(request: httpx.Request) -> httpx.Response:
        fake.sent.append(request)
        if fake.replies:
            return fake.replies.pop(0)
        return httpx.Response(200, json=_gemini_answer(f"answer {len(fake.sent)}"))

    monkeypatch.setattr(ai_router, "transport", httpx.MockTransport(handle))
    return fake


def test_ai_is_off_without_a_key(alice, monkeypatch):
    monkeypatch.setattr(get_settings(), "gemini_api_key", "")
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/ai"

    assert alice.get("/ai/status").json() == {"configured": False, "model": None}
    refused = alice.post(f"{base}/summary", json={"text": "Some paper."})
    assert refused.status_code == 503
    assert refused.json()["code"] == "ai_not_configured"
    assert alice.post(f"{base}/explain", json={"selection": "x"}).status_code == 503
    assert alice.get(f"{base}/summary").status_code == 404


def test_a_summary_is_written_once_and_shared_with_the_group(alice, bob, gemini):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/ai"

    assert alice.get("/ai/status").json() == {"configured": True, "model": "test-model"}
    assert bob.get(f"{base}/summary").status_code == 404

    made = alice.post(f"{base}/summary", json={"text": "We study sparse attention."})
    assert made.status_code == 200, made.text
    assert made.json()["text"] == "answer 1" and not made.json()["cached"]
    request = gemini.sent[0]
    assert request.headers["x-goog-api-key"] == "test-key"
    assert "models/test-model:generateContent" in str(request.url)
    assert "We study sparse attention." in json.dumps(gemini.payload())

    seen = bob.get(f"{base}/summary").json()
    assert seen["text"] == "answer 1" and seen["cached"]
    again = bob.post(f"{base}/summary", json={"text": "We study sparse attention."}).json()
    assert again["cached"] and len(gemini.sent) == 1

    redone = bob.post(f"{base}/summary", json={"text": "We study sparse attention.", "refresh": True})
    assert redone.json()["text"] == "answer 2" and len(gemini.sent) == 2
    assert alice.get(f"{base}/summary").json()["text"] == "answer 2"


def test_a_summary_stays_with_its_group_and_its_content(alice, carol, gemini):
    group_id = shared_group(alice)
    client_uuid = str(uuid_module.uuid4())
    file = register_file(alice, group_id, HASH_A, uuid=client_uuid)
    alice.post(f"/groups/{group_id}/files/{file['id']}/ai/summary", json={"text": "Paper A."})

    assert carol.get(f"/groups/{group_id}/files/{file['id']}/ai/summary").status_code == 404

    other_group = shared_group(alice)
    same_content = register_file(alice, other_group, HASH_A)
    assert alice.get(f"/groups/{other_group}/files/{same_content['id']}/ai/summary").status_code == 404

    register_file(alice, group_id, HASH_B, uuid=client_uuid)
    assert alice.get(f"/groups/{group_id}/files/{file['id']}/ai/summary").status_code == 404


def test_explain_and_chat_send_what_the_reader_gave(alice, gemini):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/ai"

    explained = alice.post(
        f"{base}/explain", json={"selection": "block-sparse attention", "context": "Section 3."}
    )
    assert explained.status_code == 200, explained.text
    sent = json.dumps(gemini.payload())
    assert "block-sparse attention" in sent and "Section 3." in sent

    answered = alice.post(
        f"{base}/chat",
        json={
            "text": "Full paper text.",
            "messages": [
                {"role": "user", "text": "What is the dataset?"},
                {"role": "model", "text": "arXiv papers."},
                {"role": "user", "text": "How many?"},
            ],
        },
    )
    assert answered.status_code == 200, answered.text
    contents = gemini.payload()["contents"]
    assert [c["role"] for c in contents] == ["user", "model", "user"]
    assert contents[0]["parts"][0]["text"].startswith("The paper's text:\n\nFull paper text.")
    assert contents[2]["parts"][0]["text"] == "How many?"

    out_of_turn = alice.post(
        f"{base}/chat", json={"messages": [{"role": "model", "text": "Hello"}]}
    )
    assert out_of_turn.status_code == 422


def test_a_question_about_a_passage_sends_the_passage_not_the_paper(alice, gemini):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    answered = alice.post(
        f"/groups/{group_id}/files/{file['id']}/ai/chat",
        json={
            "passage": "block-sparse attention",
            "text": "Page 3 text.",
            "messages": [{"role": "user", "text": "Why blocks?"}],
        },
    )
    assert answered.status_code == 200, answered.text
    first = gemini.payload()["contents"][0]["parts"][0]["text"]
    assert first.startswith("The reader selected this passage")
    assert "block-sparse attention" in first and "Page 3 text." in first
    assert first.endswith("Why blocks?")
    assert "passage they selected" in json.dumps(gemini.payload()["systemInstruction"])


def test_ai_helps_with_a_paper_outside_any_group(client, alice, gemini):
    explained = alice.post("/ai/explain", json={"selection": "a passage"})
    asked = alice.post(
        "/ai/chat", json={"text": "Paper.", "messages": [{"role": "user", "text": "What?"}]}
    )
    summary = alice.post("/ai/summary", json={"text": "Paper."})
    assert [r.status_code for r in (explained, asked, summary)] == [200, 200, 200]
    assert summary.json()["cached"] is False
    assert client.post("/ai/explain", json={"selection": "a passage"}).status_code == 401


def test_a_comment_can_say_it_was_written_by_ai(alice, bob):
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    path = f"/groups/{group_id}/files/{file['id']}/notes"
    made = alice.post(path, json={"body": "**Summary.** It is about attention.", "ai": True})
    assert made.status_code == 201, made.text
    assert made.json()["ai"] is True
    plain = alice.post(path, json={"body": "My own words."}).json()
    seen = {n["body"]: n["ai"] for n in bob.get(path).json()}
    assert seen == {"**Summary.** It is about attention.": True, plain["body"]: False}


def test_gemini_failures_come_back_as_a_clear_error(alice, gemini):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/ai"

    gemini.replies = [
        httpx.Response(500, json={"error": {"message": "internal"}}),
        httpx.Response(200, json={"candidates": [{"finishReason": "SAFETY"}]}),
    ]
    for _ in range(2):
        failed = alice.post(f"{base}/explain", json={"selection": "x"})
        assert failed.status_code == 502
        assert failed.json()["code"] == "ai_failed"
    assert alice.get(f"{base}/summary").status_code == 404


def test_ai_requests_are_limited_per_person(alice, bob, gemini, monkeypatch):
    monkeypatch.setattr(get_settings(), "ai_requests_per_hour", 2)
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/ai"

    for _ in range(2):
        assert alice.post(f"{base}/explain", json={"selection": "x"}).status_code == 200
    limited = alice.post(f"{base}/explain", json={"selection": "x"})
    assert limited.status_code == 429
    assert limited.json()["code"] == "ai_rate_limited"
    assert bob.post(f"{base}/explain", json={"selection": "x"}).status_code == 200


# ── Paper details and references ──────────────────────────────────────────────

from app.routers import papers as papers_router  # noqa: E402

OPENALEX_WORK = {
    "id": "https://openalex.org/W2963403868",
    "doi": "https://doi.org/10.48550/arxiv.1706.03762",
    "title": "Attention Is All You Need",
    "publication_year": 2017,
    "type": "article",
    "cited_by_count": 120000,
    "authorships": [
        {"author": {"display_name": "Ashish Vaswani"}},
        {"author": {"display_name": "Noam Shazeer"}},
    ],
    "primary_location": {
        "landing_page_url": "https://arxiv.org/abs/1706.03762",
        "source": {"display_name": "Neural Information Processing Systems"},
    },
    "abstract_inverted_index": {"The": [0], "dominant": [1], "models": [2]},
}


@pytest.fixture
def scholarly(monkeypatch):
    """Fake OpenAlex and Semantic Scholar: answers keyed by URL path."""
    answers: dict[str, tuple[int, dict]] = {}
    asked: list[str] = []

    def handle(request: httpx.Request) -> httpx.Response:
        asked.append(request.url.path)
        status_code, body = answers.get(request.url.path, (404, {}))
        return httpx.Response(status_code, json=body)

    monkeypatch.setattr(papers_router, "transport", httpx.MockTransport(handle))
    return answers, asked


def test_a_paper_is_looked_up_on_openalex_and_shared_with_the_group(alice, bob, carol, scholarly):
    answers, _ = scholarly
    answers["/works/doi:10.48550/arXiv.1706.03762"] = (200, OPENALEX_WORK)
    group_id = shared_group(alice, bob)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/paper"

    assert bob.get(base).status_code == 404
    found = alice.post(f"{base}/resolve", json={"arxiv_id": "1706.03762"})
    assert found.status_code == 200, found.text
    paper = found.json()
    assert paper["title"] == "Attention Is All You Need"
    assert paper["authors"] == ["Ashish Vaswani", "Noam Shazeer"]
    assert paper["year"] == 2017 and paper["venue"] == "Neural Information Processing Systems"
    assert paper["doi"] == "10.48550/arxiv.1706.03762" and paper["arxiv_id"] == "1706.03762"
    assert paper["abstract"] == "The dominant models"
    assert paper["openalex_id"] == "W2963403868" and paper["source"] == "openalex"

    assert bob.get(base).json()["title"] == "Attention Is All You Need"
    assert carol.get(base).status_code == 404


def test_semantic_scholar_fills_in_when_openalex_has_nothing(alice, scholarly):
    answers, asked = scholarly
    answers["/graph/v1/paper/DOI:10.1145/3442188.3445922"] = (
        200,
        {
            "title": "On the Dangers of Stochastic Parrots",
            "authors": [{"name": "Emily M. Bender"}, {"name": "Timnit Gebru"}],
            "year": 2021,
            "venue": "FAccT",
            "externalIds": {"DOI": "10.1145/3442188.3445922"},
            "citationCount": 4000,
        },
    )
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/paper"

    paper = alice.post(f"{base}/resolve", json={"doi": "10.1145/3442188.3445922"}).json()
    assert asked[0].startswith("/works/doi:")
    assert paper["source"] == "semanticscholar" and paper["authors"][1] == "Timnit Gebru"

    missing = alice.post(f"{base}/resolve", json={"doi": "10.9999/nothing.here"})
    assert missing.status_code == 404 and missing.json()["code"] == "paper_not_found"
    assert alice.post(f"{base}/resolve", json={"doi": "not a doi"}).status_code == 422
    assert alice.post(f"{base}/resolve", json={}).status_code == 422


def test_details_typed_by_hand_are_kept_over_a_lookup(alice, scholarly):
    answers, _ = scholarly
    answers["/works/doi:10.48550/arXiv.1706.03762"] = (200, OPENALEX_WORK)
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    base = f"/groups/{group_id}/files/{file['id']}/paper"

    edited = alice.put(
        base, json={"title": "My Notes Copy", "authors": [" A. Person ", ""], "year": 2020}
    )
    assert edited.status_code == 200, edited.text
    assert edited.json()["authors"] == ["A. Person"] and edited.json()["edited"]
    kept = alice.post(f"{base}/resolve", json={"arxiv_id": "1706.03762"}).json()
    assert kept["title"] == "My Notes Copy"


def test_references_export_as_bibtex_and_ris(alice, scholarly):
    answers, _ = scholarly
    work = dict(OPENALEX_WORK, title="Attention & {Everything} 100% Needed")
    answers["/works/doi:10.48550/arXiv.1706.03762"] = (200, work)
    group_id = shared_group(alice)
    known = register_file(alice, group_id, HASH_A, "attention.pdf")
    conference = dict(OPENALEX_WORK, type="conference-paper")
    answers["/works/doi:10.1000/conf.1"] = (200, conference)
    talk = register_file(alice, group_id, hashlib.sha256(b"pdf-c").hexdigest(), "talk.pdf")
    alice.post(f"/groups/{group_id}/files/{talk['id']}/paper/resolve", json={"doi": "10.1000/conf.1"})
    register_file(alice, group_id, HASH_B, "Unknown Draft.pdf")
    alice.post(f"/groups/{group_id}/files/{known['id']}/paper/resolve", json={"arxiv_id": "1706.03762"})

    bib = alice.get(f"/groups/{group_id}/references", params={"format": "bibtex"}).json()
    assert bib["count"] == 3
    assert "@inproceedings{vaswani2017attentiona," in bib["text"]
    assert "booktitle = {Neural Information Processing Systems}" in bib["text"]
    assert "@article{vaswani2017attention," in bib["text"]
    assert r"title = {{Attention \& \{Everything\} 100\% Needed}}" in bib["text"]
    assert "author = {Ashish Vaswani and Noam Shazeer}" in bib["text"]
    assert "eprint = {1706.03762}" in bib["text"]
    assert "title = {{Unknown Draft}}" in bib["text"]

    ris = alice.get(f"/groups/{group_id}/references", params={"format": "ris"}).json()["text"]
    assert "TY  - JOUR" in ris and "AU  - Noam Shazeer" in ris and "PY  - 2017" in ris
    assert ris.count("ER  - ") == 3 and "TY  - CONF" in ris

    one = alice.get(
        f"/groups/{group_id}/references", params={"format": "bibtex", "file_id": known["id"]}
    ).json()
    assert one["count"] == 1
    assert alice.get(f"/groups/{group_id}/references", params={"format": "csv"}).status_code == 422


# ── Citation graph ────────────────────────────────────────────────────────────


def oa_work(work_id: str, title: str, year: int, cited: int, refs=(), doi=None) -> dict:
    return {
        "id": f"https://openalex.org/{work_id}",
        "doi": f"https://doi.org/{doi}" if doi else None,
        "title": title,
        "publication_year": year,
        "cited_by_count": cited,
        "authorships": [{"author": {"display_name": f"Author {work_id}"}}],
        "referenced_works": [f"https://openalex.org/{r}" for r in refs],
    }


@pytest.fixture
def openalex(monkeypatch):
    """A tiny OpenAlex: W1 and W2 are in the group, both cite W9; W5 cites W1."""
    works = {
        "W1": oa_work("W1", "Paper One", 2019, 50, refs=["W9", "W8", "W2"], doi="10.1000/one"),
        "W2": oa_work("W2", "Paper Two", 2018, 80, refs=["W9", "W7"], doi="10.1000/two"),
        "W5": oa_work("W5", "A Follow-up", 2022, 3, refs=["W1"]),
        "W7": oa_work("W7", "Only Two Cites This", 2010, 10),
        "W8": oa_work("W8", "Only One Cites This", 2011, 12),
        "W9": oa_work("W9", "The Classic", 2005, 9000),
    }
    asked: list[str] = []

    def handle(request: httpx.Request) -> httpx.Response:
        path, params = request.url.path, request.url.params
        asked.append(path)
        if path.startswith("/works/doi:"):
            doi = path.removeprefix("/works/doi:").lower()
            match = [w for w in works.values() if (w["doi"] or "").lower().endswith(doi)]
            return httpx.Response(200, json=match[0]) if match else httpx.Response(404, json={})
        if path.startswith("/works/W"):
            work = works.get(path.removeprefix("/works/"))
            return httpx.Response(200, json=work) if work else httpx.Response(404, json={})
        if path == "/works":
            kind, _, value = params["filter"].partition(":")
            if kind == "openalex":
                found = [works[w] for w in value.split("|") if w in works]
            else:
                found = [
                    w for w in works.values()
                    if f"https://openalex.org/{value}" in w["referenced_works"]
                ]
            return httpx.Response(200, json={"results": found})
        return httpx.Response(404, json={})

    monkeypatch.setattr(papers_router, "transport", httpx.MockTransport(handle))
    return asked


def listed_paper(client, group_id: int, content: bytes, doi: str) -> int:
    file = register_file(client, group_id, hashlib.sha256(content).hexdigest(), f"{doi}.pdf")
    found = client.post(f"/groups/{group_id}/files/{file['id']}/paper/resolve", json={"doi": doi})
    assert found.status_code == 200, found.text
    return file["id"]


def test_a_papers_graph_shows_its_references_and_citers(alice, bob, carol, openalex):
    group_id = shared_group(alice, bob)
    one = listed_paper(alice, group_id, b"one", "10.1000/one")
    two = listed_paper(alice, group_id, b"two", "10.1000/two")

    graph = bob.get(f"/groups/{group_id}/files/{one}/graph")
    assert graph.status_code == 200, graph.text
    body = graph.json()
    assert body["paper"]["id"] == "W1" and body["paper"]["file_id"] == one
    assert [n["id"] for n in body["references"]] == ["W9", "W2", "W8"]
    assert {n["id"]: n["file_id"] for n in body["references"]}["W2"] == two
    assert [n["id"] for n in body["cited_by"]] == ["W5"]
    assert body["references"][0]["first_author"] == "Author W9"

    asked = len(openalex)
    assert bob.get(f"/groups/{group_id}/files/{one}/graph").status_code == 200
    assert len(openalex) == asked, "a fresh graph is served from the cache"
    assert carol.get(f"/groups/{group_id}/files/{one}/graph").status_code in (403, 404)


def test_the_graph_needs_an_identifier(alice, openalex):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    unknown = alice.get(f"/groups/{group_id}/files/{file['id']}/graph")
    assert unknown.status_code == 404 and unknown.json()["code"] == "paper_unknown"

    alice.put(f"/groups/{group_id}/files/{file['id']}/paper", json={"title": "No Such Paper", "doi": "10.1000/none"})
    missing = alice.get(f"/groups/{group_id}/files/{file['id']}/graph")
    assert missing.status_code == 404 and missing.json()["code"] == "paper_not_found"


def test_papers_the_group_keeps_citing_but_does_not_have(alice, openalex):
    group_id = shared_group(alice)
    one = listed_paper(alice, group_id, b"one", "10.1000/one")
    two = listed_paper(alice, group_id, b"two", "10.1000/two")
    listed_paper(alice, group_id, b"classic-free", "10.1000/one")

    empty = alice.post("/groups", json={"name": "Nothing looked up"}).json()["id"]
    register_file(alice, empty)
    assert alice.get(f"/groups/{empty}/missing").json() == {
        "papers": [], "papers_considered": 0, "papers_total": 1
    }

    before = alice.get(f"/groups/{group_id}/missing").json()
    assert before == {"papers": [], "papers_considered": 0, "papers_total": 3}

    alice.get(f"/groups/{group_id}/files/{one}/graph")
    alice.get(f"/groups/{group_id}/files/{two}/graph")
    after = alice.get(f"/groups/{group_id}/missing").json()
    assert after["papers_considered"] == 2
    assert [(p["id"], p["cited_by_group"]) for p in after["papers"]] == [("W9", 2)]
    assert after["papers"][0]["file_id"] is None


# ── Pictures attached to comments ────────────────────────────────────────────

PNG = b"\x89PNG\r\n\x1a\n" + b"pixels"


def _image_storage(monkeypatch):
    from app import storage as storage_module

    blobs: dict[str, bytes] = {}

    def upload(content, name):
        blobs[name] = content
        return f"id:{name}"

    monkeypatch.setattr(storage_module.storage, "upload", upload)
    monkeypatch.setattr(storage_module.storage, "download", lambda b2_id: blobs[b2_id[3:]])
    return blobs


def test_members_share_comment_images(alice, bob, carol, monkeypatch):
    import hashlib

    blobs = _image_storage(monkeypatch)
    group_id = shared_group(alice, bob)
    name = hashlib.sha256(PNG).hexdigest() + ".png"
    url = f"/groups/{group_id}/images/{name}"

    put = alice.put(url, files={"content": ("a.png", PNG, "image/png")})
    assert put.status_code == 204, put.text
    assert blobs == {f"images/{group_id}/{name}": PNG}
    assert alice.put(url, files={"content": ("a.png", PNG, "image/png")}).status_code == 204

    got = bob.get(url)
    assert got.status_code == 200
    assert got.content == PNG
    assert got.headers["content-type"] == "image/png"
    assert carol.get(url).status_code in (403, 404)
    assert carol.put(url, files={"content": ("a.png", PNG, "image/png")}).status_code in (403, 404)


def test_only_matching_pictures_are_taken(alice, monkeypatch):
    import hashlib

    _image_storage(monkeypatch)
    group_id = shared_group(alice)
    digest = hashlib.sha256(PNG).hexdigest()

    def put(name, body):
        return alice.put(f"/groups/{group_id}/images/{name}", files={"content": ("x", body, "image/png")})

    assert put(f"{digest}.pdf", PNG).status_code == 400
    assert put(f"{digest}.gif", PNG).status_code == 400
    assert put(f"{'0' * 64}.png", PNG).status_code == 400
    pdf = b"%PDF-1.4"
    assert put(f"{hashlib.sha256(pdf).hexdigest()}.png", pdf).status_code == 400
    assert alice.get(f"/groups/{group_id}/images/{'1' * 64}.png").status_code == 404


def test_area_comments_are_kept(alice):
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    created = alice.post(
        f"/groups/{group_id}/files/{file['id']}/notes",
        json={
            "client_id": "area-comment-1",
            "kind": "area",
            "page": 2,
            "geometry": [QUAD],
            "quote": "Figure 3",
            "body": "This plot ![](image:" + "a" * 64 + ".png)",
        },
    )
    assert created.status_code == 201, created.text
    assert created.json()["kind"] == "area"


def test_a_picture_goes_when_no_comment_uses_it(alice, monkeypatch):
    import hashlib

    from app import storage as storage_module

    blobs = _image_storage(monkeypatch)
    deleted: list[str] = []
    monkeypatch.setattr(storage_module.storage, "delete", lambda b2_id, name: deleted.append(name))
    group_id = shared_group(alice)
    file = register_file(alice, group_id)
    name = hashlib.sha256(PNG).hexdigest() + ".png"
    url = f"/groups/{group_id}/images/{name}"
    assert alice.put(url, files={"content": ("a.png", PNG, "image/png")}).status_code == 204
    notes = f"/groups/{group_id}/files/{file['id']}/notes"
    ref = f"![](image:{name})"
    first = alice.post(notes, json={"body": f"one {ref}", "client_id": "picture-one"}).json()
    second = alice.post(notes, json={"body": f"two {ref}", "client_id": "picture-two"}).json()

    assert alice.patch(f"/notes/{first['id']}", json={"body": "one, no picture"}).status_code == 200
    assert deleted == [] and alice.get(url).status_code == 200

    assert alice.delete(f"/notes/{second['id']}").status_code == 204
    assert deleted == [f"images/{group_id}/{name}"]
    assert alice.get(url).status_code == 404
    assert blobs
