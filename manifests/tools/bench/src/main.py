#!/usr/bin/env python3
"""A small hyperfine."""
from __future__ import annotations

import os
import resource
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


def once(command: str, cwd: str, limit: int) -> tuple[float, float, int]:
    start = time.perf_counter()
    p = subprocess.Popen(["bash", "-c", command], cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    _, status, usage = os.wait4(p.pid, 0)
    wall = time.perf_counter() - start
    p.returncode = os.waitstatus_to_exitcode(status)
    if p.returncode:
        raise Fail(f"{command!r} exited {p.returncode}")
    if wall > limit:
        raise Fail(f"{command!r} took {wall:.0f}s, over the limit of {limit}s a run")
    return wall * 1000, (usage.ru_utime + usage.ru_stime) * 1000, usage.ru_maxrss


@tool
def main(commands: list, runs: int = 10, warmup: int = 1, cwd: str = ".", timeout_sec: int = 60):
    resource.setrlimit(resource.RLIMIT_CPU, (timeout_sec * 10, resource.getrlimit(resource.RLIMIT_CPU)[1]))
    runs = max(2, runs)
    for c in commands:
        for _ in range(warmup):
            once(c, cwd, timeout_sec)
    taken: dict[str, list] = {c: [] for c in commands}
    for _ in range(runs):
        for c in commands:
            taken[c].append(once(c, cwd, timeout_sec))
    rows = []
    for c, t in taken.items():
        wall = sorted(x[0] for x in t)
        q = statistics.quantiles(wall, n=4)
        rows.append({"command": c, "median_ms": round(statistics.median(wall), 2), "iqr_ms": round(q[2] - q[0], 2), "min_ms": round(wall[0], 2), "max_ms": round(wall[-1], 2),
                     "cpu_ms": round(statistics.median(x[1] for x in t), 2), "peak_mib": round(max(x[2] for x in t) / 1024, 1)})
    rows.sort(key=lambda r: r["median_ms"])
    out: dict = {"runs": runs, "timings": rows}
    if len(rows) > 1:
        a, b = rows[0], rows[1]
        out["fastest"] = a["command"]
        out["times_faster"] = round(b["median_ms"] / a["median_ms"], 2) if a["median_ms"] else None
        out["clear_of_noise"] = b["median_ms"] - a["median_ms"] > max(a["iqr_ms"], b["iqr_ms"])
    return out
