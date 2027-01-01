#!/usr/bin/env python3
"""Snapshots of the working tree, kept under refs/leviathan/checkpoints.

Everything goes through an index of its own, so the branch, the staged changes
and the stash stay exactly as they are.
"""
from __future__ import annotations

import os
import tempfile
import time
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, head, run, tool  # noqa: E402

REFS = "refs/leviathan/checkpoints/"
KEEP = 50


class Repo:
    def __init__(self, path: str):
        self.root = run(["git", "-C", path, "rev-parse", "--show-toplevel"]).stdout.strip()

    def git(self, *a: str, index: str | None = None, **kw) -> str:
        who = {"GIT_AUTHOR_NAME": "leviathan", "GIT_AUTHOR_EMAIL": "checkpoint@localhost", "GIT_COMMITTER_NAME": "leviathan", "GIT_COMMITTER_EMAIL": "checkpoint@localhost"}
        return run(["git", *a], cwd=self.root, env={**who, **({"GIT_INDEX_FILE": index} if index else {})}, **kw).stdout

    def tree(self, index: str) -> str:
        """The working tree as it is, ignored files left out."""
        real = Path(self.root, self.git("rev-parse", "--git-path", "index").strip())
        if real.exists():
            Path(index).write_bytes(real.read_bytes())  # keeps stat data, so add stays fast
        self.git("add", "-A", index=index)
        return self.git("write-tree", index=index).strip()

    def all(self) -> list[dict]:
        out = self.git("for-each-ref", "--sort=-refname", "--format=%(refname)%00%(tree)%00%(creatordate:iso-strict)%00%(subject)", REFS)
        return [dict(zip(("id", "tree", "at", "note"), line.removeprefix(REFS).split("\0"))) for line in out.splitlines()]

    def save(self, note: str, index: str) -> tuple[dict, bool]:
        tree, known = self.tree(index), self.all()
        if known and known[0]["tree"] == tree:
            return known[0], False
        parent = run(["git", "rev-parse", "-q", "--verify", "HEAD"], cwd=self.root, ok=None).stdout.split()
        commit = self.git("commit-tree", tree, *(["-p", parent[0]] if parent else []), "-m", note or "checkpoint").strip()
        name = time.strftime("%Y%m%d-%H%M%S-") + f"{time.time_ns() // 1000 % 1000000:06d}"
        self.git("update-ref", REFS + name, commit)
        for old in known[KEEP - 1:]:
            self.git("update-ref", "-d", REFS + old["id"])
        return self.all()[0], True

    def find(self, id: str) -> dict:
        known = self.all()
        if not known:
            raise Fail("no checkpoint yet; op save makes one")
        hits = known[:1] if id in ("", "last") else [c for c in known if c["id"].startswith(id)]
        if len(hits) != 1:
            raise Fail(f"{len(hits)} checkpoints match {id}", known=[c["id"] for c in known[:10]])
        return hits[0]


@tool
def main(op: str = "save", id: str = "", note: str = "", files: list = (), path: str = ".", max_chars: int = 12000):
    repo = Repo(path)
    with tempfile.TemporaryDirectory() as tmp:
        index = os.path.join(tmp, "index")
        if op == "list":
            return {"checkpoints": [{k: c[k] for k in ("id", "at", "note")} for c in repo.all()]}
        if op == "save":
            c, new = repo.save(note, index)
            return {"id": c["id"], "new": new, "note": c["note"]}
        if op not in ("diff", "restore"):
            raise Fail(f"no op {op}; known: save, list, diff, restore")
        target = repo.find(id)
        now = repo.tree(index)
        only = ["--", *files] if files else []
        names = repo.git("diff-tree", "-r", "-z", "--no-renames", "--name-status", now, target["tree"], *only).split("\0")
        back = dict(zip(names[1::2], names[::2]))  # what going back does to each file
        if op == "diff":
            text = repo.git("diff-tree", "-r", "-p", "--no-renames", target["tree"], now, *only)
            return {"id": target["id"], "changed_since": sorted(back), "diff": head(text, max_chars)}
        undo, _ = repo.save(f"before restoring {target['id']}", index)
        write = [f for f, s in back.items() if s != "D"]
        drop = [f for f, s in back.items() if s == "D"]
        repo.git("read-tree", target["tree"], index=index)
        if write:
            repo.git("checkout-index", "-f", "-z", "--stdin", index=index, stdin="\0".join(write) + "\0")
        for f in drop:
            Path(repo.root, f).unlink(missing_ok=True)
        return {"id": target["id"], "restored": sorted(write), "removed": sorted(drop), "undo": f"restore {undo['id']}"}
