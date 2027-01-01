#!/usr/bin/env python3
"""The words of a PDF, Word, EPUB or HTML file, or only the pages that matter."""
from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, head, run, tool  # noqa: E402

PANDOC = {".docx": "docx", ".odt": "odt", ".epub": "epub", ".html": "html", ".htm": "html", ".rtf": "rtf", ".tex": "latex", ".ipynb": "ipynb", ".rst": "rst", ".org": "org"}


@tool
def main(path: str, pages: str = "", find: str = "", max_chars: int = 20000):
    f = Path(path).expanduser()
    if not f.is_file():
        raise Fail(f"no such file: {path}")
    if f.suffix.lower() == ".pdf":
        parts = run(["pdftotext", "-layout", "-enc", "UTF-8", str(f), "-"], timeout=120).stdout.split("\f")[:-1]
        if not "".join(parts).strip():
            raise Fail(f"{f.name} has {len(parts)} pages and no text in them: it is a scan")
        unit = "page"
    elif kind := PANDOC.get(f.suffix.lower()):
        text = run(["pandoc", "-f", kind, "-t", "gfm-raw_html", "--wrap=none", str(f)], timeout=120).stdout
        parts, unit = [p for p in re.split(r"(?m)^(?=#{1,2} )", text) if p.strip()], "section"
    else:
        raise Fail(f"cannot read {f.suffix or f.name}; known: .pdf {' '.join(PANDOC)}")
    chosen = list(range(len(parts)))
    if pages:
        m = re.fullmatch(r"(\d+)(?:-(\d*))?", pages)
        if not m:
            raise Fail("pages looks like 3 or 3-7 or 12-")
        chosen = chosen[int(m[1]) - 1:int(m[1]) if "-" not in pages else int(m[2] or len(parts))]
    if find:
        words = [w.lower() for w in find.split()]
        score = {i: sum(parts[i].lower().count(w) for w in words) for i in chosen if all(w in parts[i].lower() for w in words)}
        if not score:
            raise Fail(f"no {unit} has all of: {find}", **{unit + "s": len(parts)})
        chosen = sorted(sorted(score, key=lambda i: -score[i])[:5])
    text = "\n\n".join(f"[{unit} {i + 1}]\n{re.sub(r'[ ]{3,}', '   ', parts[i]).strip()}" for i in chosen)
    return {"file": f.name, unit + "s": len(parts), "shown": [i + 1 for i in chosen][:50], "text": head(text, max_chars)}
