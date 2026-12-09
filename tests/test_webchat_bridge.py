import queue

import pytest

from webchat.bridge import Bridge
from webchat.errors import LoginRequiredError, SiteError


class Reply:
    def __init__(self, text):
        self.text = text


class Page:
    def __init__(self):
        self.closed = False
        self.sent = []

    def is_closed(self):
        return self.closed

    def close(self):
        self.closed = True

    def locator(self, selector):
        return self

    def count(self):
        return 0


class Sent:
    def __init__(self, page, prompt):
        self.page = page
        self.prompt = prompt


class Session:
    def __init__(self, fail_check=None):
        self.tabs = {}
        self.closed = False
        self.fail_check = fail_check
        self.site = type("Site", (), {"responses": ("x",)})

    def tab(self, index):
        return self.tabs.setdefault(index, Page())

    def send(self, prompt, *, new_chat, page, files=None):
        page.sent.append((prompt, new_chat))
        sent = Sent(page, prompt)
        sent.files = files
        sent.files_blocked = bool(files) and files[0].endswith("blocked.png")
        return sent

    def check(self, sent):
        if self.fail_check:
            raise self.fail_check
        return Reply(f"re: {sent.prompt}")

    def close(self):
        self.closed = True


def run(requests, sessions):
    out = []
    opened = []

    def open_session(signing_in):
        session = sessions.pop(0)
        if isinstance(session, Exception):
            raise session
        opened.append((session, signing_in))
        return session

    q = queue.Queue()
    for request in requests:
        q.put(request)
    q.put(None)
    Bridge(open_session, out.append).run(q)
    return out, opened


def ask(rid, chat):
    return {"id": rid, "op": "ask", "chat": chat, "opening": f"open {rid}", "followup": f"follow {rid}"}


def test_a_chat_opens_once_then_follows_up_in_its_own_tab():
    session = Session()
    out, opened = run([ask(1, "a"), ask(2, "b")], [session])
    assert {m["id"]: m for m in out} == {
        1: {"id": 1, "text": "re: open 1", "opened": True},
        2: {"id": 2, "text": "re: open 2", "opened": True},
    }
    assert session.tabs[1].sent == [("open 1", True)] and session.tabs[2].sent == [("open 2", True)]
    assert len(opened) == 1 and opened[0][1] is False
    assert session.closed


def test_follow_up_and_forget():
    session = Session()
    out = []
    bridge = Bridge(lambda signing_in: session, out.append)
    bridge.handle(ask(1, "a"))
    bridge.poll()
    bridge.handle(ask(2, "a"))
    bridge.poll()
    assert out[-1] == {"id": 2, "text": "re: follow 2", "opened": False}
    assert session.tabs[1].sent == [("open 1", True), ("follow 2", False)]

    bridge.handle(ask(3, "b"))
    bridge.poll()
    bridge.handle({"id": 4, "op": "forget", "chat": "a"})
    assert out[-1] == {"id": 4} and session.tabs[1].closed and bridge.session is session
    bridge.handle(ask(5, "a"))
    bridge.poll()
    assert out[-1] == {"id": 5, "text": "re: open 5", "opened": True}
    assert session.tabs[3].sent == [("open 5", True)]


def test_the_browser_closes_with_the_last_chat():
    first, second = Session(), Session()
    sessions = [first, second]
    out = []
    bridge = Bridge(lambda signing_in: sessions.pop(0), out.append)
    bridge.handle(ask(1, "a"))
    bridge.poll()
    bridge.handle({"id": 2, "op": "forget", "chat": "a"})
    assert first.closed and bridge.session is None
    bridge.handle(ask(3, "a"))
    bridge.poll()
    assert out[-1]["text"] == "re: open 3" and bridge.session is second


def test_a_signed_out_browser_fails_the_request_and_tries_again_next_time():
    out, opened = run([ask(1, "a"), ask(2, "a")], [LoginRequiredError("Gemini is not signed in."), Session()])
    assert out[0] == {"id": 1, "error": "Gemini is not signed in.", "kind": "LoginRequiredError"}
    assert out[1]["text"] == "re: open 2" and out[1]["opened"] is True
    assert len(opened) == 1


