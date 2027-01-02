#!/usr/bin/env python3
"""Play manifest modules through the real leviathan binary.

A small stand-in server speaks the OpenAI chat API and answers with the exact
protocol text a case asks for. So a module goes through everything a model
would put it through: manifest loading, the prompt, the parser, dispatch, the
result tag in the next prompt. Only the model's choices are scripted.

    play.py                     every case
    play.py git_ feed:          only cases whose id contains one of these
    play.py --list              ids, and what each one needs
    play.py --keep DIR          keep prompts, results and stderr per case
    play.py --report FILE       write a markdown table

A case that needs something this machine lacks (docker, systemd, a GPU) is
skipped and says so. It never counts as played.
"""
from __future__ import annotations

import argparse
import concurrent.futures as futures
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Callable

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
BIN = Path(os.environ.get("LEVIATHAN_BIN", ROOT / "leviathan"))
RESULT = re.compile(r'<result id="(?P<id>[^"]+)" ok="(?P<ok>true|false)"(?P<attrs>[^>]*?)(?:/>|>(?P<body>.*?)</result>)', re.S)
FINAL = '<response final="true">played</response>'


class Model(ThreadingHTTPServer):
    """Replies with the next scripted answer and keeps every prompt."""

    daemon_threads = True

    def __init__(self, replies: list[Any]):
        super().__init__(("127.0.0.1", 0), Handler)
        self.replies = list(replies)
        self.prompts: list[str] = []
        self.lock = threading.Lock()
        threading.Thread(target=self.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True).start()

    def answer(self, messages: list[dict]) -> str:
        with self.lock:
            text = "\n".join(m["content"] for m in messages if isinstance(m.get("content"), str))
            self.prompts.append(text)
            reply = self.replies.pop(0) if self.replies else FINAL
        return reply(text) if callable(reply) else reply


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *_):
        pass

    def do_GET(self):
        self.send(json.dumps({"data": [{"id": "local", "meta": {"n_ctx": 32768}}]}), "application/json")

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        reply = self.server.answer(body["messages"])
        usage = {"prompt_tokens": 1, "completion_tokens": 1, "total_tokens": 2}
        if not body.get("stream"):
            self.send(json.dumps({"choices": [{"message": {"role": "assistant", "content": reply}, "finish_reason": "stop"}], "usage": usage}), "application/json")
            return
        chunks = [{"choices": [{"delta": {"content": reply}}]}, {"choices": [{"delta": {}, "finish_reason": "stop"}], "usage": usage}]
        self.send("".join(f"data: {json.dumps(c)}\n\n" for c in chunks) + "data: [DONE]\n\n", "text/event-stream")

    def send(self, text: str, kind: str):
        data = text.encode()
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


@dataclass
class Result:
    id: str
    ok: bool
    attrs: str
    body: str

    @property
    def json(self) -> Any:
        return json.loads(self.body)


@dataclass
class Played:
    results: dict[str, Result]
    prompts: list[str]
    stdout: str
    stderr: str
    code: int
    ws: Path

    def __getitem__(self, key: str) -> Result:
        if key not in self.results:
            raise AssertionError(f"no result for action {key}; stderr: {self.stderr[-300:]!r}")
        return self.results[key]


@dataclass
class Case:
    id: str
    imports: dict[str, list[str]]
    replies: list[Any]
    check: Callable[[Played], None]
    setup: Callable[[Path], dict | None] | None = None
    needs: list[str] = field(default_factory=list)
    agent: str | None = None  # play a shipped agent instead of a generated one
    argv: list[str] | None = None  # the command line itself is under test
    timeout: int = 90
    teardown: Callable[[Path], None] | None = None


def act(kind: str, name: str, body: Any = None, id: str = "a1", **attrs: Any) -> str:
    text = body if isinstance(body, str) else json.dumps(body if body is not None else {})
    extra = "".join(f' {k}="{v}"' for k, v in attrs.items())
    return f'<action type="{kind}" name="{name}" id="{id}"{extra}>{text}</action>'


def agent_yaml(imports: dict[str, list[str] | str], where: Path) -> str:
    lines = [
        "kind: Agent", "name: player", 'version: "1.0"', "summary: plays one module",
        "cognitive_engine:", "  primary:", "    provider: llamacpp", "    model: local",
        "context:", f"  harness: {os.path.relpath(ROOT / 'manifests/harness/local.md', where)}",
        "runtime:", "  max_iterations: 12", "import:",
    ]
    for kind, names in imports.items():
        lines.append(f"  {kind}:")
        lines += [names.strip("\n")] if isinstance(names, str) else [f"    - {n}" for n in names]
    return "\n".join(lines) + "\n"


def tcp(port: int) -> bool:
    with socket.socket() as s:
        s.settimeout(0.5)
        return s.connect_ex(("127.0.0.1", port)) == 0


PROBES: dict[str, Callable[[], bool]] = {
    "docker!": lambda: subprocess.run(["docker", "info"], capture_output=True, timeout=10).returncode == 0,
    "systemd": lambda: Path("/run/systemd/system").is_dir(),
    "nvidia": lambda: shutil.which("nvidia-smi") is not None and subprocess.run(["nvidia-smi", "-L"], capture_output=True).returncode == 0,
}


