"""Bibliographic details for the papers in a group, and their export.

A member's client finds a DOI or arXiv id in the PDF and asks the server to
look it up: OpenAlex first, Semantic Scholar if OpenAlex has nothing. What
comes back, or what a member types in by hand, is kept for the group's listing
of the file and exported as BibTeX or RIS for reference managers.
"""

from __future__ import annotations

import logging
import re
import unicodedata

import httpx
from fastapi import APIRouter, Query, status
from sqlalchemy import select

from ..config import get_settings
from ..deps import CurrentUser, DbSession, group_file_or_404, group_or_404
from ..errors import ApiError, not_found
from ..models import File, GroupFile, PaperMeta
from ..schemas import PaperEdit, PaperOut, PaperResolve, ReferencesOut

router = APIRouter(tags=["papers"])
log = logging.getLogger(__name__)

OPENALEX = "https://api.openalex.org"
SEMANTIC_SCHOLAR = "https://api.semanticscholar.org/graph/v1"
S2_FIELDS = "title,authors,year,venue,abstract,externalIds,url,citationCount,publicationTypes"

# Tests swap in an httpx.MockTransport here.
transport: httpx.BaseTransport | None = None


def http_client() -> httpx.Client:
    return httpx.Client(
        timeout=15.0,
        transport=transport,
        headers={"User-Agent": "PDFOrganizer (+https://github.com/KatoVu/PDFOrganizer)"},
        follow_redirects=True,
    )


def get_json(http: httpx.Client, url: str, **kw) -> dict | None:
    try:
        response = http.get(url, **kw)
    except httpx.HTTPError as exc:
        log.warning("Lookup %s failed: %s", url, exc)
        return None
    if response.status_code != 200:
        if response.status_code != 404:
            log.warning("Lookup %s answered %s", url, response.status_code)
        return None
    return response.json()


def _abstract(inverted: dict | None) -> str | None:
    if not inverted:
        return None
    words: list[tuple[int, str]] = [
        (position, word) for word, positions in inverted.items() for position in positions
    ]
    return " ".join(word for _, word in sorted(words)) or None


def bare_doi(value: str | None) -> str | None:
    if not value:
        return None
    return re.sub(r"^https?://(dx\.)?doi\.org/", "", value, flags=re.IGNORECASE)


def author_names(work: dict) -> list[str]:
    return [
        (a.get("author") or {}).get("display_name", "")
        for a in work.get("authorships") or []
        if (a.get("author") or {}).get("display_name")
    ]


def from_openalex(work: dict) -> dict:
    source = ((work.get("primary_location") or {}).get("source") or {}).get("display_name")
    return {
        "title": work.get("title") or work.get("display_name") or "",
        "authors": author_names(work),
        "year": work.get("publication_year"),
        "venue": source,
        "abstract": _abstract(work.get("abstract_inverted_index")),
        "doi": bare_doi(work.get("doi")),
        "url": (work.get("primary_location") or {}).get("landing_page_url") or work.get("doi"),
        "work_type": work.get("type"),
        "openalex_id": (work.get("id") or "").rsplit("/", 1)[-1] or None,
        "cited_by_count": work.get("cited_by_count"),
        "source": "openalex",
    }


def from_semantic_scholar(paper: dict) -> dict:
    ids = paper.get("externalIds") or {}
    types = paper.get("publicationTypes") or []
    return {
        "title": paper.get("title") or "",
        "authors": [a.get("name") for a in paper.get("authors") or [] if a.get("name")],
        "year": paper.get("year"),
        "venue": paper.get("venue") or None,
        "abstract": paper.get("abstract"),
        "doi": ids.get("DOI"),
        "arxiv_id": ids.get("ArXiv"),
        "url": paper.get("url"),
        "work_type": "article" if "JournalArticle" in types else None,
        "cited_by_count": paper.get("citationCount"),
        "source": "semanticscholar",
    }


