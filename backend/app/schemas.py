"""Request and response bodies."""

from __future__ import annotations

import re
from datetime import datetime
from typing import Literal

from pydantic import BaseModel, ConfigDict, EmailStr, Field, field_validator, model_validator

HASH_RE = re.compile(r"^[0-9a-f]{64}$")


class ORMModel(BaseModel):
    model_config = ConfigDict(from_attributes=True)


# ── Auth ──────────────────────────────────────────────────────────────────────


class RegisterRequest(BaseModel):
    email: EmailStr
    password: str = Field(min_length=8, max_length=200)
    display_name: str = Field(min_length=1, max_length=120)


class LoginRequest(BaseModel):
    email: EmailStr
    password: str


class RefreshRequest(BaseModel):
    refresh_token: str


class UserOut(ORMModel):
    id: int
    email: str
    display_name: str
    created_at: datetime


class TokenPair(BaseModel):
    access_token: str
    refresh_token: str
    token_type: str = "bearer"
    expires_in: int
    user: UserOut


# ── Groups ────────────────────────────────────────────────────────────────────


class GroupCreate(BaseModel):
    name: str = Field(min_length=1, max_length=200)


class GroupUpdate(BaseModel):
    name: str = Field(min_length=1, max_length=200)


class GroupOut(BaseModel):
    id: int
    name: str
    owner_id: int
    is_personal: bool
    created_at: datetime
    my_role: str
    member_count: int
    file_count: int
    # The string to hand a teammate so they can join. ``None`` for a personal
    # group, which nobody else may join.
    share_code: str | None = None
    # Only set on a group pending deletion: when it was deleted, and when it
    # will be purged for good unless the owner restores it first.
    deleted_at: datetime | None = None
    purge_at: datetime | None = None


class OwnerTransfer(BaseModel):
    user_id: int


class GroupJoin(BaseModel):
    """Redeem a share code. Any hyphenation and casing is accepted."""

    share_code: str = Field(min_length=1, max_length=64)


class MemberOut(BaseModel):
    user_id: int
    email: str
    display_name: str
    role: str
    joined_at: datetime


class MemberAdd(BaseModel):
    email: EmailStr


# ── Files ─────────────────────────────────────────────────────────────────────


class FileRegister(BaseModel):
    """Register a locally scanned PDF into a group.

    ``uuid`` is the identity the client keeps for as long as it tracks this
    file locally, independent of its content. Repeating this call with a uuid
    already registered in the group repoints the existing listing at the new
    ``content_hash`` — the same file, edited — instead of creating a second
    one, which is what keeps an annotated PDF's tags and notes attached to it.
    A uuid the group has not seen before falls back to matching by
    ``content_hash``, so two members registering the same unmodified PDF still
    resolve to one listing.
    """

    uuid: str = Field(min_length=1, max_length=64)
    content_hash: str
    file_name: str = Field(min_length=1, max_length=500)
    file_size_bytes: int = Field(ge=0)
    page_count: int = Field(default=0, ge=0)

    @field_validator("uuid")
    @classmethod
    def _check_uuid(cls, value: str) -> str:
        value = value.strip()
        if not value:
            raise ValueError("must not be empty")
        return value

    @field_validator("content_hash")
    @classmethod
    def _check_hash(cls, value: str) -> str:
        value = value.strip().lower()
        if not HASH_RE.match(value):
            raise ValueError("must be a lower-case hex SHA-256 digest")
        return value


class FileOut(BaseModel):
    id: int
    uuid: str
    content_hash: str
    file_name: str
    file_size_bytes: int
    page_count: int
    added_at: datetime
    added_by: int | None
    uploaded: bool
    uploaded_at: datetime | None
    tags: list[str] = []


class FileRemoveResult(BaseModel):
    """What a DELETE actually did — detaching and purging are separate acts."""

    file_id: int
    #: The group no longer lists the file. Always true on success.
    detached: bool
    #: The blob was deleted from Backblaze and the file record dropped.
    purged: bool
    #: A purge was asked for but skipped because another group still holds the
    #: same content — deleting the blob would break that group's copy.
    still_referenced: bool
    message: str


