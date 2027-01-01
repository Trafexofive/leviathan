#!/usr/bin/env python3
"""Compile, and optionally run under ASan and UBSan."""
from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from diag import diagnostics  # noqa: E402
from modkit import Fail, run, tail, tool  # noqa: E402


@tool
def main(code: str = "", file: str = "", lang: str = "c", std: str = "", compiler: str = "gcc", flags: list = (), run_: bool = False, stdin: str = "", args: list = ()):
    if bool(code) == bool(file):
        raise Fail("pass code or file, one of them")
    with tempfile.TemporaryDirectory(prefix="c_check-") as tmp:
        src = Path(file).resolve() if file else Path(tmp) / ("snippet.c" if lang == "c" else "snippet.cpp")
        if code:
            src.write_text(code if code.endswith("\n") else code + "\n")
        elif not src.is_file():
            raise Fail(f"no such file: {file}")
        cxx = src.suffix in (".cpp", ".cc", ".cxx", ".hpp", ".C")
        cc = {"gcc": "g++", "clang": "clang++"}[compiler] if cxx else compiler
        exe = Path(tmp) / "a.out"
        mode = ["-g", "-O1", "-fno-omit-frame-pointer", "-fsanitize=address,undefined", "-o", str(exe)] if run_ else ["-fsyntax-only"]
        libs = [f for f in flags if str(f).startswith("-l")]
        rest = [str(f) for f in flags if f not in libs]
        c = run([cc, "-Wall", "-Wextra", *([f"-std={std}"] if std else []), *mode, *rest, str(src), *libs], cwd=str(src.parent), ok=None)
        rows = diagnostics(c.stderr.replace(tmp + "/", ""))
        out: dict = {"compiled": c.returncode == 0, "compiler": cc, "diagnostics": rows}
        if c.returncode and not rows:
            out["log"] = tail(c.stderr, 2000)
        if run_ and c.returncode == 0:
            p = run([str(exe), *map(str, args)], cwd=tmp, stdin=stdin, timeout=20, ok=None, env={"UBSAN_OPTIONS": "print_stacktrace=1"})
            problem = re.search(r"ERROR: \w+Sanitizer: (.+)|runtime error: (.+)", p.stderr)
            out["run"] = {"exit": p.returncode, "stdout": tail(p.stdout, 8000), "stderr": tail(p.stderr.replace(tmp + "/", ""), 4000),
                          "sanitizer": (problem[1] or problem[2]) if problem else None}
        return out