def lookup(body: PaperResolve) -> dict | None:
    settings = get_settings()
    params = {"mailto": settings.openalex_mailto} if settings.openalex_mailto else {}
    doi = body.doi or (f"10.48550/arXiv.{body.arxiv_id}" if body.arxiv_id else None)
    with http_client() as http:
        if doi:
            work = get_json(http, f"{OPENALEX}/works/doi:{doi}", params=params)
            if work:
                return from_openalex(work)
        elif body.title:
            found = get_json(
                http, f"{OPENALEX}/works", params={**params, "search": body.title, "per-page": 1}
            )
            results = (found or {}).get("results") or []
            if results:
                return from_openalex(results[0])

        headers = (
            {"x-api-key": settings.semantic_scholar_api_key}
            if settings.semantic_scholar_api_key
            else {}
        )
        if body.doi or body.arxiv_id:
            key = f"DOI:{body.doi}" if body.doi else f"arXiv:{body.arxiv_id}"
            paper = get_json(
                http, f"{SEMANTIC_SCHOLAR}/paper/{key}", params={"fields": S2_FIELDS}, headers=headers
            )
        else:
            found = get_json(
                http,
                f"{SEMANTIC_SCHOLAR}/paper/search",
                params={"query": body.title, "limit": 1, "fields": S2_FIELDS},
                headers=headers,
            )
            data = (found or {}).get("data") or []
            paper = data[0] if data else None
        return from_semantic_scholar(paper) if paper else None


def _out(meta: PaperMeta) -> PaperOut:
    return PaperOut(
        file_id=meta.group_file_id,
        doi=meta.doi,
        arxiv_id=meta.arxiv_id,
        title=meta.title,
        authors=list(meta.authors or []),
        year=meta.year,
        venue=meta.venue,
        abstract=meta.abstract,
        url=meta.url,
        work_type=meta.work_type,
        openalex_id=meta.openalex_id,
        cited_by_count=meta.cited_by_count,
        source=meta.source,
        edited=meta.edited,
    )


@router.get("/groups/{group_id}/files/{file_id}/paper", response_model=PaperOut)
def get_paper(group_id: int, file_id: int, db: DbSession, user: CurrentUser) -> PaperOut:
    group_or_404(db, group_id, user)
    _, link = group_file_or_404(db, group_id, file_id)
    meta = db.get(PaperMeta, link.id)
    if meta is None:
        raise not_found("Details for this paper")
    return _out(meta)


@router.post("/groups/{group_id}/files/{file_id}/paper/resolve", response_model=PaperOut)
def resolve_paper(
    group_id: int, file_id: int, body: PaperResolve, db: DbSession, user: CurrentUser
) -> PaperOut:
    group_or_404(db, group_id, user)
    _, link = group_file_or_404(db, group_id, file_id)
    existing = db.get(PaperMeta, link.id)
    if existing is not None and existing.edited:
        return _out(existing)

    found = lookup(body)
    if not found or not found.get("title"):
        raise ApiError(
            status.HTTP_404_NOT_FOUND,
            "paper_not_found",
            "Neither OpenAlex nor Semantic Scholar knows this paper. You can enter its details by hand.",
        )
    meta = existing or PaperMeta(group_file_id=link.id)
    if existing is None:
        db.add(meta)
    for field, value in found.items():
        setattr(meta, field, value)
    meta.doi = meta.doi or body.doi
    meta.arxiv_id = found.get("arxiv_id") or body.arxiv_id or meta.arxiv_id
    meta.edited = False
    db.commit()
    db.refresh(meta)
    return _out(meta)


@router.put("/groups/{group_id}/files/{file_id}/paper", response_model=PaperOut)
def edit_paper(
    group_id: int, file_id: int, body: PaperEdit, db: DbSession, user: CurrentUser
) -> PaperOut:
    group_or_404(db, group_id, user)
    _, link = group_file_or_404(db, group_id, file_id)
    meta = db.get(PaperMeta, link.id)
    if meta is None:
        meta = PaperMeta(group_file_id=link.id, source="manual")
        db.add(meta)
    for field, value in body.model_dump().items():
        setattr(meta, field, value)
    meta.authors = [a.strip() for a in body.authors if a.strip()]
    meta.edited = True
    db.commit()
    db.refresh(meta)
    return _out(meta)


# ── Export ────────────────────────────────────────────────────────────────────


def _ascii(text: str) -> str:
    return unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()


def _cite_key(entry: dict, taken: set[str]) -> str:
    authors = entry["authors"]
    last = authors[0].split()[-1] if authors else "anon"
    words = [w for w in re.findall(r"[A-Za-z]+", _ascii(entry["title"])) if len(w) > 3]
    base = re.sub(r"[^a-z0-9]", "", _ascii(last).lower()) + str(entry["year"] or "")
    base += words[0].lower() if words else ""
    key, n = base or "paper", 0
    while key in taken:
        n += 1
        key = f"{base}{chr(ord('a') + n - 1)}" if n <= 26 else f"{base}{n}"
    taken.add(key)
    return key


