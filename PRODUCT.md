# Product

<!-- impeccable:product-schema 1 -->

## Platform

desktop (Qt 6 Widgets on Linux, macOS and Windows)

## Users

Small research groups: lab members, thesis cohorts and reading groups. They read the same papers on desktop, often in long, focused sessions, and discuss them asynchronously.

## Product Purpose

One shared library where a group keeps its papers, reads them, marks them up and discusses them together. Success means a group stops passing PDFs and comments around in chat: the paper, everyone's highlights and the discussion live in one place and stay in sync.

## Positioning

A folder on disk becomes a group. The files stay ordinary PDFs on each member's machine, while tags, highlights, comments and paper metadata are shared and synced live. The PDF itself is never rewritten.

## Operating Context

- Members join a group with a share code and sync the folder's PDFs.
- Reading happens in the built-in reader: highlights, margin threads, AI explanations on request, references and the citation graph of the open paper.
- Work done offline or signed out is queued locally and sent with the next sync.

## Capabilities and Constraints

- Tags, notes, highlights and threads are scoped to a group; the same PDF in two groups has two separate discussions.
- Only the author can edit or delete their own note or highlight.
- AI (explain a selection, ask the paper, sum a conversation up as a note) runs from the user's own machine through Gemini's website in a browser signed in to their Google account (Playwright, `webchat/`), only when asked. The server is not in the AI path; chat history stays on the user's machine, and only a note the user chooses to leave reaches the group.
- Paper metadata comes from OpenAlex, falling back to Semantic Scholar. Citations export as BibTeX or RIS. There is no Zotero sync.
- Collaboration is synced, not live: who is viewing a paper is shown, but there are no live cursors.

## Brand Commitments

- Name: PDF Organizer.
- The existing dark theme (`#1e2024` ground, `#27292e` surfaces, `#4d8eff` accent) is the look; new surfaces extend it rather than replace it.

## Product Principles

1. Reading first: the page dominates and the chrome recedes until called for.
2. Others' marks never shout: teammates' highlights and threads stay quiet until you look at them.
3. AI only when asked: no unrequested summaries or AI buttons in the way.
4. Works offline, syncs later: nothing typed is ever lost to a bad connection.
5. One look: every new surface matches the organizer views.
