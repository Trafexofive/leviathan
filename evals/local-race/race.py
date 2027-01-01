#!/usr/bin/env python3
"""Race the two context modes of the local agent on one llama-server.

Same model, tasks, sampling and seeds; only --context-mode differs. A small
proxy sits between leviathan and llama-server: it sets the seed and records the
server's own timings, so neither mode reports on itself.

The rule, fixed before the first run: rewrite wins if it solves at least as many
runs as append and spends less wall time over all paired runs.

Behind a cloud API (relay.py) there is no local time or cache to measure. There,
also fixed before the first run, the only verdict is whether rewrite solves at
least as many runs as append; tokens and re-read text are reported beside it.

    race.py run [--repeats 5] [--tasks bugs,spec] [--out runs/local-race/NAME]
    race.py report runs/local-race/NAME

run skips pairs already in results.jsonl, so an interrupted race continues.
"""
from __future__ import annotations

import argparse
import http.client
import json
import os
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
from collections import defaultdict
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import tasks  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
MODES = ("append", "rewrite")
RUN_TIMEOUT = 900


class Recorder(ThreadingHTTPServer):
    """Forwards to llama-server and keeps the timings of each generation."""

    def __init__(self, upstream: str):
        super().__init__(("127.0.0.1", 0), Handler)
        self.upstream = urllib.parse.urlsplit(upstream)
        self.seed = 0
        self.cloud = False
        self.last_text = ""
        self.calls: list[dict] = []
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def connect(self) -> http.client.HTTPConnection:
        return http.client.HTTPConnection(self.upstream.hostname, self.upstream.port or 80, timeout=RUN_TIMEOUT)

    def ask(self, method: str, path: str, body: dict | None = None):
        c = self.connect()
        c.request(method, path, json.dumps(body) if body is not None else None, {"Content-Type": "application/json"})
        r = c.getresponse()
        data = r.read()
        return r.status, json.loads(data) if data else None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"  # a closed connection ends the stream

    def log_message(self, *_):
        pass

    def do_GET(self):
        self.forward(None)

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        body["seed"] = self.server.seed + len(self.server.calls)
        body["timings_per_token"] = True  # still measured when leviathan stops a reply early
        self.forward(body)

    def forward(self, body):
        t0 = time.monotonic()
        call = {"status": 0}
        if body is not None:
            text = "".join(f"\0{m['role']}\0{m.get('content') or ''}" for m in body.get("messages", []))
            # What a local server could not reuse from the prompt before this one.
            call |= {"chars": len(text), "new_chars": len(text) - len(os.path.commonprefix([text, self.server.last_text]))}
            self.server.last_text = text
            self.server.calls.append(call)
        conn = self.server.connect()
        try:
            conn.request(self.command, self.path, json.dumps(body) if body is not None else None,
                         {"Content-Type": "application/json"})
            r = conn.getresponse()
            call["status"] = r.status
            self.send_response(r.status)
            self.send_header("Content-Type", r.getheader("Content-Type", "application/json"))
            self.end_headers()
            for line in r:
                if not call.get("error"):
                    try:
                        self.wfile.write(line)
                        self.wfile.flush()
                    except OSError as e:  # leviathan hung up: it stops a reply after an action
                        call["error"] = repr(e)
                        if not self.server.cloud:
                            break  # a cloud API reports usage only in its last line
                if b'"timings"' in line:
                    try:
                        call.update(json.loads(line.removeprefix(b"data: "))["timings"])
                    except (ValueError, KeyError):
                        pass
                elif r.status >= 400:
                    call["error"] = line.decode(errors="replace")[:300]
        except OSError as e:
            call["error"] = repr(e)
        finally:
            conn.close()
            call["wall_s"] = time.monotonic() - t0


