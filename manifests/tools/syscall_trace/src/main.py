#!/usr/bin/env python3
"""strace, condensed."""
from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import run, tail, tool  # noqa: E402


FILTER = {"files": ["-e", "trace=%file"], "network": ["-e", "trace=%network"], "errors": ["-Z"], "summary": ["-c", "-S", "time"]}
CALL = re.compile(r"^(?:\d+\s+)?(\w+)\((.*)\)\s+= (-?\d+|\?|0x[0-9a-f]+)(?: (\w+) \((.+)\))?")


@tool
def main(command: list, show: str = "summary", cwd: str = ".", limit: int = 60, timeout_sec: int = 60):
    with tempfile.NamedTemporaryFile("r", suffix=".strace") as log:
        p = run(["strace", "-f", "-o", log.name, "-s", "120", *FILTER[show], "--", *map(str, command)], cwd=cwd, timeout=timeout_sec, ok=None)
        text = log.read()
    out: dict = {"exit": p.returncode, "stdout": tail(p.stdout, 1500), "stderr": tail(p.stderr, 1500)}
    rows: list = []
    if show == "summary":
        for line in text.splitlines()[2:]:
            w = line.split()
            if len(w) >= 5 and w[0].replace(".", "").isdigit() and w[-1] != "total":
                rows.append({"call": w[-1], "calls": int(w[3]), "errors": int(w[4]) if len(w) == 6 else 0, "seconds": float(w[1])})
    else:
        seen: dict = {}
        for line in text.splitlines():
            m = CALL.match(line)
            if not m:
                continue
            what = re.search(r'"([^"]*)"', m[2])
            key = (m[1], what[1] if show == "files" and what else m[2], m[4])
            seen[key] = seen.get(key, 0) + 1
        rows = [{"call": c, "path" if show == "files" else "args": a, "result": e or "ok", "times": n} for (c, a, e), n in seen.items()]
    return out | {"rows": rows[:limit], "more": max(0, len(rows) - limit)}
