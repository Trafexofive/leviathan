#!/usr/bin/env python3
"""Remote files with a safe write."""
from __future__ import annotations

import hashlib
import shlex
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tail, tool  # noqa: E402
from sshkit import reached, ssh  # noqa: E402


WRITE = """set -e
f={path}; d=$(dirname -- "$f"); t=$(mktemp -- "$d/.leviathan.XXXXXX"); trap 'rm -f -- "$t"' EXIT
cat > "$t"
[ "$(sha256sum < "$t" | cut -c1-64)" = {want} ] || {{ echo "the copy did not arrive whole" >&2; exit 9; }}
if [ -e "$f" ]; then
  [ -z {expect} ] || [ "$(sha256sum < "$f" | cut -c1-64)" = {expect} ] || {{ echo "the file changed since it was read" >&2; exit 8; }}
  chmod --reference="$f" -- "$t"; else chmod 644 -- "$t"; fi
mv -f -- "$t" "$f"; trap - EXIT"""


@tool
def main(host: str, path: str, op: str = "read", content: str = "", old: str = "", new: str = "", expect: str = "", port: int = 0, config: str = "", max_bytes: int = 200000):
    to = ssh(host, port, config)
    q = shlex.quote(path)

    def far(script: str, stdin: str = ""):
        p = reached(run([*to, f"bash -c {shlex.quote(script)}"], stdin=stdin, ok=None), host)
        if p.returncode:
            raise Fail(tail(p.stderr, 600) or f"exit {p.returncode}")
        return p.stdout

    digest = lambda t: hashlib.sha256(t.encode()).hexdigest()
    if op == "list":
        rows = far(f"find {q} -maxdepth 1 -mindepth 1 -printf '%y\\t%s\\t%m\\t%u\\t%TY-%Tm-%TdT%TH:%TM\\t%f\\n' | sort -t$'\\t' -k6")
        return {"path": path, "entries": [dict(zip(("type", "bytes", "mode", "owner", "changed", "name"), r.split("\t", 5))) for r in rows.splitlines()][:500]}
    if op in ("read", "edit"):
        size, sha = far(f"stat -Lc %s -- {q}; sha256sum < {q} | cut -c1-64").split()
        if op == "edit" and int(size) > 4 << 20:
            raise Fail(f"{path} is {size} bytes, too big to edit this way")
        text = far(f"cat -- {q}" if op == "edit" else f"head -c {max_bytes} -- {q}")
        if op == "read":
            return {"path": path, "bytes": int(size), "sha256": sha, "text": text, "cut": int(size) > max_bytes}
        if not old or text.count(old) != 1:
            raise Fail(f"old occurs {text.count(old) if old else 0} times in {path}; it has to occur once")
        content, expect = text.replace(old, new), sha
    far(WRITE.format(path=q, want=digest(content), expect=shlex.quote(expect)), stdin=content)
    return {"path": path, "written": len(content.encode()), "sha256": digest(content)}
