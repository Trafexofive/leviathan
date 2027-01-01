#!/usr/bin/env python3
"""What was being worked on."""
import heapq
import json
import os
import time

SKIP = {".git", "node_modules", "build", "target", "dist", ".venv", "venv", "__pycache__", ".cache"}
now, found, seen = time.time(), [], 0
for at, dirs, names in os.walk("."):
    dirs[:] = [d for d in dirs if d not in SKIP]
    for n in names:
        seen += 1
        path = os.path.join(at, n)
        try:
            found.append((os.lstat(path).st_mtime, path[2:]))
        except OSError:
            pass
    if seen > 50000:
        break
ago = lambda t: f"{int((now - t) / 60)}m" if now - t < 7200 else f"{int((now - t) / 3600)}h"
new = [f"{p} ({ago(t)} ago)" for t, p in heapq.nlargest(10, found) if now - t < 86400]
print(json.dumps({"changed_today": ", ".join(new) or "nothing in the last day"}))
