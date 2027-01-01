#!/usr/bin/env python3
"""man, in pieces."""
from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, head, run, tool  # noqa: E402


@tool
def main(page: str, section: str = "", heading: str = "", option: str = "", grep: str = "", max_chars: int = 8000):
    if page.startswith("-") or section.startswith("-"):
        raise Fail("page has to be a name")
    text = run(["man", "-P", "cat", *([section] if section else []), page], env={"MANWIDTH": "100", "MANROFFOPT": "-c"}).stdout
    text = re.sub(r".\x08", "", text)
    lines = text.splitlines()
    marks = [i for i, l in enumerate(lines) if re.match(r"^[A-Z][A-Z0-9 ,/()-]+$", l)]
    names = [lines[i].strip() for i in marks]
    if heading:
        want = heading.upper()
        i = next((k for k, n in enumerate(names) if n == want), next((k for k, n in enumerate(names) if want in n), None))
        if i is None:
            raise Fail(f"no heading {heading}; there are: {', '.join(names)}")
        body = "\n".join(lines[marks[i]:marks[i + 1] if i + 1 < len(marks) else None])
        return {"page": page, "heading": names[i], "text": head(body, max_chars)}
    if option:
        for i, l in enumerate(lines):
            if l.lstrip().startswith("-") and re.search(rf"(?<![\w-]){re.escape(option)}(?![\w-])", l[:90]):
                depth = len(l) - len(l.lstrip())
                end = next((j for j in range(i + 1, len(lines)) if lines[j].strip() and len(lines[j]) - len(lines[j].lstrip()) <= depth), len(lines))
                return {"page": page, "option": option, "text": head("\n".join(lines[i:end]).rstrip(), max_chars)}
        raise Fail(f"{page} documents no option {option}")
    if grep:
        hits = [i for i, l in enumerate(lines) if grep.lower() in l.lower()]
        keep = sorted({j for i in hits for j in range(max(0, i - 2), min(len(lines), i + 4))})
        return {"page": page, "matches": len(hits), "text": head("\n".join(lines[j] for j in keep), max_chars)}
    return {"page": page, "headings": names, "lines": len(lines), "text": head("\n".join(lines[:40]), 2500)}
