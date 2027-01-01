#!/usr/bin/env python3
"""systemctl and journalctl, read-only."""
from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tail, tool  # noqa: E402


PROPS = "Id,Description,LoadState,ActiveState,SubState,Result,ExecMainStatus,NRestarts,MemoryCurrent,ActiveEnterTimestamp,FragmentPath,DropInPaths,UnitFileState,ExecStart,Requires,After"


@tool
def main(show: str = "failed", unit: str = "", user: bool = False, lines: int = 15):
    who = ["--user"] if user else []
    ctl = lambda *a: run(["systemctl", *who, "--no-pager", *a], ok=None)
    log = lambda u: run(["journalctl", *who, "--no-pager", "-q", "-n", str(lines), "-o", "short-iso", "-u", u], ok=None).stdout.strip()
    if show == "status":
        if not unit or unit.startswith("-"):
            raise Fail("status needs a unit")
        p = dict(l.split("=", 1) for l in ctl("show", unit, f"--property={PROPS}").stdout.splitlines() if "=" in l)
        if p.get("LoadState") == "not-found":
            raise Fail(f"no unit {unit} in the {'user' if user else 'system'} manager")
        return {"unit": {k: v for k, v in p.items() if v and v != "[not set]"}, "file": tail(ctl("cat", unit).stdout, 4000), "log": log(unit)}
    args = {"failed": ["list-units", "--failed"], "timers": ["list-timers", "--all"], "running": ["list-units", "--type=service", "--state=running"]}[show]
    p = ctl(*args, "--output=json")
    if p.returncode and not p.stdout.strip():
        raise Fail(tail(p.stderr, 400))
    rows = json.loads(p.stdout or "[]")
    if show == "failed":
        for r in rows:
            r["log"] = log(r["unit"])
    if show == "timers":
        for r in rows:
            for k in ("next", "last"):
                r[k] = run(["date", "-Iseconds", "-d", f"@{r[k] // 1000000}"]).stdout.strip() if r.get(k) else None
            r.pop("left", None), r.pop("passed", None)
    return {"manager": "user" if user else "system", "units": rows}
