#!/usr/bin/env python3
"""ELF summary from binutils."""
from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, human, run, tool  # noqa: E402


@tool
def main(path: str, symbol: str = "", largest: int = 15):
    target = Path(path)
    if not target.is_file():
        raise Fail(f"no such file: {path}")
    with target.open("rb") as f:
        if f.read(4) != b"\x7fELF":
            raise Fail(f"{path} is not an ELF file")
    text = run(["readelf", "-hlSdW", "--", str(target)]).stdout
    grab = lambda pattern: (m[1].strip() if (m := re.search(pattern, text)) else None)
    needed = re.findall(r"\(NEEDED\).*\[(.+?)\]", text)
    sections = {m[1]: int(m[2], 16) for m in re.finditer(r"^\s*\[\s*\d+\] (\.\S+)\s+\S+\s+[0-9a-f]+ [0-9a-f]+ ([0-9a-f]+)", text, re.M)}
    syms = run(["nm", "-C", "-S", "--size-sort", "-r", "--", str(target)], ok=None).stdout.splitlines()
    dyn = run(["nm", "-DC", "--", str(target)], ok=None).stdout
    stack = re.search(r"GNU_STACK.*?\s(R?W?E?)\s+0x", text)
    kind = grab(r"Type:\s+(\S+)")
    bind_now = "BIND_NOW" in text or re.search(r"FLAGS.*NOW", text) is not None
    rows = []
    for line in syms:
        parts = line.split(maxsplit=3)
        if len(parts) == 4:
            rows.append({"name": parts[3][:200], "bytes": int(parts[1], 16), "type": parts[2]})
    out = {"type": kind, "machine": grab(r"Machine:\s+(.+)"), "interpreter": grab(r"interpreter: (.+?)\]"), "size": human(target.stat().st_size),
           "needed": needed, "runpath": grab(r"\((?:RUNPATH|RPATH)\).*\[(.*?)\]"), "sections": {k: v for k, v in sorted(sections.items(), key=lambda kv: -kv[1])[:12]},
           "stripped": not syms, "debug_info": ".debug_info" in sections,
           "hardening": {"pie": kind == "DYN" and "interpreter" in text, "nx": bool(stack) and "E" not in stack[1], "relro": "full" if "GNU_RELRO" in text and bind_now else "partial" if "GNU_RELRO" in text else "none",
                         "canary": "__stack_chk_fail" in dyn, "fortify": bool(re.search(r"__\w+_chk\b", dyn.replace("__stack_chk_fail", "")))},
           "largest": rows[:largest]}
    if symbol:
        every = run(["nm", "-C", "--", str(target)], ok=None).stdout + dyn
        out["matches"] = [l.strip()[:200] for l in dict.fromkeys(every.splitlines()) if symbol in l][:50]
    return out
