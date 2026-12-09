# Building Scholia and running its server

## Building from source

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

## Backend

Sharing goes through a FastAPI service. See [`backend/README.md`](../backend/README.md)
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

To run the server on a VPS with automatic deploys, see [`deploy/README.md`](../deploy/README.md).