def probe(need: str) -> bool:
    """tcp:PORT answers, free:PORT does not, $NAME is set, /path exists, a PROBES entry, or a command."""
    kind, _, rest = need.partition(":")
    if kind in ("tcp", "free"):
        return tcp(int(rest)) == (kind == "tcp")
    if need.startswith("$"):
        return bool(os.environ.get(need[1:]))
    if need.startswith("/"):
        return Path(need).exists()
    return PROBES[need]() if need in PROBES else shutil.which(need) is not None


def missing(needs: list[str], memo: dict[str, bool] = {}) -> list[str]:
    for n in needs:
        if n not in memo:
            try:
                memo[n] = probe(n)
            except (OSError, subprocess.SubprocessError):
                memo[n] = False
    return [n for n in needs if not memo[n]]


def play(case: Case, keep: Path | None) -> tuple[str, str, float]:
    gone = missing(case.needs)
    if gone:
        return "skip", "needs " + ", ".join(gone), 0.0
    start = time.monotonic()
    tmp = Path(tempfile.mkdtemp(prefix="play-"))
    ws = tmp / "ws"
    home = tmp / "home"
    agent_dir = tmp / "agent"
    for d in (ws, home, agent_dir):
        d.mkdir()
    # A step that names a cloud model finds no network here: say so at once, not after the 90 s a person would wait.
    (home / ".config/leviathan").mkdir(parents=True)
    (home / ".config/leviathan/config").write_text("retry_patience = 2\n")
    model: Model | None = None
    try:
        given = (case.setup(ws) if case.setup else None) or {}
        fill = lambda s: s if callable(s) else re.sub(r"@(\w+)@", lambda m: str(given.get(m[1], ws if m[1] == "ws" else m[0])), s)
        model = Model([fill(r) for r in case.replies])
        env = {k: v for k, v in os.environ.items() if not re.search(r"(KEY|TOKEN)$", k) and not k.startswith("LEVIATHAN_")}
        env |= {"HOME": str(home), "LLAMACPP_BASE_URL": f"http://127.0.0.1:{model.server_port}/v1", "NO_PROXY": "127.0.0.1,localhost"}
        env |= {k: str(v) for k, v in given.get("env", {}).items()}
        if case.agent:
            target = str(ROOT / case.agent)
            extra = ["--provider=llamacpp", "--model=local"]
        else:
            (agent_dir / "agent.yml").write_text(fill(agent_yaml(case.imports, agent_dir)))
            target, extra = str(agent_dir / "agent.yml"), []
        which = case.argv or [*extra, "run", f"--manifest={target}"]
        cmd = [str(BIN), *which, "--ephemeral", "--no-session", "--no-ansi", "-p", "play the module"]
        try:
            pr = subprocess.run(cmd, cwd=ws, env=env, capture_output=True, text=True, errors="replace", timeout=case.timeout, stdin=subprocess.DEVNULL)
            out, err, code = pr.stdout, pr.stderr, pr.returncode
        except subprocess.TimeoutExpired as e:
            return "FAIL", f"no answer after {case.timeout}s: {(e.stderr or b'')[-200:]!r}", time.monotonic() - start
        seen = "\n".join(model.prompts)
        results = {m["id"]: Result(m["id"], m["ok"] == "true", m["attrs"], m["body"] or "") for m in RESULT.finditer(seen)}
        played = Played(results, model.prompts, out, err, code, ws)
        if keep:
            d = keep / re.sub(r"[^\w.-]", "_", case.id)
            d.mkdir(parents=True, exist_ok=True)
            for i, p in enumerate(model.prompts):
                (d / f"prompt-{i}.txt").write_text(p)
            (d / "stderr.txt").write_text(err)
            (d / "stdout.txt").write_text(out)
        assert code == 0, f"leviathan exited {code}: {err[-300:]!r}"
        case.check(played)
        return "ok", "", time.monotonic() - start
    except (AssertionError, KeyError, IndexError, TypeError, ValueError, OSError, subprocess.SubprocessError) as e:
        return "FAIL", f"{type(e).__name__}: {e}"[:900], time.monotonic() - start
    finally:
        if model:
            model.shutdown()
            model.server_close()
        if case.teardown:
            case.teardown(ws)
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import cases

    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("only", nargs="*")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--keep", type=Path)
    ap.add_argument("--report", type=Path)
    ap.add_argument("-j", type=int, default=min(6, os.cpu_count() or 2))
    a = ap.parse_args()
    todo = [c for c in cases.ALL if not a.only or any(o in c.id for o in a.only)]
    if a.list:
        for c in todo:
            print(f"{c.id:34} {' '.join(c.needs)}")
        return 0
    if not BIN.exists():
        print(f"no binary at {BIN}: run make leviathan", file=sys.stderr)
        return 2
    rows = []
    with futures.ThreadPoolExecutor(a.j) as pool:
        for c, (state, why, secs) in zip(todo, pool.map(lambda c: play(c, a.keep), todo)):
            rows.append((c.id, state, why, secs))
            print(f"{state:4} {c.id:34} {secs:5.1f}s  {why}", flush=True)
    n = {s: sum(r[1] == s for r in rows) for s in ("ok", "FAIL", "skip")}
    print(f"\n{n['ok']} played, {n['FAIL']} failed, {n['skip']} skipped")
    if a.report:
        a.report.write_text("| Module | Result | Time | Note |\n|---|---|---|---|\n" + "".join(f"| {i} | {s} | {t:.1f}s | {w.replace('|', '/')[:160]} |\n" for i, s, w, t in rows))
    return 1 if n["FAIL"] else 0


if __name__ == "__main__":
    sys.exit(main())
