#!/usr/bin/env python3
"""ss, as data."""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import run, tool  # noqa: E402


@tool
def main(port: int = 0, public_only: bool = False):
    docker = {}
    for line in run(["bash", "-c", "command -v docker >/dev/null && docker ps --format json || true"], ok=None).stdout.splitlines():
        if line.startswith("{"):
            c = json.loads(line)
            for p in re.findall(r":(\d+)->", c["Ports"]):
                docker[int(p)] = c["Names"]
    rows: dict = {}
    for line in run(["ss", "-tulpnH"]).stdout.splitlines():
        proto, _, _, _, local, _, *proc = line.split(maxsplit=6)
        host, _, number = local.rpartition(":")
        number = int(number)
        host = host.strip("[]").split("%")[0]
        if port and number != port:
            continue
        who = re.search(r'"([^"]+)",pid=(\d+)', proc[0]) if proc else None
        public = not (host.startswith("127.") or host == "::1")
        if public_only and not public:
            continue
        r = rows.setdefault((proto, number, who[2] if who else None), {"port": number, "proto": proto, "addresses": [], "public": False, "process": who[1] if who else None, "pid": int(who[2]) if who else None})
        r["addresses"].append(host)
        r["public"] |= public
        if number in docker:
            r["container"] = docker[number]
    out = {"listening": sorted(rows.values(), key=lambda r: (not r["public"], r["port"]))}
    if port:
        out["connected"] = [f"{l.split()[4]} {l.split()[0]}" for l in run(["ss", "-tnH", f"( sport = :{port} )"]).stdout.splitlines()][:40]
    return out
