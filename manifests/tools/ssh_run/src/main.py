#!/usr/bin/env python3
"""A remote command."""
from __future__ import annotations

import shlex
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import run, tail, tool  # noqa: E402
from sshkit import reached, ssh  # noqa: E402


@tool
def main(host: str, command: str, cwd: str = "", stdin: str = "", port: int = 0, config: str = "", timeout_sec: int = 120):
    script = (f"cd {shlex.quote(cwd)} || exit 1\n" if cwd else "") + command
    p = reached(run([*ssh(host, port, config), f"bash -c {shlex.quote(script)}"], stdin=stdin, timeout=timeout_sec, ok=None), host)
    return {"host": host, "exit": p.returncode, "out": tail(p.stdout, 60000), "err": tail(p.stderr, 8000)}
