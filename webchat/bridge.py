"""``python -m webchat.bridge``: how the PDF Organizer reader asks a chat site.

The reader starts this once and keeps it running. It reads one JSON request per line on stdin
and writes one JSON answer per line on stdout, matched by ``id``:

  {"id": 1, "op": "ask", "chat": "<key>", "opening": "...", "followup": "...", "files": ["<path>"]}
        -> {"id": 1, "text": "<the reply, as Markdown>", "opened": true, "files_blocked": false}
  {"id": 2, "op": "forget", "chat": "<key>"}  -> {"id": 2}
  {"id": 3, "op": "login"}                     -> {"id": 3}
  any failure                                  -> {"id": n, "error": "<message>", "kind": "<error class>"}

Each chat key gets a tab of its own. A key without a live tab starts a new conversation there
with ``opening``, which carries the instructions and the context; a key whose tab is still open
is sent ``followup``. ``opened`` says which of the two went. Several chats are answered at once,
one thread taking turns between their tabs of one browser. ``files`` (images) are attached
when the site takes them; when it will not, as Gemini signed out, the question goes without
them and ``files_blocked`` says so. The browser closes once the last chat
is forgotten, when stdin closes, or after ten idle minutes.
"""

from __future__ import annotations

import argparse
import contextlib
import json
import queue
import sys
import threading
import traceback
from collections.abc import Callable
from pathlib import Path
from typing import Any

from playwright.sync_api import Error as PlaywrightError

from .errors import BrowserLaunchError, WebChatError
from .session import BROWSERS, WebChatSession
from .sites import get_site

IDLE_SECONDS = 600

# A reply's rendered HTML back to the Markdown it was written in; inner_text loses list markers.
TO_MARKDOWN = r"""
(root) => {
  const skip = new Set(['BUTTON', 'MAT-ICON', 'SCRIPT', 'STYLE', 'SVG', 'NOSCRIPT']);
  const block = (text) => `\n\n${text.trim()}\n\n`;
  const inline = (node) => Array.from(node.childNodes).map(walk).join('');
  const list = (node, ordered) => {
    let n = 0;
    const items = Array.from(node.children).filter((c) => c.tagName === 'LI').map((li) => {
      const body = inline(li).trim().replace(/\n{2,}/g, '\n').replace(/\n/g, '\n   ');
      return (ordered ? `${++n}. ` : '- ') + body;
    });
    return `\n\n${items.join('\n')}\n\n`;
  };
  const table = (node) => {
    const rows = Array.from(node.rows).map((r) =>
      '| ' + Array.from(r.cells).map((c) => c.innerText.trim().replace(/\|/g, '\\|')).join(' | ') + ' |');
    if (rows.length) rows.splice(1, 0, rows[0].replace(/[^|]+/g, ' --- '));
    return block(rows.join('\n'));
  };
  // Gemini draws math with KaTeX; its TeX source is on data-math or in KaTeX's annotation.
  const tex = (node) => {
    if (node.hasAttribute('data-math')) return node.getAttribute('data-math');
    const note = node.querySelector('annotation[encoding="application/x-tex"]');
    return note ? note.textContent : null;
  };
  function walk(node) {
    if (node.nodeType === Node.TEXT_NODE) return node.textContent;
    if (node.nodeType !== Node.ELEMENT_NODE) return '';
    const tag = node.tagName.toUpperCase();
    if (skip.has(tag)) return '';
    const cls = String(node.getAttribute('class') || '');
    if (node.hasAttribute('data-math') || /(^|\s)(katex|katex-display|math-inline|math-block)(\s|$)/.test(cls) || tag === 'MATH') {
      const source = tex(node);
      if (source !== null && source.trim()) {
        const display = /math-block|katex-display/.test(cls) || node.getAttribute('display') === 'block'
          || !!node.querySelector('.katex-display');
        return display ? `\n\n$$${source.trim()}$$\n\n` : `$${source.trim()}$`;
      }
    }
    if (tag === 'BR') return '\n';
    if (tag === 'STRONG' || tag === 'B') { const t = inline(node); return t.trim() ? `**${t.trim()}**` : t; }
    if (tag === 'EM' || tag === 'I') { const t = inline(node); return t.trim() ? `*${t.trim()}*` : t; }
    if (tag === 'CODE') return node.closest('pre') ? node.textContent : '`' + node.textContent + '`';
    if (tag === 'PRE') return '\n\n```\n' + node.textContent.replace(/\n+$/, '') + '\n```\n\n';
    if (tag === 'UL' || tag === 'OL') return list(node, tag === 'OL');
    if (/^H[1-6]$/.test(tag)) return block('#'.repeat(+tag[1]) + ' ' + inline(node).trim());
    if (tag === 'P') return block(inline(node));
    if (tag === 'BLOCKQUOTE') return block(inline(node).trim().split('\n').map((l) => '> ' + l).join('\n'));
    if (tag === 'HR') return '\n\n---\n\n';
    if (tag === 'TABLE') return table(node);
    return inline(node);
  }
  return walk(root).replace(/[ \t]+\n/g, '\n').replace(/\n{3,}/g, '\n\n').trim();
}
"""


