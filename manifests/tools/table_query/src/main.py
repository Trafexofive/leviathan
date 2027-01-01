#!/usr/bin/env python3
"""CSV and JSON lines through SQLite."""
from __future__ import annotations

import csv
import json
import re
import sqlite3
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


def read(path: Path) -> tuple[list[str], list[list]]:
    text = path.read_text(errors="replace")
    if path.suffix in (".jsonl", ".ndjson", ".json"):
        items = json.loads(text) if text.lstrip().startswith("[") else [json.loads(l) for l in text.splitlines() if l.strip()]
        names = list(dict.fromkeys(k for i in items for k in i))
        flat = lambda v: json.dumps(v) if isinstance(v, (dict, list)) else v
        return names, [[flat(i.get(n)) for n in names] for i in items]
    sep = "\t" if path.suffix == ".tsv" else csv.Sniffer().sniff(text[:8192], ",;|\t").delimiter if text.strip() else ","
    rows = list(csv.reader(text.splitlines(), delimiter=sep))
    if not rows:
        raise Fail(f"{path} is empty")
    width = len(rows[0])
    return rows[0], [(r + [None] * width)[:width] for r in rows[1:]]


def number(v):
    if isinstance(v, str):
        if re.fullmatch(r"-?(0|[1-9]\d{0,17})", v):
            return int(v)
        if re.fullmatch(r"-?\d+\.\d+(e-?\d+)?", v, re.I):
            return float(v)
        return v if v != "" else None
    return v


@tool
def main(files: list, sql: str = "", limit: int = 100):
    con = sqlite3.connect(":memory:")
    seen = []
    for f in files:
        names, rows = read(Path(f))
        table = re.sub(r"\W", "_", Path(f).stem)
        names = [re.sub(r"\W+", "_", n.strip()) or f"c{i}" for i, n in enumerate(names)]
        for i, n in enumerate(names):
            if n in names[:i]:
                names[i] = f"{n}_{i}"
        rows = [[number(v) for v in r] for r in rows]
        con.execute(f'create table "{table}" ({", ".join(chr(34) + n + chr(34) for n in names)})')
        con.executemany(f'insert into "{table}" values ({", ".join("?" * len(names))})', rows)
        kinds = [next((type(r[i]).__name__ for r in rows if r[i] is not None), "empty") for i in range(len(names))]
        seen.append({"table": table, "rows": len(rows), "columns": [f"{n} {k}" for n, k in zip(names, kinds)], "first": rows[:3]})
    if not sql:
        return {"tables": seen}
    try:
        cur = con.execute(sql)
    except sqlite3.Error as e:
        raise Fail(f"{e}", tables=[{"table": t["table"], "columns": t["columns"]} for t in seen]) from None
    rows = cur.fetchmany(limit + 1)
    return {"columns": [d[0] for d in cur.description or []], "rows": rows[:limit], "more": len(rows) > limit}
