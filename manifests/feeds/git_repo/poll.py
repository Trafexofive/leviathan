#!/usr/bin/env python3
"""The repository the agent stands in."""
import json
import subprocess


def git(*a):
    p = subprocess.run(["git", *a], capture_output=True, text=True, timeout=10)
    return p.stdout.rstrip("\n") if p.returncode == 0 else None


status = git("status", "--porcelain=v2", "--branch")
if status is None:
    print(json.dumps({"repository": "none here"}))
else:
    lines = status.splitlines()
    head = {l.split(" ", 2)[1]: l.split(" ", 2)[2] for l in lines if l.startswith("# ")}
    files = [l.split(" ", 8 if l[0] == "1" else 1)[-1] for l in lines if not l.startswith("#")]
    out = {"branch": head.get("branch.head"), "changed": f"{len(files)} files" + (": " + ", ".join(f.split("\t")[0] for f in files[:8]) if files else "")}
    if "branch.ab" in head:
        out["upstream"] = f"{head.get('branch.upstream')} {head['branch.ab']}"
    out["last_commits"] = (git("log", "-3", "--format=%h %ar: %s") or "none").replace("\n", " | ")
    print(json.dumps(out))
