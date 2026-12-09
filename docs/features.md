# Scholia features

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
