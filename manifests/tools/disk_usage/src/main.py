#!/usr/bin/env python3
"""du, with a budget."""
from __future__ import annotations

import heapq
import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, human, tool  # noqa: E402


CACHES = {"node_modules", "target", "build", "__pycache__", ".venv", "venv", ".cache", "dist", ".pytest_cache", ".mypy_cache", ".gradle"}


@tool
def main(path: str = ".", depth: int = 2, limit: int = 20, max_seconds: int = 20):
    root = Path(path).resolve()
    if not root.is_dir():
        raise Fail(f"no such directory: {path}")
    device, stop, cut = root.stat().st_dev, time.monotonic() + max_seconds, False
    dirs: dict[str, int] = {}
    caches: dict[str, int] = {}
    files: list[tuple[int, str]] = []
    seen: set = set()
    todo = [(str(root), 0, (), None)]
    while todo:
        at, level, above, cache = todo.pop()
        if time.monotonic() > stop:
            cut = True
            break
        here = (*above, at) if level <= depth else above
        try:
            entries = list(os.scandir(at))
        except OSError:
            continue
        for e in entries:
            try:
                s = e.stat(follow_symlinks=False)
            except OSError:
                continue
            if e.is_dir(follow_symlinks=False):
                if s.st_dev == device:
                    todo.append((e.path, level + 1, here, cache or (e.path if e.name in CACHES else None)))
                continue
            if s.st_nlink > 1:
                if s.st_ino in seen:
                    continue
                seen.add(s.st_ino)
            used = s.st_blocks * 512
            for d in here:
                dirs[d] = dirs.get(d, 0) + used
            if cache:
                caches[cache] = caches.get(cache, 0) + used
            heapq.heappush(files, (used, e.path)) if len(files) < limit else heapq.heappushpop(files, (used, e.path))
    fs = shutil.disk_usage(root)
    top = lambda d, n: [{"path": os.path.relpath(k, root), "size": human(v)} for k, v in sorted(d.items(), key=lambda kv: -kv[1])[:n]]
    return {"root": str(root), "total": human(dirs.get(str(root), 0)), "filesystem": {"size": human(fs.total), "free": human(fs.free), "used_percent": round(100 * fs.used / (fs.used + fs.free), 1)},
            "directories": top({k: v for k, v in dirs.items() if k != str(root)}, limit), "files": [{"path": os.path.relpath(p, root), "size": human(s)} for s, p in sorted(files, reverse=True)],
            "rebuildable": {"total": human(sum(caches.values())), "biggest": top(caches, 8)}, "incomplete": cut}