def test_a_failed_reply_drops_the_tab_so_the_next_question_starts_over():
    session = Session(fail_check=SiteError("Gemini showed an error: oops"))
    out = []
    bridge = Bridge(lambda signing_in: session, out.append)
    bridge.handle(ask(1, "a"))
    bridge.poll()
    assert out == [{"id": 1, "error": "Gemini showed an error: oops", "kind": "SiteError"}]
    assert session.tabs[1].closed and "a" not in bridge.tabs and bridge.session is session

    session.fail_check = None
    bridge.handle(ask(2, "a"))
    bridge.poll()
    assert out[-1]["opened"] is True and session.tabs[2].sent == [("open 2", True)]


def test_login_opens_a_visible_session_and_closes_it():
    first, visible = Session(), Session()
    out, opened = run([ask(1, "a"), {"id": 2, "op": "login"}], [first, visible])
    assert out[-1] == {"id": 2}
    assert [signing_in for _, signing_in in opened] == [False, True]
    assert first.closed and visible.closed


def test_bad_requests_answer_with_an_error_and_keep_the_bridge_running():
    out, _ = run([{"id": 1, "op": "nope"}, {"id": 2, "op": "ask"}, ask(3, "a")], [Session()])
    assert out[0]["kind"] == "BridgeError" and out[1]["kind"] == "BridgeError"
    assert out[2]["text"] == "re: open 3"


def test_images_go_with_the_question_and_a_refusal_is_reported():
    session = Session()
    out = []
    bridge = Bridge(lambda signing_in: session, out.append)
    bridge.handle({**ask(1, "a"), "files": ["/tmp/area.png"]})
    sent = next(iter(bridge.pending.values()))[1]
    assert sent.files == ["/tmp/area.png"]
    bridge.poll()
    assert out[-1] == {"id": 1, "text": "re: open 1", "opened": True}
    bridge.handle({**ask(2, "b"), "files": ["/tmp/blocked.png"]})
    bridge.poll()
    assert out[-1] == {"id": 2, "text": "re: open 2", "opened": True, "files_blocked": True}


def test_math_comes_back_as_tex():
    import shutil

    from webchat.bridge import TO_MARKDOWN

    sync_api = pytest.importorskip("playwright.sync_api")
    html = """<div id=r><p>Roots are <span class="math-inline" data-math="x=\\frac{-b}{2a}"><span class="katex">x=−b2a</span></span> here.</p>
    <div class="math-block" data-math="\\sum_i x_i"><span class="katex-display">∑ixi</span></div>
    <p>Old style <span class="katex"><math><semantics><mi>y</mi><annotation encoding="application/x-tex">y^2</annotation></semantics></math><span class="katex-html">y2</span></span>.</p>
    <p>Icon <svg><text>junk</text></svg>gone</p></div>"""
    with sync_api.sync_playwright() as p:
        try:
            browser = p.chromium.launch(executable_path=shutil.which("chromium") or None)
        except Exception as error:  # no browser on this machine
            pytest.skip(f"no Chromium: {error}")
        page = browser.new_page()
        page.set_content(html)
        markdown = page.locator("#r").evaluate(TO_MARKDOWN)
        browser.close()
    assert "$x=\\frac{-b}{2a}$" in markdown
    assert "$$\\sum_i x_i$$" in markdown
    assert "$y^2$" in markdown
    assert "junk" not in markdown and "−b2a" not in markdown


def test_broken_characters_are_repaired():
    from webchat.bridge import well_formed

    import json

    request = json.loads('{"opening": "MRR = \\ud835\\udc46 and \\ud835", "files": ["a"]}')
    fixed = well_formed(request)
    assert fixed["opening"] == "MRR = \U0001d446 and \ufffd"
    fixed["opening"].encode("utf-8")
    assert fixed["files"] == ["a"]