# ── Tags ──────────────────────────────────────────────────────────────────────


class TagCreate(BaseModel):
    name: str = Field(min_length=1, max_length=120)


class TagOut(ORMModel):
    id: int
    group_id: int
    name: str
    created_by: int | None
    created_at: datetime


class TagAssign(BaseModel):
    name: str = Field(min_length=1, max_length=120)


class TagSet(BaseModel):
    names: list[str]


# ── Notes ─────────────────────────────────────────────────────────────────────


Point = tuple[float, float]
MAX_SHAPE_POINTS = 20000


class NoteCreate(BaseModel):
    body: str = Field(default="", max_length=20000)
    # Generated by the client so a retried send cannot create a second copy.
    client_id: str | None = Field(default=None, min_length=8, max_length=64)
    parent_id: int | None = None
    kind: Literal["note", "highlight", "underline", "ink", "area"] = "note"
    page: int | None = Field(default=None, ge=0, le=100000)
    geometry: list[list[Point]] | None = Field(default=None, max_length=2000)
    quote: str | None = Field(default=None, max_length=5000)
    color: str | None = Field(default=None, pattern=r"^#[0-9a-fA-F]{6}$")
    ai: bool = False

    @model_validator(mode="after")
    def check_anchor(self) -> "NoteCreate":
        anchored = self.page is not None or self.geometry is not None
        if self.parent_id is not None and anchored:
            raise ValueError("A reply belongs to its thread and cannot have its own anchor.")
        if (self.page is None) != (self.geometry is None):
            raise ValueError("A page and a shape go together.")
        if self.kind != "note" and not anchored:
            raise ValueError(f"A {self.kind} needs a page and a shape.")
        if self.geometry is not None:
            if not self.geometry or any(not shape for shape in self.geometry):
                raise ValueError("A shape needs at least one point.")
            if sum(len(shape) for shape in self.geometry) > MAX_SHAPE_POINTS:
                raise ValueError("That shape has too many points.")
            for shape in self.geometry:
                for x, y in shape:
                    if not (-0.05 <= x <= 1.05 and -0.05 <= y <= 1.05):
                        raise ValueError("Shapes are fractions of the page, between 0 and 1.")
        return self


class NoteUpdate(BaseModel):
    body: str | None = Field(default=None, max_length=20000)
    color: str | None = Field(default=None, pattern=r"^#[0-9a-fA-F]{6}$")
    # Version the client last read. Omit to force the write through.
    version: int | None = None


class NoteResolve(BaseModel):
    resolved: bool


class NoteOut(BaseModel):
    id: int
    group_id: int
    file_id: int
    author_id: int
    author_name: str
    body: str
    version: int
    created_at: datetime
    updated_at: datetime
    # True when the caller wrote this note, i.e. the client may offer
    # edit/delete. The server enforces the same rule regardless.
    editable: bool
    client_id: str | None = None
    parent_id: int | None = None
    kind: str = "note"
    page: int | None = None
    geometry: list[list[Point]] | None = None
    quote: str | None = None
    color: str | None = None
    resolved_at: datetime | None = None
    # False once the PDF was re-registered with new bytes after this was drawn.
    anchor_current: bool = True
    ai: bool = False
    rev: int = 0
    deleted: bool = False


# ── Sync ──────────────────────────────────────────────────────────────────────


class SyncStatusOut(BaseModel):
    group_id: int
    total_files: int
    uploaded_files: int
    pending: list[FileOut]
    # Every file in the group, uploaded or not. The server cannot know what a
    # member holds on disk, so the download side of "what is out of sync" is
    # computed on the client — it needs the full list plus each content hash to
    # do it, and shipping it here keeps a sync to one round trip.
    files: list[FileOut]


class UploadResult(BaseModel):
    file_id: int
    uploaded: bool
    already_present: bool
    b2_file_id: str | None
    message: str


