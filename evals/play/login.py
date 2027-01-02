#!/usr/bin/env python3
"""Sign in to Grok in the real TUI, in tmux, against a fake xAI.

    login.py                 every case
    login.py renew           only cases whose name contains one of these
    login.py --show          print the last screen of each case
    login.py --serve         only the fake xAI, to try /login by hand: it prints
                             what to export, and says yes ten seconds after you ask
    LEVIATHAN_BIN=path       try another binary
"""
from __future__ import annotations

import json
import os
import shutil
import stat
import subprocess
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from sessions import BIN, Tui, tmux
from slow_model import SlowModel

CASES = []


def case(fn):
    CASES.append(fn)
    return fn


class FakeXai(ThreadingHTTPServer):
    """Device codes, tokens that renew once each, and an API that takes the newest."""

    daemon_threads = True

    def __init__(self, auto: float = 0):
        super().__init__(("127.0.0.1", 0), Handler)
        self.lock = threading.Lock()
        self.verdict = "authorization_pending"  # or "yes", "access_denied", "expired_token"
        self.auto, self.asked_at = auto, 0.0
        self.n = self.renewed = self.revoked = 0
        self.lives = 3600
        self.tokens: list[str] = []
        self.url = f"http://127.0.0.1:{self.server_port}"
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def pair(self) -> dict:
        self.n += 1
        access, self.refresh = f"SECRET-access-{self.n}", f"SECRET-refresh-{self.n}"
        self.tokens.append(access)
        return {"access_token": access, "refresh_token": self.refresh, "expires_in": self.lives}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def reply(self, code: int, body, kind="application/json") -> None:
        data = body.encode() if isinstance(body, str) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def authorized(self) -> bool:
        x = self.server
        key = self.headers.get("Authorization", "").removeprefix("Bearer ")
        if x.tokens and key == x.tokens[-1]:
            return True
        self.reply(401, {"error": "The OAuth2 access token could not be validated."})
        return False

    def do_GET(self):
        if self.path == "/v1/models" and self.authorized():
            self.reply(200, {"data": [{"id": "grok-4.5"}]})
        elif self.path.startswith("/device"):
            self.reply(200, "a fake xAI", "text/plain")

    def do_POST(self):
        x = self.server
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        f = dict(urllib.parse.parse_qsl(body))
        with x.lock:
            if self.path == "/oauth2/device/code":
                x.asked_at = time.time()
                return self.reply(200, {"device_code": "dev", "user_code": "WXYZ-2345", "expires_in": 900, "interval": 5,
                                        "verification_uri": x.url + "/device",
                                        "verification_uri_complete": x.url + "/device?user_code=WXYZ-2345"})
            if self.path == "/oauth2/token" and "device_code" in f:
                if x.verdict == "yes" or (x.auto and time.time() - x.asked_at > x.auto):
                    return self.reply(200, x.pair())
                return self.reply(400, {"error": x.verdict})
            if self.path == "/oauth2/token":
                if f.get("refresh_token") != x.refresh:
                    return self.reply(400, {"error": "invalid_grant"})
                x.renewed += 1
                return self.reply(200, x.pair())
            if self.path == "/oauth2/revoke":
                x.revoked += 1
                return self.reply(200, {})
        if self.path == "/v1/chat/completions" and self.authorized():
            chunk = {"choices": [{"delta": {"content": '<response final="true">grok says hi</response>'}, "finish_reason": "stop"}]}
            self.reply(200, f"data: {json.dumps(chunk)}\n\ndata: [DONE]\n\n", "text/event-stream")


class SignIn(Tui):
    def __init__(self, name: str):
        self.xai = FakeXai()
        model = SlowModel()
        threading.Thread(target=model.serve_forever, daemon=True).start()
        super().__init__(name, model)

    def start(self, *args: str) -> None:
        self.env["LEVIATHAN_AUTH_TEST_URL"] = self.xai.url
        super().start(*args)

    def cli(self, *args: str) -> tuple[int, str]:
        r = subprocess.run([str(BIN), *args], env={k: str(v) for k, v in self.env.items()}, capture_output=True, text=True,
                           timeout=20, cwd=self.dir / "ws")
        return r.returncode, r.stdout + r.stderr

    @property
    def store(self):
        return self.dir / "home/.config/leviathan/auth.json"

    def login(self) -> None:
        self.send("/login grok")
        self.wait("WXYZ-2345", 5)
        self.xai.verdict = "yes"
        self.wait("Signed in", 5)

    def no_secrets(self) -> None:
        """The store is the one place for a token: no session, history or log has it."""
        for p in self.dir.rglob("*"):
            if p.is_file() and p != self.store:
                assert b"SECRET-" not in p.read_bytes(), f"a token in {p}"


