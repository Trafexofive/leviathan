#!/usr/bin/env python3
"""Filtered compiler assembly."""
from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


@tool
def main(code: str = "", file: str = "", lang: str = "c", function: str = "", compiler: str = "gcc", flags: list = ("-O2",), intel: bool = True):
    if bool(code) == bool(file):
        raise Fail("pass code or file, one of them")
    with tempfile.TemporaryDirectory(prefix="asm-") as tmp:
        src = Path(file).resolve() if file else Path(tmp) / ("snippet.c" if lang == "c" else "snippet.cpp")
        if code:
            src.write_text(code + "\n")
        cxx = src.suffix in (".cpp", ".cc", ".cxx")
        cc = {"gcc": "g++", "clang": "clang++"}[compiler] if cxx else compiler
        text = run([cc, "-S", "-o", "-", "-fno-asynchronous-unwind-tables", *(["-masm=intel"] if intel else []), *map(str, flags), str(src)], cwd=str(src.parent)).stdout
    if cxx:
        text = run(["c++filt"], stdin=text).stdout
    used = set(re.findall(r"\.L\w+", "\n".join(l for l in text.splitlines() if l.startswith("\t") and not l.startswith("\t."))))
    found: dict[str, list[str]] = {}
    name = None
    for line in text.splitlines():
        if m := re.match(r"^([^\s.#][^#]*):", line):
            name = m[1].strip()
            found[name] = []
        elif name and (m := re.match(r"^(\.L\w+):", line)):
            if m[1] in used:
                found[name].append(m[1] + ":")
        elif name and re.match(r"^\t[a-z]", line):
            found[name].append("  " + re.sub(r"\s+", " ", line.split("#")[0]).strip())
        elif name and re.match(r"^\t\.size", line):
            name = None
    hits = [{"function": n, "instructions": sum(not i.endswith(":") for i in body), "asm": "\n".join(body)} for n, body in found.items() if body and function in n]
    if not hits:
        raise Fail(f"no function matching {function!r}; there are: {', '.join(n for n, b in found.items() if b) or 'none'}")
    return {"compiler": cc, "flags": list(flags), "functions": hits}
