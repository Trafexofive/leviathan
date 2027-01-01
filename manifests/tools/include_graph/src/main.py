#!/usr/bin/env python3
"""The include graph of a tree."""
from __future__ import annotations

import os
import re
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


EXT = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp"}
SKIP = {".git", "build", "node_modules", "third_party", ".cache"}
INC = re.compile(r'^\s*#\s*include\s*(["<])([^">]+)[">]', re.M)


@tool
def main(path: str = ".", file: str = "", limit: int = 40):
    root = Path(path).resolve()
    files: list[Path] = []
    for at, dirs, names in os.walk(root):
        dirs[:] = [d for d in dirs if d not in SKIP]
        files += [Path(at) / n for n in names if Path(n).suffix in EXT]
    rel = {str(f.relative_to(root)): f for f in files}
    by_name = defaultdict(list)
    for r in rel:
        by_name[os.path.basename(r)].append(r)
    out: dict[str, set] = {r: set() for r in rel}
    back: dict[str, set] = defaultdict(set)
    for r, f in rel.items():
        for _, name in INC.findall(f.read_text(errors="replace")):
            near = os.path.normpath(os.path.join(os.path.dirname(r), name))
            tail = [c for c in by_name[os.path.basename(name)] if c == name or c.endswith("/" + name) or name.endswith("/" + c)]
            target = near if near in rel else name if name in rel else tail[0] if len(tail) == 1 else None
            if target:
                out[r].add(target)
                back[target].add(r)

    def reach(start: str) -> set:
        seen, todo = set(), [start]
        while todo:
            for n in back[todo.pop()]:
                if n not in seen:
                    seen.add(n)
                    todo.append(n)
        return seen

    unit = lambda s: [r for r in s if Path(r).suffix in (".c", ".cc", ".cpp", ".cxx")]
    if file:
        hits = [r for r in rel if r == os.path.normpath(file) or r.endswith("/" + file)]
        if len(hits) != 1:
            raise Fail(f"{file} matches {len(hits)} files" + (f": {', '.join(hits[:8])}" if hits else f" under {root}"))
        up = reach(hits[0])
        return {"file": hits[0], "includes": sorted(out[hits[0]]), "included_by": sorted(back[hits[0]])[:limit], "rebuilds": sorted(unit(up))[:limit], "rebuild_count": len(unit(up)), "reached_from": len(up)}
    heavy = sorted(((len(unit(reach(r))), r) for r in rel if Path(r).suffix not in (".c", ".cc", ".cpp", ".cxx")), reverse=True)
    cycles, state, stack = [], {}, []

    def visit(n: str) -> None:
        state[n] = 1
        stack.append(n)
        for m in sorted(out[n]):
            if state.get(m) == 1:
                cycles.append(stack[stack.index(m):] + [m])
            elif m not in state:
                visit(m)
        stack.pop()
        state[n] = 2

    sys.setrecursionlimit(10000)
    for n in rel:
        if n not in state:
            visit(n)
    return {"files": len(rel), "edges": sum(map(len, out.values())), "heaviest": [{"header": r, "rebuilds": n} for n, r in heavy[:limit] if n], "cycles": cycles[:10]}