def _bib_escape(text: str) -> str:
    text = text.replace("\\", r"\textbackslash{}")
    for char in "&%$#_{}":
        text = text.replace(char, "\\" + char)
    return text.replace("~", r"\textasciitilde{}").replace("^", r"\textasciicircum{}")


ARTICLE_TYPES = ("article", "journal-article")
PROCEEDINGS_TYPES = ("conference-paper", "proceedings-article")


def _kind(entry: dict) -> str:
    if entry["venue"] and entry["work_type"] in PROCEEDINGS_TYPES:
        return "inproceedings"
    if entry["venue"] and entry["work_type"] in ARTICLE_TYPES:
        return "article"
    return "misc"


def to_bibtex(entries: list[dict]) -> str:
    taken: set[str] = set()
    blocks = []
    for entry in entries:
        kind = _kind(entry)
        venue_field = {"article": "journal", "inproceedings": "booktitle"}.get(kind, "howpublished")
        fields = [("title", "{" + _bib_escape(entry["title"]) + "}")]
        if entry["authors"]:
            fields.append(("author", " and ".join(_bib_escape(a) for a in entry["authors"])))
        if entry["year"]:
            fields.append(("year", str(entry["year"])))
        if entry["venue"]:
            fields.append((venue_field, _bib_escape(entry["venue"])))
        if entry["doi"]:
            fields.append(("doi", _bib_escape(entry["doi"])))
        if entry["arxiv_id"]:
            fields += [("eprint", entry["arxiv_id"]), ("archivePrefix", "arXiv")]
        if entry["url"]:
            fields.append(("url", entry["url"]))
        body = ",\n".join(f"  {name} = {{{value}}}" for name, value in fields)
        blocks.append(f"@{kind}{{{_cite_key(entry, taken)},\n{body}\n}}")
    return "\n\n".join(blocks) + ("\n" if blocks else "")


def to_ris(entries: list[dict]) -> str:
    records = []
    for entry in entries:
        kind = _kind(entry)
        ris_type = {"article": "JOUR", "inproceedings": "CONF"}.get(kind, "GEN")
        lines = [f"TY  - {ris_type}", f"TI  - {entry['title']}"]
        lines += [f"AU  - {author}" for author in entry["authors"]]
        if entry["year"]:
            lines.append(f"PY  - {entry['year']}")
        if entry["venue"]:
            lines.append(f"{'JO' if kind == 'article' else 'T2'}  - {entry['venue']}")
        if entry["doi"]:
            lines.append(f"DO  - {entry['doi']}")
        if entry["url"]:
            lines.append(f"UR  - {entry['url']}")
        if entry["abstract"]:
            lines.append(f"AB  - {' '.join(entry['abstract'].split())}")
        lines.append("ER  - ")
        records.append("\n".join(lines))
    return "\n\n".join(records) + ("\n" if records else "")


@router.get("/groups/{group_id}/references", response_model=ReferencesOut)
def export_references(
    group_id: int,
    db: DbSession,
    user: CurrentUser,
    format: str = Query("bibtex", pattern="^(bibtex|ris)$"),
    file_id: int | None = None,
) -> ReferencesOut:
    group_or_404(db, group_id, user)
    query = (
        select(GroupFile, File, PaperMeta)
        .join(File, File.id == GroupFile.file_id)
        .outerjoin(PaperMeta, PaperMeta.group_file_id == GroupFile.id)
        .where(GroupFile.group_id == group_id)
        .order_by(GroupFile.display_name)
    )
    if file_id is not None:
        query = query.where(GroupFile.id == file_id)
    entries = []
    for link, file, meta in db.execute(query).all():
        name = re.sub(r"\.pdf$", "", link.display_name or file.file_name, flags=re.IGNORECASE)
        entries.append(
            {
                "title": meta.title if meta else name,
                "authors": list(meta.authors or []) if meta else [],
                "year": meta.year if meta else None,
                "venue": meta.venue if meta else None,
                "doi": meta.doi if meta else None,
                "arxiv_id": meta.arxiv_id if meta else None,
                "url": meta.url if meta else None,
                "abstract": meta.abstract if meta else None,
                "work_type": meta.work_type if meta else None,
            }
        )
    if file_id is not None and not entries:
        raise not_found("That file")
    text = to_bibtex(entries) if format == "bibtex" else to_ris(entries)
    return ReferencesOut(format=format, text=text, count=len(entries))
