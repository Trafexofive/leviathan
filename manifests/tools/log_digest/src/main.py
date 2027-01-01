#!/usr/bin/env python3
"""A long log in a page: each kind of line once, with how often and when."""
from __future__ import annotations

import glob
import gzip
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402

TIME = re.compile(r"\[?\b(?:\d{4}-\d\d-\d\d[T ])?\d\d:\d\d:\d\d(?:[.,]\d+)?(?:Z|[+-]\d\d:?\d\d)?\]?|^\w{3} [ \d]\d \d\d:\d\d:\d\d|^\[\s*\d+\.\d+\]")
PARTS = [(re.compile(p), r) for p, r in (
    (r"\x1b\[[\d;]*m", ""), (r"\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f-]{22}\b", "<uuid>"), (r"https?://\S+", "<url>"), (r"\b\d+\.\d+\.\d+\.\d+(?::\d+)?\b", "<ip>"),
    (r"\b0x[0-9a-fA-F]+\b", "<hex>"), (r"\b(?=[0-9a-f]*\d)[0-9a-f]{7,}\b", "<hash>"), (r"(?<![\w.])(?:/[\w.@+-]+){2,}", "<path>"), (r"\"[^\"]{1,200}\"|'[^']{1,200}'", "<text>"), (r"(?<![A-Za-z])[-+]?\d+(?:\.\d+)?", "<n>"))]
LEVELS = [("fatal", r"(?i)\b(fatal|panic|emerg|crit(ical)?|segfault|out of memory|oom)\b"), ("error", r"(?i)\b(error|err|exception|failed|failure|traceback)\b|^E[/ ]|\bundefined reference\b"), ("warning", r"(?i)\bwarn(ing)?\b|^W[/ ]")]
FOLLOWS = re.compile(r"^(\s+at |\s+\.\.\. \d+ more|Caused by: |\s{2,}File \"|\t)")


NAMED = re.compile(r"^[\w.$]+(Exception|Error)(:|$)")  # the exception under the line that reports it


def level(line: str) -> str:
    if re.match(r"\s*(PASS|ok|✓)\b|\s*✓", line):
        return "other"  # a passing test that is about errors
    return next((name for name, rule in LEVELS if re.search(rule, line)), "other")


@tool
def main(path: str, only: str = "", match: str = "", top: int = 25, max_mb: int = 64):
    files = sorted(glob.glob(os.path.expanduser(path)), key=os.path.getmtime)
    if not files:
        raise Fail(f"no such file: {path}")
    kinds: dict[str, dict] = {}
    count = {"fatal": 0, "error": 0, "warning": 0, "other": 0}
    want = re.compile(match, re.I) if match else None
    total, left, last = 0, max_mb << 20, None
    for f in files:
        with (gzip.open(f, "rt", errors="replace") if f.endswith(".gz") else open(f, errors="replace")) as fh:
            for n, raw in enumerate(fh, 1):
                left -= len(raw)
                if left < 0:
                    break
                line = raw.rstrip()
                if not line:
                    continue
                total += 1
                if last is not None and (FOLLOWS.match(line) or (last["level"] != "other" and NAMED.match(line))):  # a stack trace belongs to the line it explains
                    if len(last["trace"]) < 12 and last["count"] == 1:
                        last["trace"].append(line.strip()[:200])
                    continue
                last = None
                when = TIME.search(line)
                shape = TIME.sub("", line, 1)
                for rule, put in PARTS:
                    shape = rule.sub(put, shape)
                shape = " ".join(shape.split())[:300]
                lv = level(shape)
                count[lv] += 1
                if (only and lv != only) or (want and not want.search(line)):
                    continue
                k = kinds.setdefault(shape, {"level": lv, "count": 0, "example": PARTS[0][0].sub("", line)[:400], "first": f"{os.path.basename(f)}:{n}", "trace": []})
                k["count"] += 1
                k["last"] = f"{os.path.basename(f)}:{n}"
                if when:
                    k.setdefault("from", when[0].strip("[]"))
                    k["to"] = when[0].strip("[]")
                last = k
    order = ["fatal", "error", "warning", "other"]
    rows = sorted(kinds.values(), key=lambda k: (order.index(k["level"]), -k["count"]))
    for r in rows:
        if r["count"] == 1:
            r.pop("last"), r.pop("to", None)
        if not r["trace"]:
            r.pop("trace")
    return {"files": [os.path.basename(f) for f in files][:20], "lines": total, "levels": count, "kinds": len(rows), "shown": rows[:top], **({"cut": f"stopped after {max_mb} MB"} if left < 0 else {})}
