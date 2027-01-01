#!/usr/bin/env python3
"""A linter that needs no packages."""
from __future__ import annotations

import ast
import builtins
import os
import symtable
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


SKIP = {".git", "__pycache__", "node_modules", ".venv", "venv", "build", "dist"}
KNOWN = set(dir(builtins)) | {"__file__", "__name__", "__doc__", "__package__", "__spec__", "__path__", "__class__", "__annotations__", "__module__", "__qualname__"}


def check(name: str, text: str) -> list[dict]:
    row = lambda line, kind, what: {"file": name, "line": line, "kind": kind, "text": what}
    try:
        tree = ast.parse(text, name)
        table = symtable.symtable(text, name, "exec")
    except SyntaxError as e:
        return [row(e.lineno or 0, "syntax", e.msg)]
    found: list[dict] = []
    used = {n.id for n in ast.walk(tree) if isinstance(n, ast.Name) and not isinstance(n.ctx, ast.Store)}
    strings = " ".join(n.value for n in ast.walk(tree) if isinstance(n, ast.Constant) and isinstance(n.value, str) and len(n.value) < 200)
    star = any(isinstance(n, ast.ImportFrom) and any(a.name == "*" for a in n.names) for n in ast.walk(tree))
    line_of: dict[str, int] = {}
    for n in ast.walk(tree):
        if isinstance(n, ast.Name):
            line_of.setdefault(n.id, n.lineno)
        elif isinstance(n, (ast.Import, ast.ImportFrom)) and not (isinstance(n, ast.ImportFrom) and n.module == "__future__") and os.path.basename(name) != "__init__.py":
            for a in n.names:
                bound = (a.asname or a.name).split(".")[0]
                if bound != "*" and bound not in used and a.asname != a.name and bound not in strings.split():
                    found.append(row(n.lineno, "unused import", a.asname or a.name))
        elif isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef)):
            for d in [*n.args.defaults, *filter(None, n.args.kw_defaults)]:
                if isinstance(d, (ast.List, ast.Dict, ast.Set)):
                    found.append(row(d.lineno, "mutable default", n.name))
        elif isinstance(n, ast.ExceptHandler) and n.type is None:
            found.append(row(n.lineno, "bare except", "catches KeyboardInterrupt and SystemExit too"))
    top = {s.get_name() for s in table.get_symbols() if s.is_assigned() or s.is_imported() or s.is_namespace()}
    declared: set[str] = set()

    def walk(t) -> None:
        for s in t.get_symbols():
            if s.is_declared_global():
                declared.add(s.get_name())
        for c in t.get_children():
            walk(c)

    def look(t) -> None:
        for s in t.get_symbols():
            n = s.get_name()
            if s.is_referenced() and s.is_global() and n not in top | declared | KNOWN and not star:
                found.append(row(line_of.get(n, t.get_lineno()), "undefined name", n))
            if t.get_type() == "function" and s.is_local() and s.is_assigned() and not s.is_referenced() and not s.is_parameter() and not s.is_imported() and not s.is_namespace() and n not in used and not n.startswith("_"):
                found.append(row(line_of.get(n, t.get_lineno()), "unused variable", f"{n} in {t.get_name()}"))
        for c in t.get_children():
            look(c)

    walk(table)
    look(table)
    for s in table.get_symbols():
        n = s.get_name()
        if s.is_referenced() and not (s.is_assigned() or s.is_imported() or s.is_namespace()) and n not in declared | KNOWN and not star:
            found.append(row(line_of.get(n, 0), "undefined name", n))
    unique = {(f["line"], f["kind"], f["text"]): f for f in found}
    return sorted(unique.values(), key=lambda f: f["line"])


@tool
def main(path: str = ".", max_findings: int = 80):
    root = Path(path)
    if root.is_file():
        files = [root]
    elif root.is_dir():
        files = []
        for at, dirs, names in os.walk(root):
            dirs[:] = [d for d in dirs if d not in SKIP]
            files += [Path(at) / n for n in names if n.endswith(".py")]
    else:
        raise Fail(f"no such path: {path}")
    rows = [r for f in sorted(files) for r in check(str(f), f.read_text(errors="replace"))]
    kinds: dict[str, int] = {}
    for r in rows:
        kinds[r["kind"]] = kinds.get(r["kind"], 0) + 1
    rows.sort(key=lambda r: r["kind"] not in ("syntax", "undefined name"))
    return {"files": len(files), "kinds": kinds, "findings": rows[:max_findings], "more": max(0, len(rows) - max_findings)}
