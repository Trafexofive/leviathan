#!/usr/bin/env python3
"""SQLite through the standard library."""
from __future__ import annotations

import sqlite3
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


def cell(v):
    if isinstance(v, bytes):
        return f"<{len(v)} bytes>"
    return v[:2000] + "…" if isinstance(v, str) and len(v) > 2000 else v


@tool
def main(db: str, sql: str = "", params: list = (), plan: bool = False, limit: int = 100, write: bool = False):
    if not Path(db).is_file():
        raise Fail(f"no such database: {db}")
    con = sqlite3.connect(Path(db).resolve().as_uri() + ("?mode=rw" if write else "?mode=ro"), uri=True, timeout=5)
    try:
        if not sql:
            quote = lambda n: '"' + n.replace('"', '""') + '"'
            tables = []
            for name, kind in con.execute("select name, type from sqlite_master where type in ('table','view') and name not like 'sqlite_%' order by name").fetchall():
                cols = [f"{c[1]} {c[2]}{' not null' if c[3] else ''}{' pk' if c[5] else ''}" for c in con.execute(f"pragma table_info({quote(name)})")]
                keys = [f"{f[3]} -> {f[2]}.{f[4]}" for f in con.execute(f"pragma foreign_key_list({quote(name)})")]
                idx = [f"{i[1]}{' unique' if i[2] else ''}({', '.join(str(c[2]) for c in con.execute(f'pragma index_info({quote(i[1])})'))})" for i in con.execute(f"pragma index_list({quote(name)})").fetchall()]
                tables.append({"name": name, "kind": kind, "rows": con.execute(f"select count(*) from {quote(name)}").fetchone()[0], "columns": cols, "foreign_keys": keys, "indexes": idx})
            return {"tables": tables}
        out: dict = {}
        if plan:
            out["plan"] = [r[3] for r in con.execute("explain query plan " + sql, params)]
        cur = con.execute(sql, params)
        rows = cur.fetchmany(limit + 1)
        con.commit()
        out |= {"columns": [d[0] for d in cur.description or []], "rows": [[cell(v) for v in r] for r in rows[:limit]], "more": len(rows) > limit}
        if write:
            out["changed"] = max(cur.rowcount, 0)
        return out
    except sqlite3.Error as e:
        raise Fail(f"{type(e).__name__}: {e}" + ("; pass write true to change data" if "readonly" in str(e) else "")) from None
    finally:
        con.close()
