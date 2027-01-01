"""How the ssh tools connect."""
from __future__ import annotations

import os
import tempfile
from pathlib import Path

from modkit import Fail, tail


def ssh(host: str, port: int = 0, config: str = "") -> list[str]:
    """BatchMode, so it never waits for a password, and one shared connection per host."""
    if not host or host.startswith("-") or any(c.isspace() for c in host):
        raise Fail("host has to be a name from your ssh config or user@host")
    sock = Path(os.environ.get("XDG_RUNTIME_DIR") or tempfile.gettempdir()) / "leviathan-ssh-%C"
    return ["ssh", *(["-F", config] if config else []), *(["-p", str(port)] if port else []), "-o", "BatchMode=yes", "-o", "ConnectTimeout=8",
            "-o", "ControlMaster=auto", "-o", f"ControlPath={sock}", "-o", "ControlPersist=60", host]


def reached(p, host: str):
    if p.returncode == 255:
        raise Fail(f"cannot reach {host}: {tail(p.stderr, 500)}")
    return p
