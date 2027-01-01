#!/usr/bin/env python3
"""Turn one pile of changes into commits that each do one thing.

Hunks are named by their content, so the names hold while earlier commits move
the lines. Commits are built in an index of their own: whatever is staged for
other files stays staged.
"""
from __future__ import annotations

import hashlib
import os
import re
import tempfile
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


def name(*parts: str) -> str:
    return hashlib.sha1("\0".join(parts).encode("utf-8", "replace")).hexdigest()[:8]


def hunks(root: str, base: str) -> list[dict]:
    out, taken = [], set()

    def add(h: dict, *key: str):
        h["id"], n = name(*key), 1
        while h["id"] in taken:  # the same change twice in one file
            h["id"], n = name(*key, str(n)), n + 1
        taken.add(h["id"])
        out.append(h)

    text = run(["git", "-c", "core.quotePath=false", "diff", "--no-renames", "--binary", "--no-ext-diff", "--src-prefix=a/", "--dst-prefix=b/", base], cwd=root).stdout
    for part in re.split(r"(?m)^(?=diff --git )", text)[1:]:
        file = re.match(r"diff --git a/(.*) b/\1\n", part)[1]
        pieces = re.split(r"(?m)^(?=@@ -)", part)
        top = pieces[0]
        whole = len(pieces) < 2 or re.search(r"(?m)^(new file|deleted file|old mode)", top)
        for body in [part] if whole else pieces[1:]:
            lines = body.splitlines()
            plus, minus = [l for l in lines if l[:1] == "+" and l[:3] != "+++"], [l for l in lines if l[:1] == "-" and l[:3] != "---"]
            kind = re.search(r"(?m)^(new|deleted) file", top)
            add({"file": file, "added": len(plus), "removed": len(minus), "at": "whole file, " + kind[1] if kind else "whole file" if whole else re.sub(r"^@@ -\S+ (\+\S+) @@", r"\1", lines[0]),
                 "shows": "\n".join((minus + plus)[:6])[:400], "patch": part if whole else top + body}, file, *minus, *plus, "whole" if whole else "")
    for file in run(["git", "ls-files", "-z", "--others", "--exclude-standard"], cwd=root).stdout.split("\0")[:-1]:
        data = Path(root, file).read_bytes() if not os.path.islink(os.path.join(root, file)) else b""
        add({"file": file, "added": data.count(b"\n"), "removed": 0, "at": "whole file, untracked", "shows": data[:300].decode("utf-8", "replace"), "patch": None}, "new", file, data.decode("utf-8", "replace"))
    return out


@tool
def main(op: str = "hunks", commits: list = (), message: str = "", hunks_: list = (), path: str = ".", verify: bool = True):
    root = run(["git", "-C", path, "rev-parse", "--show-toplevel"]).stdout.strip()
    base = "HEAD" if run(["git", "rev-parse", "-q", "--verify", "HEAD"], cwd=root, ok=None).returncode == 0 else run(["git", "hash-object", "-t", "tree", "/dev/null"], cwd=root).stdout.strip()
    have = hunks(root, base)
    if op == "hunks":
        return {"count": len(have), "hunks": [{k: v for k, v in h.items() if k != "patch"} for h in have]}
    if op != "commit":
        raise Fail(f"no op {op}; known: hunks, commit")
    plan = [dict(c) for c in commits] or [{"message": message, "hunks": list(hunks_)}]
    ids = {h["id"]: h for h in have}
    used: list[str] = []
    for c in plan:
        want = []
        for h in c.get("hunks") or []:  # a file name stands for all of its hunks
            want += [x["id"] for x in have if x["file"] == h] or [h]
        if not c.get("message") or not want:
            raise Fail("each commit needs a message and hunks")
        for h in want:
            if h not in ids:
                raise Fail(f"no hunk {h}; ask for op hunks again", known=sorted(ids))
            if h in used:
                raise Fail(f"hunk {h} is in two commits")
            used.append(h)
        c["want"] = want
    made = []
    with tempfile.TemporaryDirectory() as tmp:
        index = {"GIT_INDEX_FILE": os.path.join(tmp, "index")}
        run(["git", "read-tree", base], cwd=root, env=index)
        for c in plan:
            part = [ids[h] for h in c["want"]]
            by_file: dict[str, list[dict]] = {}
            for h in part:
                by_file.setdefault(h["file"], []).append(h)
            for file, hs in by_file.items():
                if hs[0]["patch"] is None:
                    run(["git", "update-index", "--add", "--", file], cwd=root, env=index)
                    continue
                top, *_ = re.split(r"(?m)^(?=@@ -)", hs[0]["patch"])
                patch = hs[0]["patch"] if hs[0]["at"].startswith("whole") else top + "".join(h["patch"][len(top):] for h in hs)
                p = run(["git", "apply", "--cached", "--recount", "--whitespace=nowarn", "-"], cwd=root, env=index, stdin=patch, ok=None)
                if p.returncode:
                    raise Fail(f"{file} does not apply on its own: {p.stderr.strip()[-400:]}", made=made)
            p = run(["git", "commit", "-q", *([] if verify else ["--no-verify"]), "-F", "-"], cwd=root, env=index, stdin=c["message"], ok=None, timeout=300)
            if p.returncode:
                raise Fail("git commit refused: " + (p.stderr or p.stdout).strip()[-800:], made=made)
            run(["git", "reset", "-q", "--", *by_file], cwd=root, ok=None)  # the real index learns what was committed
            made.append({"commit": run(["git", "rev-parse", "--short", "HEAD"], cwd=root).stdout.strip(), "message": c["message"].splitlines()[0], "files": sorted(by_file)})
    left = [h["id"] + " " + h["file"] for h in hunks(root, "HEAD")]
    return {"made": made, "left": left}
