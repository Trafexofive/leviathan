#!/usr/bin/env python3
"""A diff within a character budget."""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


@tool
def main(path: str = ".", base: str = "", head: str = "", staged: bool = False, files: list = (), context: int = 3, max_chars: int = 30000):
    revs = [r for r in (base, head) if r]
    if any(r.startswith("-") for r in revs):
        raise Fail("base and head have to be revisions")
    what = ["--cached"] if staged else revs or ["HEAD"]
    top = run(["git", "-C", path, "rev-parse", "--show-toplevel"]).stdout.strip()
    git = ["git", "-C", top if not files else path, "-c", "core.quotepath=off", "diff", "--no-color", "--no-ext-diff"]
    stat = run([*git, "--numstat", "-z", "--no-renames", *what, "--", *files]).stdout.split("\0")
    rows = []
    for line in filter(None, stat):
        add, rem, name = line.split("\t", 2)
        rows.append({"file": name, "added": None if add == "-" else int(add), "removed": None if rem == "-" else int(rem)})
    shown, left_out, spent = [], [], 0
    for r in sorted(rows, key=lambda r: (r["added"] or 0) + (r["removed"] or 0)):
        text = run(["git", "-C", top, "-c", "core.quotepath=off", "diff", "--no-color", "--no-ext-diff", "--no-renames", f"-U{context}", *what, "--", f":(top){r['file']}"]).stdout
        if spent + len(text) > max_chars:
            left_out.append(r["file"])
            continue
        spent += len(text)
        shown.append(text)
    return {"summary": {"files": len(rows), "added": sum(r["added"] or 0 for r in rows), "removed": sum(r["removed"] or 0 for r in rows)},
            "files": rows, "diff": "".join(shown), "left_out": left_out}
