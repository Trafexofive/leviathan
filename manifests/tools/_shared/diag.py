"""GCC, Clang and linker output as rows, errors first."""
from __future__ import annotations

import re

DIAG = re.compile(r"^(?P<file>[^\s:][^:\n]*):(?P<line>\d+):(?:(?P<col>\d+):)? (?P<level>fatal error|error|warning): (?P<text>.*?)(?: \[(?P<flag>-W[^\]]+)\])?$", re.M)
LINK = re.compile(r"undefined reference to [`'](.+?)'|multiple definition of [`'](.+?)'|cannot find (-l\S+)")


def diagnostics(text: str) -> list[dict]:
    seen, rows = set(), []
    for m in DIAG.finditer(text):
        key = m["file"], m["line"], m["text"]
        if key not in seen:
            seen.add(key)
            rows.append({k: (int(v) if k in ("line", "col") else v) for k, v in m.groupdict().items() if v})
    for m in LINK.finditer(text):
        if m[0] not in seen:
            seen.add(m[0])
            rows.append({"level": "link error", "text": m[0]})
    return sorted(rows, key=lambda r: r["level"] == "warning")
