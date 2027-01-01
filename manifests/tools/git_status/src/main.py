#!/usr/bin/env python3
"""Working tree state from git status --porcelain=v2."""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import run, tool  # noqa: E402


IN_PROGRESS = {"MERGE_HEAD": "merge", "rebase-merge": "rebase", "rebase-apply": "rebase", "CHERRY_PICK_HEAD": "cherry-pick", "REVERT_HEAD": "revert", "BISECT_LOG": "bisect"}


@tool
def main(path: str = ".", max_files: int = 100):
    raw = run(["git", "-C", path, "status", "--porcelain=v2", "--branch", "--show-stash", "-z"]).stdout
    out: dict = {"branch": None, "commit": None, "upstream": None, "ahead": 0, "behind": 0, "stashes": 0}
    groups: dict[str, list] = {"conflicted": [], "staged": [], "unstaged": [], "untracked": []}
    fields = iter(raw.split("\0"))
    for f in fields:
        if f.startswith("# branch.head "):
            out["branch"] = f[14:]
        elif f.startswith("# branch.oid "):
            out["commit"] = f[13:25]
        elif f.startswith("# branch.upstream "):
            out["upstream"] = f[18:]
        elif f.startswith("# branch.ab "):
            a, b = f[12:].split()
            out["ahead"], out["behind"] = int(a), -int(b)
        elif f.startswith("# stash "):
            out["stashes"] = int(f[8:])
        elif f.startswith("? "):
            groups["untracked"].append(f[2:])
        elif f[:2] in ("1 ", "2 ", "u "):
            kind, xy = f[0], f[2:4]
            name = f.split(" ", {"1": 8, "2": 9, "u": 10}[kind])[-1]
            if kind == "2":
                name = f"{next(fields)} -> {name}"
            if kind == "u":
                groups["conflicted"].append(name)
                continue
            if xy[0] != ".":
                groups["staged"].append(f"{xy[0]} {name}")
            if xy[1] != ".":
                groups["unstaged"].append(f"{xy[1]} {name}")
    gitdir = Path(run(["git", "-C", path, "rev-parse", "--absolute-git-dir"]).stdout.strip())
    out["in_progress"] = next((v for k, v in IN_PROGRESS.items() if (gitdir / k).exists()), None)
    out["clean"] = not any(groups.values())
    for k, v in groups.items():
        out[k] = v[:max_files]
        if len(v) > max_files:
            out[f"{k}_total"] = len(v)
    return out
