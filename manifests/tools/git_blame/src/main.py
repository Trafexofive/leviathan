#!/usr/bin/env python3
"""Blame grouped by commit."""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


@tool
def main(file: str, start_line: int = 1, end_line: int = 0, rev: str = "", repo: str = "."):
    if rev.startswith("-"):
        raise Fail("rev has to be a revision")
    span = f"{start_line},{end_line or ''}"
    raw = run(["git", "-C", repo, "blame", "-w", "-M", "--porcelain", "-L", span, *([rev] if rev else []), "--", file]).stdout
    info: dict[str, dict] = {}
    runs: list[dict] = []
    current, number = "", 0
    for line in raw.splitlines():
        if line.startswith("\t"):
            if runs and runs[-1]["commit"] == current[:10] and runs[-1]["to"] == number - 1:
                runs[-1]["to"] = number
                runs[-1]["text"] += "\n" + line[1:]
            else:
                runs.append({"commit": current[:10], "from": number, "to": number, "text": line[1:]})
            continue
        word, _, rest = line.partition(" ")
        if len(word) == 40:
            current, number = word, int(rest.split()[1])
            info.setdefault(current[:10], {})
        elif word in ("author", "summary", "author-time"):
            info[current[:10]][word] = rest
    for r in runs:
        who = info[r["commit"]]
        r.update(author=who.get("author"), subject=who.get("summary"), time=int(who.get("author-time", 0)))
    return {"file": file, "runs": runs}
