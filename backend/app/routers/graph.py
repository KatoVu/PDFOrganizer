"""The citation graph around a group's papers.

A paper's references and the works citing it come from OpenAlex, or Semantic
Scholar when OpenAlex doesn't know the paper. Both are public facts, so they
are kept in one cache for every group (``works`` and ``work_refs``); which of
those works a group has is worked out per request from its paper details.
"""

from __future__ import annotations

from datetime import timedelta

from fastapi import APIRouter, Query, status
from sqlalchemy import delete, func, or_, select, update
from sqlalchemy.dialects.postgresql import insert
from sqlalchemy.orm import Session

from ..config import get_settings
from ..deps import CurrentUser, DbSession, group_file_or_404, group_or_404
from ..errors import ApiError
from ..models import GroupFile, PaperMeta, Work, WorkRef, utcnow
from ..schemas import GraphNode, GraphOut, MissingNode, MissingOut
from . import papers

router = APIRouter(tags=["graph"])

FRESH_FOR = timedelta(days=14)
MAX_REFERENCES = 200
MAX_CITERS = 50
OPENALEX_FIELDS = "id,doi,title,publication_year,authorships,cited_by_count"
S2_FIELDS = "paperId,title,year,authors,citationCount,externalIds"
WORK_FIELDS = ("doi", "title", "year", "first_author", "cited_by_count")


def lookup_failed() -> ApiError:
    return ApiError(
        status.HTTP_502_BAD_GATEWAY,
        "lookup_failed",
        "OpenAlex or Semantic Scholar didn't answer. Try again in a minute.",
    )


def _from_openalex(work: dict) -> dict:
    authors = papers.author_names(work)
    return {
        "id": work["id"].rsplit("/", 1)[-1],
        "doi": papers.bare_doi(work.get("doi")),
        "title": work.get("title") or work.get("display_name") or "Untitled",
        "year": work.get("publication_year"),
        "first_author": authors[0] if authors else None,
        "cited_by_count": work.get("cited_by_count"),
    }


def _from_semantic_scholar(paper: dict) -> dict:
    authors = paper.get("authors") or []
    return {
        "id": "s2:" + paper["paperId"],
        "doi": (paper.get("externalIds") or {}).get("DOI"),
        "title": paper.get("title") or "Untitled",
        "year": paper.get("year"),
        "first_author": authors[0].get("name") if authors else None,
        "cited_by_count": paper.get("citationCount"),
    }


def fetch_openalex(meta: PaperMeta) -> tuple[dict, list[dict], list[dict]] | None:
    settings = get_settings()
    params = {"mailto": settings.openalex_mailto} if settings.openalex_mailto else {}
    if meta.openalex_id:
        key = meta.openalex_id
    elif meta.doi or meta.arxiv_id:
        key = "doi:" + (meta.doi or f"10.48550/arXiv.{meta.arxiv_id}")
    else:
        return None
    with papers.http_client() as http:
        work = papers.get_json(
            http,
            f"{papers.OPENALEX}/works/{key}",
            params={**params, "select": OPENALEX_FIELDS + ",referenced_works"},
        )
        if not work:
            return None
        center = _from_openalex(work)
        ids = [ref.rsplit("/", 1)[-1] for ref in work.get("referenced_works") or []]
        references: list[dict] = []
        for start in range(0, min(len(ids), MAX_REFERENCES), 50):
            page = papers.get_json(
                http,
                f"{papers.OPENALEX}/works",
                params={
                    **params,
                    "filter": "openalex:" + "|".join(ids[start : start + 50]),
                    "per-page": 50,
                    "select": OPENALEX_FIELDS,
                },
            )
            if page is None:
                raise lookup_failed()
            references += [_from_openalex(w) for w in page.get("results") or []]
        citing = papers.get_json(
            http,
            f"{papers.OPENALEX}/works",
            params={
                **params,
                "filter": f"cites:{center['id']}",
                "per-page": MAX_CITERS,
                "sort": "cited_by_count:desc",
                "select": OPENALEX_FIELDS,
            },
        )
        if citing is None:
            raise lookup_failed()
        cited_by = [_from_openalex(w) for w in citing.get("results") or []]
    return center, references, cited_by


def fetch_semantic_scholar(meta: PaperMeta) -> tuple[dict, list[dict], list[dict]] | None:
    if not (meta.doi or meta.arxiv_id):
        return None
    key = f"DOI:{meta.doi}" if meta.doi else f"arXiv:{meta.arxiv_id}"
    api_key = get_settings().semantic_scholar_api_key
    headers = {"x-api-key": api_key} if api_key else {}
    base = papers.SEMANTIC_SCHOLAR
    with papers.http_client() as http:
        paper = papers.get_json(
            http, f"{base}/paper/{key}", params={"fields": S2_FIELDS}, headers=headers
        )
        if not paper or not paper.get("paperId"):
            return None
        links = {}
        for kind, limit in (("references", MAX_REFERENCES), ("citations", MAX_CITERS)):
            found = papers.get_json(
                http,
                f"{base}/paper/{paper['paperId']}/{kind}",
                params={"fields": S2_FIELDS, "limit": limit},
                headers=headers,
            )
            if found is None:
                raise lookup_failed()
            side = "citedPaper" if kind == "references" else "citingPaper"
            links[kind] = [
                _from_semantic_scholar(row[side])
                for row in found.get("data") or []
                if (row.get(side) or {}).get("paperId")
            ]
    return _from_semantic_scholar(paper), links["references"], links["citations"]


