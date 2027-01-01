#!/usr/bin/env python3
"""journalctl with folding."""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import run, tool  # noqa: E402


@tool
def main(unit: str = "", priority: str = "warning", since: str = "1 hour ago", grep: str = "", boot: bool = True, user: bool = False, limit: int = 40):
    cmd = ["journalctl", "--no-pager", "-q", "-o", "json", "-n", "5000", f"--priority={priority}", f"--since={since}", "--output-fields=MESSAGE,_SYSTEMD_UNIT,SYSLOG_IDENTIFIER,PRIORITY,_PID"]
    cmd += ["--user"] * user + ["-b"] * boot + ([f"--unit={unit}"] if unit else []) + ([f"--grep={grep}"] if grep else [])
    folded: dict[tuple, dict] = {}
    total = 0
    for line in run(cmd, ok=(0, 1)).stdout.splitlines():
        e = json.loads(line)
        msg = e.get("MESSAGE") or ""
        if isinstance(msg, list):
            msg = bytes(msg).decode(errors="replace")
        who = e.get("_SYSTEMD_UNIT") or e.get("SYSLOG_IDENTIFIER") or "kernel"
        key = who, re.sub(r"0x[0-9a-f]+|\b[0-9a-f]{8,}\b|\d+", "#", msg)[:300]
        at = int(e["__REALTIME_TIMESTAMP"]) // 1000000
        total += 1
        row = folded.setdefault(key, {"unit": who, "priority": int(e.get("PRIORITY", 6)), "count": 0, "first": at, "message": msg[:500]})
        row["count"] += 1
        row["last"] = at
    rows = sorted(folded.values(), key=lambda r: (r["priority"], -r["count"]))[:limit]
    when = run(["date", "-Iseconds", "-f", "-"], stdin="".join(f"@{r[k]}\n" for r in rows for k in ("first", "last"))).stdout.split() if rows else []
    for i, r in enumerate(rows):
        r["first"], r["last"] = when[2 * i], when[2 * i + 1]
    return {"entries": total, "distinct": len(folded), "capped": total == 5000, "messages": rows}