# ── AI help ───────────────────────────────────────────────────────────────────

MAX_PAPER_CHARS = 400_000


class AiStatus(BaseModel):
    configured: bool
    model: str | None = None


class AiAnswer(BaseModel):
    text: str
    model: str
    created_at: datetime | None = None
    cached: bool = False


class AiSummaryRequest(BaseModel):
    text: str = Field(min_length=1, max_length=MAX_PAPER_CHARS)
    refresh: bool = False


class AiExplainRequest(BaseModel):
    selection: str = Field(min_length=1, max_length=5000)
    context: str = Field(default="", max_length=60_000)


class AiChatMessage(BaseModel):
    role: Literal["user", "model"]
    text: str = Field(min_length=1, max_length=20_000)


class AiChatRequest(BaseModel):
    messages: list[AiChatMessage] = Field(min_length=1, max_length=40)
    text: str = Field(default="", max_length=MAX_PAPER_CHARS)
    # When set, the questions are about this passage and ``text`` is only the page around it.
    passage: str = Field(default="", max_length=5000)

    @model_validator(mode="after")
    def _turns_alternate(self) -> AiChatRequest:
        for index, message in enumerate(self.messages):
            if message.role != ("user" if index % 2 == 0 else "model"):
                raise ValueError("Messages must alternate, starting with the user.")
        if self.messages[-1].role != "user":
            raise ValueError("The last message must be the user's question.")
        return self


# ── Paper metadata ────────────────────────────────────────────────────────────

DOI_PATTERN = r"^10\.\d{4,9}/\S+$"
ARXIV_PATTERN = r"^(\d{4}\.\d{4,5}|[a-z\-]+(\.[A-Z]{2})?/\d{7})$"


class PaperOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)

    file_id: int
    doi: str | None = None
    arxiv_id: str | None = None
    title: str
    authors: list[str] = []
    year: int | None = None
    venue: str | None = None
    abstract: str | None = None
    url: str | None = None
    work_type: str | None = None
    openalex_id: str | None = None
    cited_by_count: int | None = None
    source: str
    edited: bool = False


class PaperResolve(BaseModel):
    doi: str | None = Field(default=None, max_length=255, pattern=DOI_PATTERN)
    arxiv_id: str | None = Field(default=None, max_length=64, pattern=ARXIV_PATTERN)
    title: str | None = Field(default=None, min_length=8, max_length=500)

    @model_validator(mode="after")
    def _something_to_go_on(self) -> PaperResolve:
        if not (self.doi or self.arxiv_id or self.title):
            raise ValueError("Give a DOI, an arXiv id or a title to look up.")
        return self


class PaperEdit(BaseModel):
    title: str = Field(min_length=1, max_length=2000)
    authors: list[str] = Field(default_factory=list, max_length=500)
    year: int | None = Field(default=None, ge=1000, le=3000)
    venue: str | None = Field(default=None, max_length=1000)
    doi: str | None = Field(default=None, max_length=255, pattern=DOI_PATTERN)
    arxiv_id: str | None = Field(default=None, max_length=64, pattern=ARXIV_PATTERN)
    abstract: str | None = Field(default=None, max_length=20_000)
    url: str | None = Field(default=None, max_length=2000)


class ReferencesOut(BaseModel):
    format: Literal["bibtex", "ris"]
    text: str
    count: int


# ── Citation graph ────────────────────────────────────────────────────────────


class GraphNode(BaseModel):
    id: str
    doi: str | None = None
    title: str
    year: int | None = None
    first_author: str | None = None
    cited_by_count: int | None = None
    # The group's listing of this paper, when the group has it.
    file_id: int | None = None


class GraphOut(BaseModel):
    paper: GraphNode
    references: list[GraphNode]
    cited_by: list[GraphNode]


class MissingNode(GraphNode):
    cited_by_group: int


class MissingOut(BaseModel):
    papers: list[MissingNode]
    # How many of the group's papers have their references loaded.
    papers_considered: int
    papers_total: int