def one_run(rec: Recorder, binary: Path, task: str, mode: str, seed: int, keep: Path) -> dict:
    prompt, build, judge = tasks.TASKS[task]
    keep.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="race-") as tmp:
        work, home = Path(tmp, "work"), Path(tmp, "home")
        work.mkdir()
        home.mkdir()
        build(work)
        rec.ask("POST", "/slots/0?action=erase")  # both modes start with a cold cache
        rec.seed, rec.calls, rec.last_text = seed, [], ""
        env = {**os.environ, "HOME": str(home), "LLAMACPP_BASE_URL": f"http://127.0.0.1:{rec.server_port}/v1",
               "LEVIATHAN_HOME": str(ROOT), "LEVIATHAN_PROMPT_DUMP_DIR": str(keep / "prompts"), "PYTHONDONTWRITEBYTECODE": "1"}
        env.pop("XDG_DATA_HOME", None)
        t0 = time.monotonic()
        with open(keep / "out.txt", "w") as log:
            try:
                rc = subprocess.run([binary, "run", f"--manifest={ROOT}/manifests/agents/local/agent.yml", "--context-mode", mode,
                                     "--headless", "--no-ansi", "-p", prompt],
                                    cwd=work, env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                                    timeout=RUN_TIMEOUT * (4 if rec.cloud else 1)).returncode
            except subprocess.TimeoutExpired:
                rc = 124
        wall = time.monotonic() - t0
        verdict = judge(work)
    calls = rec.calls
    total = lambda k: sum(c.get(k, 0) for c in calls)
    return {"task": task, "mode": mode, "seed": seed, "solved": not verdict, "why": verdict, "exit": rc,
            "wall_s": round(wall, 2), "steps": len(calls),
            "prompt_tokens": total("prompt_n") + total("cache_n"), "prefilled_tokens": total("prompt_n"),
            "prefill_s": round(total("prompt_ms") / 1000, 2),
            "generated_tokens": total("predicted_n"), "generate_s": round(total("predicted_ms") / 1000, 2),
            "largest_prompt": max((c.get("prompt_n", 0) + c.get("cache_n", 0) for c in calls), default=0),
            "chars": total("chars"), "new_chars": total("new_chars"),
            "errors": [c["error"] for c in calls if c.get("status", 0) >= 400]}


def run(a) -> None:
    out = Path(a.out or ROOT / "runs/local-race" / time.strftime("%Y%m%d-%H%M"))
    out.mkdir(parents=True, exist_ok=True)
    rec = Recorder(a.server)
    for _ in range(180):
        try:
            status, health = rec.ask("GET", "/health")
            if status == 200:
                break
            if status == 500:
                sys.exit(f"the relay cannot use the API: {health['error']}")
        except OSError:
            pass
        time.sleep(1)
    else:
        sys.exit(f"no llama-server at {a.server}")
    props = rec.ask("GET", "/props")[1]
    rec.cloud = str(props.get("build_info", "")).startswith("cloud")
    (out / "setup.json").write_text(json.dumps({
        "model": props.get("model_path"), "server_build": props.get("build_info"),
        "cloud": rec.cloud, "n_ctx": props.get("default_generation_settings", {}).get("n_ctx"),
        "commit": os.environ.get("RACE_COMMIT", "?"),
    }, indent=1))
    results = out / "results.jsonl"
    done = {(r["task"], r["mode"], r["seed"]) for r in load(out)} if results.exists() else set()
    names = a.tasks.split(",") if a.tasks else list(tasks.TASKS)
    todo = []
    for rep in range(a.repeats):
        order = names[:]
        random.Random(rep).shuffle(order)
        for i, t in enumerate(order):  # the mode that goes first alternates
            todo += [(t, m, 1000 * (rep + 1)) for m in (MODES if (i + rep) % 2 else MODES[::-1])]
    for n, (t, m, seed) in enumerate(todo, 1):
        if (t, m, seed) in done:
            continue
        r = one_run(rec, Path(a.binary).resolve(), t, m, seed, out / "runs" / f"{t}-{seed}-{m}")
        if not r["steps"]:
            sys.exit(f"{t} {m}: no request reached the model, see {out}/runs")
        if rec.cloud and r["errors"]:  # the API's fault, so it is nobody's loss; the same command continues
            sys.exit(f"{t} {m}: the API refused, this run is not counted: {r['errors'][0]}\nContinue with --out {os.path.relpath(out, ROOT)}")
        with open(results, "a") as f:
            f.write(json.dumps(r) + "\n")
        print(f"[{n}/{len(todo)}] {t:<10} {m:<8} {'ok  ' if r['solved'] else 'FAIL'} {r['wall_s']:6.1f}s "
              f"{r['steps']:3} steps {r['prefilled_tokens']:7} prefilled {r['why'][:70]!r}", flush=True)
    report(out)


def load(out: Path) -> list[dict]:
    return [json.loads(line) for line in (out / "results.jsonl").read_text().splitlines() if line]


def interval(pairs: list[tuple[float, float]]) -> tuple[float, float]:
    """95% bootstrap interval of sum(rewrite) / sum(append) over pairs."""
    rng = random.Random(1)
    ratios = sorted(sum(b for _, b in s) / max(1e-9, sum(a for a, _ in s))
                    for s in (rng.choices(pairs, k=len(pairs)) for _ in range(4000)))
    return ratios[100], ratios[3899]


