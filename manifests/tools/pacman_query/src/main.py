#!/usr/bin/env python3
"""pacman -Q, as data."""
from __future__ import annotations

import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


def packages(*flags: str) -> list[dict]:
    text = run(["pacman", "-Qi", *flags], ok=(0, 1)).stdout
    out = []
    for block in text.strip().split("\n\n"):
        p: dict = {}
        key = ""
        for line in block.splitlines():
            m = re.match(r"^(\S[^:]*?)\s*: (.*)$", line)
            if m:
                key = m[1].lower().replace(" ", "_")
                p[key] = m[2].strip()
            elif key:
                p[key] += " " + line.strip()
        if p:
            out.append({k: v for k, v in p.items() if v != "None"})
    return out


@tool
def main(show: str = "info", name: str = "", limit: int = 60):
    if show in ("owner", "info", "files", "search") and (not name or name.startswith("-")):
        raise Fail(f"{show} needs a name")
    if show == "owner":
        target = shutil.which(name) or name
        line = run(["pacman", "-Qo", "--", target]).stdout.strip()
        pkg, version = line.rsplit(" is owned by ", 1)[1].split()
        return {"file": target, "package": pkg, "version": version}
    if show == "info":
        return {"package": packages("--", name)[0]}
    if show == "files":
        every = [f for f in run(["pacman", "-Qlq", "--", name]).stdout.splitlines() if not f.endswith("/")]
        return {"package": name, "files": every[:limit], "total": len(every)}
    if show == "search":
        rows = re.findall(r"^local/(\S+) (\S+).*\n\s+(.*)$", run(["pacman", "-Qs", "--", name], ok=(0, 1)).stdout, re.M)
        return {"packages": [{"name": n, "version": v, "about": a} for n, v, a in rows[:limit]], "total": len(rows)}
    if show == "changed":
        rows = [l.split(maxsplit=1) for l in run(["pacman", "-Qii"]).stdout.splitlines() if "[modified]" in l]
        return {"config_files": sorted({re.sub(r"\s*\[modified\].*", "", " ".join(r)).replace("Backup Files : ", "").strip() for r in rows})[:limit]}
    if show == "largest":
        unit = {"B": 1, "KiB": 1 << 10, "MiB": 1 << 20, "GiB": 1 << 30}
        size = lambda p: float(p["installed_size"].split()[0]) * unit[p["installed_size"].split()[1]]
        return {"packages": [{"name": p["name"], "size": p["installed_size"], "reason": p.get("install_reason")} for p in sorted(packages(), key=size, reverse=True)[:limit]]}
    flag = {"orphans": "-Qdtq", "explicit": "-Qeq", "foreign": "-Qmq"}[show]
    names = run(["pacman", flag], ok=(0, 1)).stdout.split()
    return {"packages": names[:limit], "total": len(names)}
