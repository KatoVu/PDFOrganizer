<div align="center">

<img src="assets/icon.png" alt="Scholia" width="128" />

# Scholia

### Read papers together: shared comments in the margins, AI help, references, always in sync.

*Formerly PDF Organizer. Your library, settings and sign-ins move over on first launch.*

[![Qt 6](https://img.shields.io/badge/Qt-6.8%2B-41CD52?style=for-the-badge&logo=qt&logoColor=white)](https://www.qt.io/)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![FastAPI](https://img.shields.io/badge/FastAPI-backend-009688?style=for-the-badge&logo=fastapi&logoColor=white)](https://fastapi.tiangolo.com/)
[![PostgreSQL](https://img.shields.io/badge/PostgreSQL-14%2B-4169E1?style=for-the-badge&logo=postgresql&logoColor=white)](https://www.postgresql.org/)

[![Release](https://img.shields.io/github/v/release/DragMaid/PDFOrganizer?style=flat-square&color=blue&include_prereleases&sort=semver)](https://github.com/DragMaid/PDFOrganizer/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/DragMaid/PDFOrganizer/release.yml?style=flat-square&label=build)](https://github.com/DragMaid/PDFOrganizer/actions)
[![Platforms](https://img.shields.io/badge/platform-Linux%20%7C%20macOS%20%7C%20Windows-lightgrey?style=flat-square)](#get-it-running)
![License: MIT](https://img.shields.io/badge/license-MIT-green?style=flat-square)
[![Stars](https://img.shields.io/github/stars/DragMaid/PDFOrganizer?style=flat-square&color=yellow)](https://github.com/DragMaid/PDFOrganizer/stargazers)

</div>

<div align="center">
  <img src="assets/screenshot.png" alt="Scholia — grid view with tags, group members and notes" width="100%" />
</div>

---

## Features

- Each directory containing PDFs becomes a group. Invite people with a join code
  such as `PDFORG-S5G2-QFR2-45PR`.
- Tags are shared with the group and show up as filter chips in the sidebar.
  If two people add or remove the same tag at once, nothing conflicts.
- PDFs open in the app's own reader: tabs per paper, outline and page
  thumbnails, search, smooth zoom that renders only the visible tiles, focus
  mode and full screen. The page and zoom you were at are saved as you read.
- It also works as a plain PDF reader. Run `Scholia paper.pdf`, drop a PDF
  on the window, use Ctrl+O, or choose Scholia as your PDF viewer (the
  Linux desktop entry and the macOS app declare PDF). With nothing open it
  shows a start page with your recent papers. A second launch hands its files
  to the window that is already open.
- Highlight, underline, draw, or pin a note anywhere on a page, in one of five
  colors (pick from the selection, the tool bar, or keys 1 to 5). Erase marks
  with E or Delete, undo and redo with Ctrl+Z and Ctrl+Shift+Z, and right-click
  any mark for its menu. Your own marks are filled; other people's stay as thin
  underlines until you open them.
- Comment on a selection (`C`) and the thread opens in a card beside the
  passage; a speech bubble in the margin shows how many messages it has. The
  Comments sidebar (`]`) lists every thread by page, with search, filters by
  person, and resolve and reopen. The group sees them, and only the author can
  edit or delete one. Type `@` in a comment to name another paper in the group;
  the mention becomes a link that opens it. Comments, notes and AI answers are
  Markdown, with LaTeX math between `$…$` or `$$…$$` drawn by MicroTeX.
  Attach pictures (PNG, JPEG or GIF, up to 10 MB) to a comment with Picture…;
  they are stored on the server for the group.
- The area tool (`R`) boxes part of a page, such as a figure, table or
  equation. Comment on it, highlight it, copy it as a picture, or ask AI about
  it: the thread shows a screenshot of the box, drawn from the PDF on each
  computer, with the text inside it for search.
- Bookmark pages with Ctrl+B. The left drawer has the contents, page
  thumbnails and your bookmarks.
- The reader shows who else in the group has the same paper open.
- Each tool has its own place and key: Comments (`]`) and Ask AI (`A`) open
  as side panels, Paper details (`I`) as a card, and Citations (`G`) as a tab.
  Press `?` for every shortcut; every one can be changed in Settings >
  Shortcuts, and tooltips show the current key.
- Ask AI uses Gemini's website (gemini.google.com) in a browser on your own
  computer: no API key, and the Scholia server is not involved. One
  hidden Chromium, Chrome or Edge (or Camoufox), driven by a small Python helper
  with Playwright, gives each conversation a tab of its own and closes once the
  last one is gone. Gemini answers signed out, but then it will not look at
  pictures, so asking about a boxed area sends only its text; sign in to Google
  from the Ask panel or Settings > AI to use your own account's limits and send
  pictures.
- Or have Ask AI answered through an API with your own key: Gemini, ChatGPT
  (OpenAI) or Claude (Anthropic), chosen with its key and model in Settings >
  AI. Requests go from your computer straight to that provider.
- Select a passage and choose Ask AI or Explain: the passage gets a
  conversation of its own, marked by a sparkle beside it that spins while
  Gemini answers, and only it and its page are sent. Gemini answers up to three
  at once while you keep reading; more wait their turn. The Ask panel lists
  every conversation about the paper. They last while the paper is open:
  closing it asks first, then removes them. Leave an answer, or a summary
  Gemini drafts and you edit, as a comment on the passage, or add it to the
  paper's summary. Either is marked as written by AI. Asking about a boxed
  area sends Gemini its screenshot; signed out, Gemini will not take pictures,
  so it gets the text inside the box and the conversation says so.
- Paper details looks the paper up on OpenAlex (Semantic Scholar as fallback)
  by the DOI or arXiv id it prints. Cite copies a passage with an author-year
  citation and shows it beside the passage, with the full reference and BibTeX
  a click away. File > Export References saves a group's papers as BibTeX or
  RIS.
- Citations plots what a paper cites and what cites it, marks the papers your
  group already has, and lists the works your group keeps citing but hasn't
  added.
- The library has three panes, like a reference manager. The sidebar holds All
  papers, Recently opened and Unread, your folders and your tags. The list sorts
  by any column and lets you pick its columns, and there is a grid of page
  covers. The details pane shows the selected paper: its tags, a Sync card,
  Info, the group and its members, and the paper's summary. The summary is for
  people who have not read the paper (what it found, its caveats, how it differs
  from papers like it) and also shows under Paper details in the reader;
  comments on passages stay in the reader.
- Live search across file names, tags and the text of every paper.
- Uploads run in the background with a progress bar. Tags and notes written
  while offline are queued and sent with the next sync.
- Each file has a status dot: green if the group has it, amber if it only
  exists locally, blue while it is uploading.
- Changes from other members arrive over a websocket, so tag and note updates
  show up without a refresh.
- Dark theme and a saved window layout.

All local features (folders, tags, reading, marks, thumbnails, search) work
without an account. You only need to sign in to share; marks made while signed
out are shared when their folder joins a group. AI help needs no Scholia
account, only [uv](https://docs.astral.sh/uv/) (or Python 3.12 with
`playwright`) to run the browser helper; paper details and citations need a group, because they go
through the server.

## Installation

Prebuilt binaries for Linux, macOS and Windows are on the
[releases page](https://github.com/DragMaid/PDFOrganizer/releases).

### Building from source

```bash
git clone https://github.com/DragMaid/PDFOrganizer.git
cd PDFOrganizer
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/Scholia
```

Requirements:

| Dependency | Minimum | Notes |
|---|---|---|
| CMake | 3.21 | |
| C++ compiler | GCC 10 / Clang 12 / MSVC 2019 | C++17 |
| Qt | 6.8 | Core, Widgets, Sql, Concurrent, Network, WebSockets, Pdf |
| Python | 3.11 | Backend only |
| PostgreSQL | 14 | Backend only |

Ubuntu / Debian:

```bash
sudo apt install cmake ninja-build qt6-base-dev qt6-base-dev-tools \
                 libqt6sql6-sqlite qt6-websockets-dev qt6-pdf-dev
```

macOS (Homebrew):

```bash
brew install cmake ninja qt@6
export PATH="$(brew --prefix qt@6)/bin:$PATH"
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)"
cmake --build build -j$(sysctl -n hw.logicalcpu)
```

Windows (MSVC + Qt installer):

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 `
      -DCMAKE_PREFIX_PATH="C:\Qt\6.x.x\msvc2022_64"
cmake --build build --config Release
```

### Backend

Sharing goes through a FastAPI service. See [`backend/README.md`](backend/README.md)
for the full setup. In short:

```bash
cd backend
python -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt
cp .env.example .env          # set PDFORG_JWT_SECRET and the PDFORG_B2_* keys
python init_db.py
uvicorn app.main:app --port 8000
```

Then start the client, sign in, and enter the server address in the sign-in
dialog. It can be changed later under Settings > Account.

Optional settings in `.env`:

| Variable | What it turns on |
|---|---|
| `PDFORG_OPENALEX_MAILTO` | A contact address sent to OpenAlex, which gets faster, more reliable answers. |
| `PDFORG_SEMANTIC_SCHOLAR_API_KEY` | A higher rate limit for the Semantic Scholar fallback. |

AI help is set up in each client, not on the server: the reader's questions
and the parts of the paper they need go from their computer to Gemini's
website, under their own Google account if they signed in. The browser
profile is kept in the app's data folder. Lookups send only DOIs, arXiv ids and titles
to OpenAlex and Semantic Scholar.

## Keyboard shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+O` | Add folder |
| `Ctrl+Shift+O` | Join a shared folder with a code |
| `Ctrl+Shift+P` | Open any PDF in the reader |
| `Ctrl+F` | Search the library |
| `Ctrl+1` / `Ctrl+2` | List view / grid view |
| `F9` / `Ctrl+I` | Show or hide the sidebar / details |
| `Enter` or double-click | Open the selected PDF |
| `Ctrl+Q` | Quit |

In the reader (`?` or `F1` shows them all; Settings > Shortcuts changes any of them):

| Shortcut | Action |
|---|---|
| `V` `H` `U` `N` `R` `P` `E` | Select, highlight, underline, note, area, pen, eraser |
| `1` – `5` | Mark in yellow, red, green, blue or purple |
| `C` | Comment on the selected text or mark |
| `Ctrl+B` | Bookmark this page |
| `J` / `K` | Next / previous comment |
| `Delete` | Delete the selected mark |
| `Ctrl+Z` / `Ctrl+Shift+Z` | Undo / redo |
| `/` or `Ctrl+F` | Search the paper |
| `[` | Contents and pages |
| `]` `A` `I` `G` | Comments, Ask AI, Paper details, Citations |
| `F` / `F11` | Focus mode / full screen |
| `Ctrl+=` / `Ctrl+-` / `Ctrl+0` | Zoom in / out / fit width |
| `Ctrl+O` | Open another PDF |

## Architecture

```
Qt desktop client                     FastAPI backend
- scans local folders    HTTPS/JWT    - Postgres (files, tags, notes,
- renders thumbnails     -------->      marks, groups, members)
- PDF reader             websocket    - Backblaze B2 uploads
- local SQLite cache,                 - permission checks
  full-text index,                    - OpenAlex, Semantic Scholar
- Gemini's website through           calls
  Playwright (webchat/)
```

The client doesn't hold any shared credentials. It only knows the server
address and a refresh token; the Postgres and Backblaze keys stay in the
backend's environment. All network access in the client goes through
`src/api/ApiClient`.

Files are identified by the SHA-256 of their contents rather than their path.
Two people with the same paper in different folders share its tags and notes,
and each PDF is only uploaded once.

### Groups

Every directory that directly contains a PDF is its own group, named after its
path below the watched root. A file's group is determined by which directory it
is in.

```
Add /home/me/Papers
├── thesis.pdf             ->  group "Papers"
├── 2023/tax.pdf           ->  group "Papers/2023"
├── 2023/vat.pdf           ->  group "Papers/2023"
└── 2023/receipts/a.pdf    ->  group "Papers/2023/receipts"
```

Directories that only contain subdirectories don't get a group. Scanning is
recursive, so subfolders are picked up automatically.

The active group in the toolbar is the group of the currently selected file.
With no file selected, the shared controls are disabled.

| Action | Allowed for |
|---|---|
| Read files, tags and notes | Any member |
| Add files, add/remove tags, write notes | Any member |
| Edit or delete a note | Only the note's author. The group creator can't edit other people's notes |
| Rename the group, invite/remove members, make someone else owner | Only the group owner |
| Delete the group for everyone (restorable for 7 days) | Only the group owner |
| Leave the group | Any member. An owner who leaves hands the group to the longest-standing member |

Some details:

- Duplicate names are disambiguated. `2023` under two roots shows as
  `Papers/2023` and `Invoices/2023`; two roots with the same basename become
  `Papers (Work)` and `Papers (Home)`.
- Removing a watched folder never touches the files on disk, and it can be
  undone. The app keeps the folder's tags and group links, so the status bar's
  Undo button, or adding the folder again later, restores it as it was. The
  confirmation dialog offers to also leave the folder's groups (off by
  default). Leaving never takes a group away from the other members.
- A deleted group is hidden from everyone for 7 days and can be restored by
  its owner from File ▸ Deleted Groups. After that it is purged. Meanwhile,
  each member's folder shows ⏸ and waits, so a restore reconnects it. A member
  who doesn't want to wait can pick New Group from Folder there. That shares
  their files and local tags as a new group they own; the deleted group's
  notes stay behind.
- Signing out clears the local id caches. On the next sign-in each directory is
  matched back to the group of the same name you already own, so nothing gets
  duplicated.

### Conflict handling

Tags and notes are handled differently.

Tag operations are idempotent. Adding a tag that someone else just added
succeeds and does nothing, and the same goes for removing one that's already
gone. Tag names are unique case-insensitively in the database, so this is atomic
rather than a read-then-write. The exception is renaming a tag to a name that
already exists, which returns a conflict since merging would lose assignments.

Note edits include the version the UI was showing. If the note changed in the
meantime, the write is rejected and the dialog shows the text you were about to
overwrite.

Backend errors include a `message` field that the client displays as-is.

### Code layout

The client follows MVC with separate controllers:

```
MainWindow          assembles everything; wires signals & slots
   │
   ├── views/       FolderPanel · ListView · GridView · dialogs
   │                  ReaderWindow · ReaderPane · PageView, and the drawers:
   │                  ThreadPanel · AskPanel · PaperPanel · GraphPanel
   │                  emit signals upward, never touch the database
   ├── controllers/ PdfController · TagController · FolderWatcher
   │                  AnnotationStore (marks and threads, local first)
   │                  TextIndexer (full-text search index)
   │                  coordinate models, database and services
   ├── models/      PdfModel · TagModel · FolderModel · SearchFilterProxy
   │                  own in-memory data, view-agnostic
   ├── delegates/   ListDelegate · GridDelegate · SyncBadge
   ├── api/         ApiClient (REST + websocket) · ApiTypes
   ├── database/    DatabaseManager (SQLite)
   └── utils/       PdfOpener · ThumbnailGenerator · SearchFilterProxy
```

The UI uses Qt Widgets rather than QML, mainly for native dialogs and context
menus, simpler deployment, and because it suits a list/grid-heavy interface.

Folder scanning and thumbnail rendering run through `QtConcurrent::run` and
return results on the main thread. Backend calls are all asynchronous.

The local SQLite database stores per-machine data (watched folders, scan
results, thumbnails, preferences, reading positions) along with caches for file
hashes, the backend ids they map to, and each directory's group. It also holds
marks and threads until the server has them, an FTS5 index of every paper's
text, the last paper details fetched, and your private AI conversations.

Marks sync local-first: each carries a client id so a retried upload never
duplicates, and the client asks only for what changed since the last revision
it saw, including deletions.

### API smoke test

To check that the client and backend agree:

```bash
cmake -S . -B build -DBUILD_API_SMOKETEST=ON
cmake --build build --target apiclient_smoketest
./build/apiclient_smoketest http://localhost:8000
```

## License

MIT. The math renderer bundles [MicroTeX](https://github.com/NanoMichael/MicroTeX)
(MIT) with its fonts, and [TinyXML-2](https://github.com/leethomason/tinyxml2)
(zlib); see `third_party/README.md`.
