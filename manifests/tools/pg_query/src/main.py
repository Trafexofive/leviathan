#!/usr/bin/env python3
"""PostgreSQL through psql, read-only by default."""
from __future__ import annotations

import csv
import io
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402


TABLES = """select n.nspname as schema, c.relname as name, pg_size_pretty(pg_total_relation_size(c.oid)) as size, c.reltuples::bigint as estimated_rows,
 (select string_agg(a.attname || ' ' || format_type(a.atttypid, a.atttypmod) || case when a.attnotnull then ' not null' else '' end, ', ' order by a.attnum) from pg_attribute a where a.attrelid = c.oid and a.attnum > 0 and not a.attisdropped) as columns,
 (select string_agg(pg_get_indexdef(i.indexrelid), '; ') from pg_index i where i.indrelid = c.oid) as indexes
 from pg_class c join pg_namespace n on n.oid = c.relnamespace where c.relkind in ('r','p','v','m') and n.nspname not in ('pg_catalog','information_schema') and n.nspname not like 'pg_toast%' order by pg_total_relation_size(c.oid) desc"""


@tool
def main(sql: str = "", service: str = "", plan: bool = False, analyze: bool = False, limit: int = 100, timeout_ms: int = 15000, write: bool = False):
    text = (sql or TABLES).strip().rstrip(";")
    if text.startswith("\\"):
        raise Fail("psql commands are not allowed here, only SQL")
    reads = re.match(r"(?is)(select|with|values|table|show)\b", text) is not None
    if plan:
        text = f"explain (format json{', analyze, buffers' if analyze else ''}) {text}"
    elif reads and not write and not text.lower().startswith("show"):
        text = f"select * from ({text}) q limit {limit + 1}"
    guard = f"-c statement_timeout={timeout_ms}" + ("" if write else " -c default_transaction_read_only=on")
    env = {"PGCONNECT_TIMEOUT": "5", "PGAPPNAME": "leviathan", "PGOPTIONS": guard, **({"PGSERVICE": service} if service else {})}
    # -X: no psqlrc. -w: never wait for a password nobody can type. -c: SQL only, psql runs no backslash command in it.
    steps = ["begin" if write else "begin read only", text, "commit" if write else "rollback"]
    p = run(["psql", "-X", "-w", "-q", "--csv", "-v", "ON_ERROR_STOP=1", *[w for s in steps for w in ("-c", s)]], env=env, timeout=timeout_ms / 1000 + 10)
    csv.field_size_limit(1 << 24)
    rows = list(csv.reader(io.StringIO(p.stdout)))
    if plan:
        tree = json.loads(rows[1][0])[0]
        scans: list = []

        def walk(n: dict, depth: int = 0) -> list[str]:
            took = f", {n['Actual Total Time']}ms, {n['Actual Rows']} rows" if "Actual Total Time" in n else ""
            if n["Node Type"] == "Seq Scan":
                scans.append(n.get("Relation Name"))
            line = "  " * depth + f"{n['Node Type']}{' on ' + n['Relation Name'] if 'Relation Name' in n else ''}{' using ' + n['Index Name'] if 'Index Name' in n else ''} (cost {n['Total Cost']}, est {n['Plan Rows']} rows{took})"
            return [line, *(x for c in n.get("Plans", []) for x in walk(c, depth + 1))]

        return {"plan": walk(tree["Plan"]), "sequential_scans": scans, "execution_ms": tree.get("Execution Time")}
    if not sql:
        return {"tables": [dict(zip(rows[0], r)) for r in rows[1:limit + 1]] if rows else []}
    return {"columns": rows[0] if rows else [], "rows": rows[1:limit + 1], "more": len(rows) - 1 > limit}