def store(db: Session, center: dict, references: list[dict], cited_by: list[dict]) -> str:
    works = {node["id"]: node for node in (*references, *cited_by, center)}
    upsert = insert(Work).values(list(works.values()))
    db.execute(
        upsert.on_conflict_do_update(
            index_elements=[Work.id], set_={f: upsert.excluded[f] for f in WORK_FIELDS}
        )
    )
    db.execute(delete(WorkRef).where(WorkRef.citing_id == center["id"]))
    edges = {(center["id"], ref["id"]) for ref in references}
    edges |= {(citer["id"], center["id"]) for citer in cited_by}
    edges = {(a, b) for a, b in edges if a != b}
    if edges:
        db.execute(
            insert(WorkRef)
            .values([{"citing_id": a, "cited_id": b} for a, b in edges])
            .on_conflict_do_nothing()
        )
    db.execute(update(Work).where(Work.id == center["id"]).values(links_fetched_at=utcnow()))
    db.commit()
    return center["id"]


class GroupIndex:
    """Which works a group has, by OpenAlex id and by DOI."""

    def __init__(self, db: Session, group_id: int) -> None:
        rows = db.execute(
            select(PaperMeta.group_file_id, PaperMeta.openalex_id, PaperMeta.doi)
            .join(GroupFile, GroupFile.id == PaperMeta.group_file_id)
            .where(GroupFile.group_id == group_id)
        ).all()
        self.by_id = {oa: fid for fid, oa, _ in rows if oa}
        self.by_doi = {doi.lower(): fid for fid, _, doi in rows if doi}

    def file_for(self, work: Work) -> int | None:
        found = self.by_id.get(work.id)
        if found is None and work.doi:
            found = self.by_doi.get(work.doi.lower())
        return found

    def node(self, work: Work) -> GraphNode:
        return GraphNode(
            id=work.id,
            doi=work.doi,
            title=work.title,
            year=work.year,
            first_author=work.first_author,
            cited_by_count=work.cited_by_count,
            file_id=self.file_for(work),
        )


def _by_citations(works) -> list[Work]:
    return sorted(works, key=lambda w: (-(w.cited_by_count or 0), w.title))


def cached_center(db: Session, meta: PaperMeta) -> Work | None:
    work = db.get(Work, meta.openalex_id) if meta.openalex_id else None
    if (work is None or work.links_fetched_at is None) and meta.doi:
        work = db.scalars(
            select(Work).where(
                func.lower(Work.doi) == meta.doi.lower(), Work.links_fetched_at.is_not(None)
            )
        ).first()
    if work is None or work.links_fetched_at is None:
        return None
    return work if work.links_fetched_at > utcnow() - FRESH_FOR else None


@router.get("/groups/{group_id}/files/{file_id}/graph", response_model=GraphOut)
def get_graph(group_id: int, file_id: int, db: DbSession, user: CurrentUser) -> GraphOut:
    group_or_404(db, group_id, user)
    _, link = group_file_or_404(db, group_id, file_id)
    meta = db.get(PaperMeta, link.id)
    if meta is None or not (meta.openalex_id or meta.doi or meta.arxiv_id):
        raise ApiError(
            status.HTTP_404_NOT_FOUND,
            "paper_unknown",
            "The graph needs this paper's DOI or arXiv id. Look it up in the Paper tab first.",
        )

    center = cached_center(db, meta)
    if center is not None:
        center_id = center.id
    else:
        found = fetch_openalex(meta) or fetch_semantic_scholar(meta)
        if not found:
            raise ApiError(
                status.HTTP_404_NOT_FOUND,
                "paper_not_found",
                "Neither OpenAlex nor Semantic Scholar has citations for this paper.",
            )
        center_id = store(db, *found)
        if center_id.startswith("W") and not meta.openalex_id:
            meta.openalex_id = center_id
            db.commit()

    index = GroupIndex(db, group_id)
    references = db.scalars(
        select(Work).join(WorkRef, WorkRef.cited_id == Work.id).where(WorkRef.citing_id == center_id)
    ).all()
    cited_by = db.scalars(
        select(Work).join(WorkRef, WorkRef.citing_id == Work.id).where(WorkRef.cited_id == center_id)
    ).all()
    paper = index.node(db.get(Work, center_id))
    paper.file_id = link.id
    return GraphOut(
        paper=paper,
        references=[index.node(w) for w in _by_citations(references)],
        cited_by=[index.node(w) for w in _by_citations(cited_by)],
    )


@router.get("/groups/{group_id}/missing", response_model=MissingOut)
def missing_papers(
    group_id: int,
    db: DbSession,
    user: CurrentUser,
    limit: int = Query(20, ge=1, le=100),
) -> MissingOut:
    """Works the group's papers cite at least twice that the group doesn't have.

    Only papers whose graph was opened at least once count; the response says
    how many that is.
    """
    group_or_404(db, group_id, user)
    total = db.scalar(select(func.count()).where(GroupFile.group_id == group_id)) or 0
    index = GroupIndex(db, group_id)
    centers = db.scalars(
        select(Work.id).where(
            Work.links_fetched_at.is_not(None),
            or_(Work.id.in_(list(index.by_id)), func.lower(Work.doi).in_(list(index.by_doi))),
        )
    ).all()
    if not centers:
        return MissingOut(papers=[], papers_considered=0, papers_total=total)

    cited = func.count(WorkRef.citing_id)
    rows = db.execute(
        select(Work, cited)
        .join(WorkRef, WorkRef.cited_id == Work.id)
        .where(WorkRef.citing_id.in_(centers))
        .group_by(Work.id)
        .having(cited >= 2)
        .order_by(cited.desc(), Work.cited_by_count.desc().nulls_last())
    ).all()
    missing = []
    for work, count in rows:
        if index.file_for(work) is not None:
            continue
        missing.append(MissingNode(**index.node(work).model_dump(), cited_by_group=count))
        if len(missing) == limit:
            break
    return MissingOut(papers=missing, papers_considered=len(centers), papers_total=total)
