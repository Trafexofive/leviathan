#!/usr/bin/env python3
"""Commit history as data."""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


@tool
def main(path: str = ".", file: str = "", range_: str = "", author: str = "", message: str = "", changed_code: str = "",
         since: str = "", limit: int = 20, files: bool = True):
    if range_.startswith("-"):
        raise Fail("range has to be a revision range")
    cmd = ["git", "-C", path, "log", f"-n{limit + 1}", "--date=iso-strict", "--format=%x1e%h%x1f%an%x1f%ad%x1f%s%x1f%b%x1d"]
    if files:
        cmd.append("--numstat")
    for flag, value in (("--author=", author), ("--grep=", message), ("-S", changed_code), ("--since=", since)):
        if value:
            cmd.append(flag + value)
    if range_:
        cmd.append(range_)
    cmd.append("--")
    if file:
        cmd.append(file)
    commits = []
    for block in run(cmd).stdout.split("\x1e")[1:]:
        meta, _, stat = block.partition("\x1d")
        h, who, when, subject, body = meta.split("\x1f")
        c = {"commit": h, "author": who, "date": when, "subject": subject}
        if body.strip():
            c["body"] = body.strip()[:600]
        if files:
            c["files"] = ["+{} -{} {}".format(*line.split("\t", 2)) for line in stat.strip().splitlines()][:40]
        commits.append(c)
    return {"commits": commits[:limit], "more": len(commits) > limit}
