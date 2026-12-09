# How Scholia works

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

## Groups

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

## Conflict handling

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

## Code layout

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

## API smoke test

To check that the client and backend agree:

```bash
cmake -S . -B build -DBUILD_API_SMOKETEST=ON
cmake --build build --target apiclient_smoketest
./build/apiclient_smoketest http://localhost:8000
```