@case
def chat(t: SignIn):
    """Sign in, switch to Grok, get an answer, sign out."""
    t.send("/login")
    t.wait("Grok: not signed in")
    t.send("/login grok")
    s = t.wait("WXYZ-2345", 5)
    assert t.xai.url + "/device?user_code=WXYZ-2345" in s and "left" in s, "the address and the time left"
    t.keys("?")
    t.wait("Copy the address")
    t.keys("Escape")
    t.xai.verdict = "yes"
    t.wait("Signed in", 5)
    t.keys("Enter")
    t.wait("xai/grok-4.5", 5)
    t.send("hello there")
    t.wait("grok says hi")
    assert stat.S_IMODE(t.store.stat().st_mode) == 0o600
    t.send("/login")
    t.wait("renews itself")
    t.send("/logout grok")
    t.wait("signed out of Grok")
    assert t.xai.revoked == 1 and "SECRET" not in t.store.read_text()
    t.send("still there?")
    t.wait("Sign in with /login grok", 15)
    t.no_secrets()


@case
def renew(t: SignIn):
    """A token refused in the middle of a turn, and one that ran out: the turn goes on."""
    t.login()
    t.keys("Enter")
    t.wait("xai/grok-4.5", 5)
    with t.xai.lock:
        t.xai.tokens.append("SECRET-revoked-elsewhere")
    t.send("first")
    t.wait("grok says hi")
    assert t.xai.renewed == 1, t.xai.renewed
    root = json.loads(t.store.read_text())
    root["accounts"]["xai"]["expires"] = int(time.time()) - 5
    t.store.write_text(json.dumps(root))
    t.send("second")
    t.wait(lambda s: s.count("grok says hi") == 2)
    assert t.xai.renewed == 2, t.xai.renewed
    t.no_secrets()


@case
def no(t: SignIn):
    """Denied, tried again, cancelled, and no network."""
    t.xai.verdict = "access_denied"
    t.send("/login grok")
    t.wait("you said no", 5)
    t.xai.verdict = "expired_token"
    t.keys("r")
    t.wait("ran out", 5)
    t.xai.verdict = "authorization_pending"
    t.keys("Enter")
    t.wait("WXYZ-2345", 5)
    t.keys("Escape")
    t.wait(lambda s: "WXYZ" not in s, 3)
    t.xai.shutdown()
    t.xai.server_close()
    t.send("/login grok")
    t.wait("can't reach", 5)
    t.keys("q")
    assert not t.store.exists()
    t.send("[[quick]] are you there")
    t.wait("quick answer")


@case
def pasted(t: SignIn):
    """A key typed after /login isn't repeated or kept."""
    t.send("/login SECRET-key-123")
    s = t.wait("no sign-in under that name")
    assert "SECRET" not in s, "on the screen"
    t.keys("Up")
    time.sleep(.3)
    assert "SECRET" not in t.text(), "in the history"
    t.keys("C-u")
    t.send("[[quick]] hi")
    t.wait("quick answer")
    t.no_secrets()


@case
def terminal(t: SignIn):
    """The same without the interface."""
    assert t.cli("login") == (0, "Grok: not signed in\n")
    t.xai.verdict = "yes"
    code, out = t.cli("login", "grok", "--no-browser")
    assert code == 0 and "WXYZ-2345" in out and "Signed in to Grok" in out and "SECRET" not in out, out
    code, out = t.cli("login")
    assert "renews itself" in out and "SECRET" not in out, out
    code, out = t.cli("list", "--models=xai")
    assert "grok-4.5" in out, out
    assert t.cli("logout", "grok") == (0, "signed out of Grok\n")
    t.xai.verdict = "access_denied"
    code, out = t.cli("login", "grok", "--no-browser")
    assert code == 1 and "you said no" in out, out
    assert t.cli("login", "nobody")[0] == 2


def main() -> int:
    if "--serve" in sys.argv:
        x = FakeXai(auto=10)
        print(f"export LEVIATHAN_AUTH_TEST_URL={x.url}\nUse another HOME, or it replaces your own sign-in.", flush=True)
        threading.Event().wait()
    if not shutil.which("tmux"):
        print("skipped: needs tmux")
        return 0
    if not BIN.exists():
        print(f"no binary at {BIN}: run make")
        return 2
    words = [a for a in sys.argv[1:] if not a.startswith("-")]
    bad = 0
    for fn in CASES:
        if words and not any(w in fn.__name__ for w in words):
            continue
        t = SignIn("login-" + fn.__name__)
        began = time.time()
        try:
            fn(t)
            print(f"ok    {fn.__name__:10} {time.time() - began:4.1f}s  {fn.__doc__.splitlines()[0]}", flush=True)
        except (AssertionError, subprocess.TimeoutExpired) as e:
            bad += 1
            print(f"FAIL  {fn.__name__:10} {e}\n{t.text()}", flush=True)
        if "--show" in sys.argv:
            print(t.text())
        tmux("kill-session", "-t", t.name)
        shutil.rmtree(t.dir, ignore_errors=True)
    tmux("kill-server")
    return bad


if __name__ == "__main__":
    raise SystemExit(main())