def report(out: Path) -> None:
    by_key: dict = defaultdict(dict)
    for r in load(out):
        by_key[(r["task"], r["seed"])][r["mode"]] = r
    pairs = [(p["append"], p["rewrite"]) for p in by_key.values() if len(p) == 2]
    if not pairs:
        sys.exit("no finished pairs yet")
    setup = json.loads((out / "setup.json").read_text())
    side = {"append": [p[0] for p in pairs], "rewrite": [p[1] for p in pairs]}
    cloud = setup.get("cloud", False)
    where = setup["server_build"] if cloud else f"{setup['n_ctx']} tokens of context"
    lines = [f"{Path(setup['model'] or '?').name}, {where}, {len(pairs)} runs per mode "
             f"({len({p[0]['task'] for p in pairs})} tasks), leviathan {setup['commit']}.", "",
             "| | append | rewrite | rewrite / append (95%) |", "|---|---|---|---|",
             "| Runs solved | " + " | ".join(f"{sum(r['solved'] for r in side[m])}/{len(pairs)}" for m in MODES) + " | |"]
    for label, key, fmt in (("Wall time, min", "wall_s", lambda v: f"{v / 60:.1f}"), ("Steps", "steps", str),
                            ("Prompt tokens sent", "prompt_tokens", lambda v: f"{v:,}"),
                            ("Prompt tokens processed", "prefilled_tokens", lambda v: f"{v:,}"),
                            ("Prefill time, min", "prefill_s", lambda v: f"{v / 60:.1f}"),
                            ("Tokens generated", "generated_tokens", lambda v: f"{v:,}"),
                            ("Generation time, min", "generate_s", lambda v: f"{v / 60:.1f}"),
                            ("Prompt text, characters", "chars", lambda v: f"{v:,}"),
                            ("of it not reusable from the prompt before", "new_chars", lambda v: f"{v:,}")):
        if cloud and (key.endswith("_s") or key == "prefilled_tokens"):
            continue
        a, b = (sum(r[key] for r in side[m]) for m in MODES)
        lo, hi = interval([(x[key], y[key]) for x, y in pairs])
        lines.append(f"| {label} | {fmt(a)} | {fmt(b)} | {b / max(a, 1e-9):.2f} ({lo:.2f} to {hi:.2f}) |")
    lines.append("| Largest prompt | " + " | ".join(f"{max(r['largest_prompt'] for r in side[m]):,}" for m in MODES) + " | |")
    unit, each = ("steps", "steps") if cloud else ("s", "wall_s")
    lines += ["", f"| Task | solved, append | solved, rewrite | median {unit}, append | median {unit}, rewrite |", "|---|---|---|---|---|"]
    for t in tasks.TASKS:
        s = {m: [r for r in side[m] if r["task"] == t] for m in MODES}
        if s["append"]:
            lines.append(f"| {t} | " + " | ".join(f"{sum(r['solved'] for r in s[m])}/{len(s[m])}" for m in MODES) + " | "
                         + " | ".join(f"{statistics.median(r[each] for r in s[m]):.0f}" for m in MODES) + " |")
    solved = [sum(r["solved"] for r in side[m]) for m in MODES]
    wall = [sum(r["wall_s"] for r in side[m]) for m in MODES]
    won = solved[1] >= solved[0] and wall[1] < wall[0]
    only = [sum(p[i]["solved"] and not p[1 - i]["solved"] for p in pairs) for i in (0, 1)]
    verdict = (f"rewrite {'solves at least as many' if solved[1] >= solved[0] else 'solves fewer'}. This says nothing about local speed"
               if cloud else f"rewrite {'wins' if won else 'does not win'}")
    lines += ["", f"By the rule set before the run, {verdict}. "
              f"Pairs only append solved: {only[0]}. Pairs only rewrite solved: {only[1]}."]
    text = "\n".join(lines) + "\n"
    (out / "report.md").write_text(text)
    print("\n" + text)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--repeats", type=int, default=5)
    r.add_argument("--tasks", default="")
    r.add_argument("--out", default="")
    r.add_argument("--server", default=os.environ.get("RACE_SERVER", "http://127.0.0.1:8080"))
    r.add_argument("--binary", default=str(ROOT / "leviathan"))
    q = sub.add_parser("report")
    q.add_argument("out", type=Path)
    a = p.parse_args()
    run(a) if a.cmd == "run" else report(a.out)


if __name__ == "__main__":
    main()
