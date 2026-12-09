<div align="center">

<img src="assets/icon.png" alt="Scholia" width="112" />

# Scholia

**Read papers together.** Comment in the margins, ask AI about any passage, and keep your group's library in sync.

[![Release](https://img.shields.io/github/v/release/DragMaid/PDFOrganizer?style=flat-square&color=2f6fed&include_prereleases&sort=semver&label=release)](https://github.com/DragMaid/PDFOrganizer/releases/latest)
![Platforms](https://img.shields.io/badge/Linux%20%7C%20macOS%20%7C%20Windows-lightgrey?style=flat-square)
![License: MIT](https://img.shields.io/badge/license-MIT-green?style=flat-square)

[**Download**](https://github.com/DragMaid/PDFOrganizer/releases/latest) · [Website](https://pdforganizer.pbh-dev.tech) · [Features](docs/features.md)

<br />

<img src="assets/reader.png" alt="The Scholia reader with an AI answer and a comment beside a passage" width="100%" />
<img src="assets/screenshot.png" alt="The Scholia library with folders, tags and a shared group" width="100%" />

</div>

## Why Scholia

- **A fast PDF reader.** Tabs, outline, search, highlights, notes and drawings, all from the keyboard.
- **Comments your group sees.** Select a passage, press `C`, and talk about it right beside the text. Math and pictures work.
- **Ask AI about a passage.** Explain an equation or a figure without leaving the page, then keep the answer as a comment.
- **A shared library.** Each folder can become a group. Invite people with a code, and tags, notes and files stay in sync.
- **Works offline.** Everything is saved on your computer first and synced when you are back online.

## Download

| Platform | File |
|---|---|
| Linux | `Scholia-…-linux-x86_64.AppImage` |
| macOS | `Scholia-…-macos-universal.dmg` |
| Windows | `Scholia-…-windows-x64.zip` |

Get them from the [latest release](https://github.com/DragMaid/PDFOrganizer/releases/latest). Scholia tells you when a new version is out.

The macOS build isn't notarized yet: the first time, allow it under **System Settings › Privacy & Security**.

## Get started

1. Open Scholia and add a folder of PDFs (`Ctrl+O`), or open a single PDF.
2. Read. Press `?` in the reader to see every shortcut.
3. To read with others, sign in, then share a folder or join one with its code (`Ctrl+Shift+O`).
4. To ask AI, select a passage and choose **Ask AI**. It uses Gemini's website on your computer by default (needs [uv](https://docs.astral.sh/uv/)), or your own Gemini, OpenAI or Anthropic key under **Settings › AI**.

Everything except sharing works without an account.

## Documentation

- [Features and shortcuts](docs/features.md)
- [Build from source and run your own server](docs/building.md)
- [How it works](docs/architecture.md)

## License

MIT. The math renderer bundles [MicroTeX](https://github.com/NanoMichael/MicroTeX) (MIT) and [TinyXML-2](https://github.com/leethomason/tinyxml2) (zlib); see `third_party/README.md`.