class Bridge:
    def __init__(
        self,
        open_session: Callable[[bool], WebChatSession],
        write: Callable[[dict[str, Any]], None],
    ):
        # open_session(signing_in) returns an opened session; signing in means a visible window.
        self.open_session = open_session
        self.write = write
        self.session: WebChatSession | None = None
        self.tabs: dict[str, Any] = {}
        self.next_tab = 1
        # request id -> (chat, Pending, opened)
        self.pending: dict[Any, tuple[str, Any, bool]] = {}

    def run(self, requests: queue.Queue) -> None:
        try:
            while True:
                try:
                    request = requests.get(timeout=1 if self.pending else IDLE_SECONDS)
                except queue.Empty:
                    if not self.pending:
                        self.reset()
                else:
                    if request is None:
                        return
                    self.handle(request)
                if self.pending:
                    self.poll()
        finally:
            self.reset()

    def handle(self, request: dict[str, Any]) -> None:
        rid = request.get("id")
        try:
            op = request.get("op")
            if op == "ask":
                opening = request["opening"]
                files = [str(f) for f in request.get("files") or []]
                self.ask(rid, request["chat"], opening, request.get("followup") or opening, files)
            elif op == "forget":
                self.forget(request["chat"])
                self.write({"id": rid})
            elif op == "login":
                self.login()
                self.write({"id": rid})
            else:
                self.write({"id": rid, "error": f"Unknown op {op!r}.", "kind": "BridgeError"})
        except WebChatError as error:
            self.failed(rid, error)
        except Exception as error:
            traceback.print_exc(file=sys.stderr)
            self.write({"id": rid, "error": str(error) or type(error).__name__, "kind": "BridgeError"})

    def ask(self, rid: Any, chat: str, opening: str, followup: str, files: list[str] | None = None) -> None:
        if any(waiting == chat for waiting, _, _ in self.pending.values()):
            raise WebChatError("This conversation is still waiting for its last answer.")
        if self.session is None:
            self.session = self.open_session(False)

        tab = self.tabs.get(chat)
        opened = tab is None or tab.is_closed()
        if opened:
            tab = self.session.tab(self.next_tab)
            self.next_tab += 1
            self.tabs[chat] = tab

        try:
            sent = self.session.send(opening if opened else followup, new_chat=opened, page=tab, files=files or None)
        except WebChatError:
            self.drop(chat)
            raise
        self.pending[rid] = (chat, sent, opened)

    def poll(self) -> None:
        for rid, (chat, sent, opened) in list(self.pending.items()):
            if rid not in self.pending or self.session is None:
                continue
            try:
                reply = self.session.check(sent)
            except WebChatError as error:
                del self.pending[rid]
                self.drop(chat)
                self.failed(rid, error)
                continue
            if reply is not None:
                del self.pending[rid]
                answer = {"id": rid, "text": self.markdown(sent.page) or reply.text, "opened": opened}
                if getattr(sent, "files_blocked", False):
                    answer["files_blocked"] = True
                self.write(answer)

    def forget(self, chat: str) -> None:
        for rid, (waiting, _, _) in list(self.pending.items()):
            if waiting == chat:
                del self.pending[rid]
                self.write({"id": rid, "error": "The conversation was closed.", "kind": "Forgotten"})
        self.drop(chat)
        # The browser is the heavy part: it goes as soon as no conversation needs it.
        if not self.tabs and not self.pending:
            self.reset()

    def login(self) -> None:
        if self.pending:
            raise WebChatError("Wait for the answers being written first.")
        self.reset()
        self.open_session(True).close()

    def failed(self, rid: Any, error: WebChatError) -> None:
        self.write({"id": rid, "error": error.message, "kind": type(error).__name__})
        if error.fatal:
            for waiting in list(self.pending):
                self.write({"id": waiting, "error": error.message, "kind": type(error).__name__})
            self.pending.clear()
            self.reset()

    def reset(self) -> None:
        if self.session is not None:
            with contextlib.suppress(Exception):
                self.session.close()
        self.session = None
        self.tabs.clear()
        self.next_tab = 1

    def drop(self, chat: str) -> None:
        tab = self.tabs.pop(chat, None)
        if tab is not None:
            with contextlib.suppress(Exception):
                tab.close()

    def markdown(self, page: Any) -> str:
        if self.session is None:
            return ""
        try:
            for selector in self.session.site.responses:
                found = page.locator(selector)
                if found.count():
                    return found.last.evaluate(TO_MARKDOWN).strip()
        except PlaywrightError:
            pass
        return ""


