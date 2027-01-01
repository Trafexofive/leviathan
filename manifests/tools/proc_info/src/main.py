#!/usr/bin/env python3
"""/proc, read directly."""
from __future__ import annotations

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, human, tool  # noqa: E402


HZ = os.sysconf("SC_CLK_TCK")
PAGE = os.sysconf("SC_PAGE_SIZE")


def read(pid: int, name: str) -> str:
    try:
        return Path(f"/proc/{pid}/{name}").read_text(errors="replace")
    except (OSError, ValueError):
        return ""


def stat(pid: int) -> dict | None:
    text = read(pid, "stat")
    if not text:
        return None
    name, _, rest = text.partition("(")[2].rpartition(")")
    f = rest.split()
    return {"pid": pid, "name": name, "state": f[0], "ppid": int(f[1]), "ticks": int(f[11]) + int(f[12]), "threads": int(f[17]), "rss": int(f[21]) * PAGE}


def everyone() -> dict[int, dict]:
    return {s["pid"]: s for p in os.listdir("/proc") if p.isdigit() and (s := stat(int(p)))}


def command(pid: int, name: str) -> str:
    return read(pid, "cmdline").replace("\0", " ").strip()[:200] or f"[{name}]"


@tool
def main(pid: int = 0, sort: str = "cpu", match: str = "", limit: int = 15):
    first = everyone()
    if pid:
        me = first.get(pid)
        if not me:
            raise Fail(f"no process {pid}")
        chain, at = [], me["ppid"]
        while at in first:
            chain.append(f"{at} {first[at]['name']}")
            at = first[at]["ppid"]
        fds = []
        try:
            for fd in sorted(os.listdir(f"/proc/{pid}/fd"), key=int):
                try:
                    fds.append(os.readlink(f"/proc/{pid}/fd/{fd}"))
                except OSError:
                    pass
        except OSError:
            fds = ["not readable as this user"]
        limits = {l[:26].strip(): l[26:47].strip() for l in read(pid, "limits").splitlines()[1:] if l.startswith(("Max open files", "Max processes", "Max locked", "Max core"))}
        link = lambda n: os.readlink(f"/proc/{pid}/{n}") if os.access(f"/proc/{pid}/{n}", os.R_OK) else None
        return {"pid": pid, "command": command(pid, me["name"]), "state": me["state"], "threads": me["threads"], "memory": human(me["rss"]), "cpu_seconds": me["ticks"] / HZ,
                "cwd": link("cwd"), "exe": link("exe"), "parents": chain, "children": [f"{p} {s['name']}" for p, s in first.items() if s["ppid"] == pid],
                "files": sorted({f for f in fds if f.startswith("/") and not f.startswith("/dev/")})[:40], "sockets": sum(f.startswith("socket:") for f in fds), "open_fds": len(fds),
                "limits": limits, "env_names": sorted(v.split("=", 1)[0] for v in read(pid, "environ").split("\0") if "=" in v), "cgroup": read(pid, "cgroup").strip().rpartition("::")[2]}
    time.sleep(0.5)
    second = everyone()
    rows = []
    for p, s in second.items():
        cmd = command(p, s["name"])
        if match.lower() in cmd.lower() and p != os.getpid():
            rows.append({"pid": p, "command": cmd, "cpu_percent": round((s["ticks"] - first.get(p, s)["ticks"]) / HZ / 0.5 * 100, 1), "memory": human(s["rss"]), "threads": s["threads"], "_": s["rss"]})
    rows.sort(key=lambda r: (r["cpu_percent"], r["_"]) if sort == "cpu" else (r["_"],), reverse=True)
    for r in rows:
        r.pop("_")
    return {"processes": rows[:limit], "total": len(rows)}
