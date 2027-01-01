#!/usr/bin/env python3
"""gdb batch backtrace."""
from __future__ import annotations

import re
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tail, tool  # noqa: E402


@tool
def main(command: list, cwd: str = ".", stdin: str = "", frames: int = 15, timeout_sec: int = 60):
    exe = shutil.which(str(command[0]), path=None) or str((Path(cwd) / command[0]).resolve())
    if not Path(exe).is_file():
        raise Fail(f"no such program: {command[0]}")
    with tempfile.NamedTemporaryFile("w", suffix=".in") as feed:
        feed.write(stdin)
        feed.flush()
        script = ["set pagination off", "set confirm off", "set debuginfod enabled off", "set print frame-arguments all", "set style enabled off",
                  f"run < {feed.name}", "echo \\n@@bt\\n", f"bt {frames}", "echo @@locals\\n", "info locals", "echo @@insn\\n", "x/i $pc", "echo @@regs\\n", "info registers"]
        p = run(["gdb", "-q", "-nx", "-batch", *[w for s in script for w in ("-ex", s)], "--args", exe, *map(str, command[1:])], cwd=cwd, timeout=timeout_sec, ok=None)
    before, _, after = p.stdout.partition("@@bt\n")
    died = re.search(r"Program (?:received|terminated with) signal (\w+), (.+?)\.", p.stdout)
    exited = re.search(r"exited (?:with code (\d+)|normally)", before)
    if not died:
        return {"crashed": False, "exit": int(exited[1], 8) if exited and exited[1] else 0 if exited else None, "output": tail(before, 3000)} | ({} if exited else {"log": tail(p.stderr, 1500)})
    part = lambda a, b: after.partition(f"@@{a}\n")[2].partition(f"@@{b}\n")[0] if a else after.partition(f"@@{b}\n")[0]
    bt = [re.sub(r"^#\d+\s+", "", l) for l in part("", "locals").splitlines() if l.startswith("#")]
    return {"crashed": True, "signal": died[1], "meaning": died[2], "backtrace": bt, "locals": part("locals", "insn").strip()[:2000], "instruction": part("insn", "regs").strip(),
            "registers": {m[1]: m[2] for m in re.finditer(r"^(\w+)\s+(0x[0-9a-f]+)", after.partition("@@regs\n")[2], re.M)}}