def well_formed(value: Any) -> Any:
    """``value`` with every half of a broken surrogate pair replaced, so it can be typed and logged.

    Text cut in the middle of a character outside the BMP (math letters such as U+1D446)
    arrives from JSON as a lone surrogate, which UTF-8 cannot encode.
    """
    if isinstance(value, str):
        return value.encode("utf-16", "surrogatepass").decode("utf-16", "replace")
    if isinstance(value, list):
        return [well_formed(item) for item in value]
    if isinstance(value, dict):
        return {key: well_formed(item) for key, item in value.items()}
    return value


def fetch_camoufox(log: Callable[[str], None]) -> None:
    from camoufox.pkgman import CamoufoxNotInstalled, UnsupportedVersion, camoufox_path

    try:
        camoufox_path(download_if_missing=False)
    except (CamoufoxNotInstalled, UnsupportedVersion):
        log("Downloading the Camoufox browser. This happens once.")
        try:
            camoufox_path(download_if_missing=True)
        except Exception as error:
            raise BrowserLaunchError(f"Could not download Camoufox: {error}") from error


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="webchat.bridge", description="Answer the reader's questions from a chat site.")
    parser.add_argument("--site", default="gemini")
    parser.add_argument("--browser", choices=BROWSERS, default="camoufox")
    parser.add_argument("--chrome-path", default="chromium")
    parser.add_argument("--headed", action="store_true", help="Show the browser while it answers.")
    parser.add_argument("--output-dir", type=Path, help="Where conversation logs and error pages go.")
    args = parser.parse_args(argv)

    # stdout carries answers only; anything a library prints goes to stderr with the logs.
    out = sys.stdout
    sys.stdout = sys.stderr

    def write(message: dict[str, Any]) -> None:
        out.write(json.dumps(message, ensure_ascii=False) + "\n")
        out.flush()

    def log(message: str) -> None:
        print(message, file=sys.stderr, flush=True)

    site = get_site(args.site)

    def open_session(signing_in: bool) -> WebChatSession:
        if args.browser == "camoufox":
            fetch_camoufox(log)
        session = WebChatSession(
            site,
            browser=args.browser,
            headless=not (signing_in or args.headed),
            output_dir=args.output_dir,
            chrome_path=args.chrome_path,
            login_timeout=600 if signing_in else 60,
            log=log,
        )
        return session.open()

    requests: queue.Queue = queue.Queue()

    def read() -> None:
        for line in sys.stdin:
            if line.strip():
                try:
                    requests.put(well_formed(json.loads(line)))
                except json.JSONDecodeError:
                    log(f"Ignoring a line that is not JSON: {line[:200]}")
        requests.put(None)

    threading.Thread(target=read, daemon=True).start()
    Bridge(open_session, write).run(requests)
    return 0


if __name__ == "__main__":
    sys.exit(main())
