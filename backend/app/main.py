"""FastAPI application entry point."""

from __future__ import annotations

import asyncio
import logging
from contextlib import asynccontextmanager

from fastapi import FastAPI, HTTPException
from fastapi.exceptions import RequestValidationError
from fastapi.middleware.cors import CORSMiddleware
from sqlalchemy import select

from . import __version__
from .config import Settings, get_settings
from .db import SessionLocal, get_db
from .errors import (
    ApiError,
    api_error_handler,
    http_exception_handler,
    unhandled_exception_handler,
    validation_exception_handler,
)
from .routers import ai, auth, files, graph, groups, images, notes, papers, tags, ws

logging.basicConfig(level=logging.INFO)

settings = get_settings()
log = logging.getLogger(__name__)

PURGE_INTERVAL_SECONDS = 3600


def _purge_once() -> None:
    db = SessionLocal()
    try:
        purged = groups.purge_deleted_groups(db)
        if purged:
            log.info("Purged %d group(s) past their restore window.", purged)
    finally:
        db.close()


async def _purge_loop() -> None:
    # Every worker runs this; the DELETE is idempotent, so overlap is harmless.
    while True:
        try:
            await asyncio.to_thread(_purge_once)
        except Exception:  # noqa: BLE001 - a failed sweep retries next hour
            log.exception("Purging deleted groups failed")
        await asyncio.sleep(PURGE_INTERVAL_SECONDS)


@asynccontextmanager
async def lifespan(_: FastAPI):
    task = asyncio.create_task(_purge_loop())
    yield
    task.cancel()


app = FastAPI(
    lifespan=lifespan,
    title="PDF Organizer API",
    version=__version__,
    description=(
        "Backend for the PDF Organizer desktop client. Owns Postgres and "
        "Backblaze B2; the client never talks to either directly."
    ),
)

if settings.cors_origins:
    app.add_middleware(
        CORSMiddleware,
        allow_origins=settings.cors_origins,
        allow_credentials=True,
        allow_methods=["*"],
        allow_headers=["*"],
    )

app.add_exception_handler(ApiError, api_error_handler)
app.add_exception_handler(HTTPException, http_exception_handler)
app.add_exception_handler(RequestValidationError, validation_exception_handler)
app.add_exception_handler(Exception, unhandled_exception_handler)

if settings.jwt_secret == Settings.model_fields["jwt_secret"].default:
    log.warning(
        "PDFORG_JWT_SECRET is still the default value. Every token this server "
        "issues can be forged. Set it before exposing this to anyone."
    )
elif len(settings.jwt_secret) < 32:
    log.warning(
        "PDFORG_JWT_SECRET is only %d characters. Use at least 32.",
        len(settings.jwt_secret),
    )

if not settings.b2_configured:
    log.warning(
        "Backblaze B2 is not configured; file uploads will be refused with a "
        "clear error. Set the PDFORG_B2_* variables to enable them."
    )

if not settings.gemini_api_key:
    log.info("PDFORG_GEMINI_API_KEY is not set; AI help is off.")

app.include_router(auth.router)
app.include_router(groups.router)
app.include_router(files.router)
app.include_router(files.sync_router)
app.include_router(tags.router)
app.include_router(notes.router)
app.include_router(ws.router)
app.include_router(ai.router)
app.include_router(papers.router)
app.include_router(graph.router)
app.include_router(images.router)


@app.get("/health", tags=["meta"])
def health() -> dict[str, object]:
    """Cheap probe the Qt client calls before showing the login dialog."""
    db_ok = True
    db = next(get_db())
    try:
        db.execute(select(1))
    except Exception:  # noqa: BLE001 - a probe must never raise
        db_ok = False
    finally:
        db.close()

    return {
        "status": "ok" if db_ok else "degraded",
        "version": __version__,
        "database": db_ok,
        "storage_configured": settings.b2_configured,
        "registration_open": settings.allow_registration,
    }
