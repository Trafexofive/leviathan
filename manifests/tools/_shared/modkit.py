"""What every script tool here needs: params in, one JSON object out.

    from modkit import Fail, run, tool

    @tool
    def main(path: str = ".", limit: int = 50): ...

The function's own defaults and types are the contract: the runtime neither
fills in defaults from input_schema nor checks types, so this does. A trailing
underscore keeps a parameter off a Python name: run_ is "run" to the model.
"""
from __future__ import annotations

import inspect
import json
import os
import subprocess
import sys
import typing
from pathlib import Path


class Fail(Exception):
    """An answer the model should read, not a crash. Extra fields go along."""

    def __init__(self, message: str, **fields):
        super().__init__(message)
        self.fields = fields


def _params() -> dict:
    raw = ""
    if len(sys.argv) > 1:
        arg = sys.argv[1]
        raw = Path(arg).read_text() if os.path.isfile(arg) else arg
    raw = raw or sys.stdin.read()
    value = json.loads(raw or "{}")
    if not isinstance(value, dict):
        raise Fail("params have to be one JSON object")
    return value


def _coerce(name: str, value, want):
    """Models send "5" for 5 and "a" for ["a"]. Accept both."""
    if want is bool:
        if isinstance(value, str) and value.lower() in ("true", "false"):
            return value.lower() == "true"
        if not isinstance(value, bool):
            raise Fail(f"{name} has to be true or false")
    elif want in (int, float):
        try:
            return want(value)
        except (TypeError, ValueError):
            raise Fail(f"{name} has to be a number, got {value!r}") from None
    elif want is list:
        return value if isinstance(value, list) else [value]
    elif want is str and not isinstance(value, str):
        return json.dumps(value)
    return value


def tool(fn):
    if fn.__module__ != "__main__":
        return fn
    args = {n.rstrip("_"): p for n, p in inspect.signature(fn).parameters.items()}
    hints = typing.get_type_hints(fn)
    try:
        given = {k: v for k, v in _params().items() if v is not None}
        unknown = sorted(set(given) - set(args))
        if unknown:
            raise Fail(f"unknown parameter {', '.join(unknown)}; known: {', '.join(args)}")
        absent = [n for n, p in args.items() if p.default is p.empty and n not in given]
        if absent:
            raise Fail(f"missing {', '.join(absent)}")
        out = fn(**{args[k].name: _coerce(k, v, hints.get(args[k].name)) for k, v in given.items()})
        out = {"success": True, **(out or {})}
    except Fail as e:
        out = {"success": False, "error": str(e), **e.fields}
    except json.JSONDecodeError as e:
        out = {"success": False, "error": f"params are not valid JSON: {e}"}
    except (OSError, subprocess.SubprocessError, UnicodeError) as e:
        out = {"success": False, "error": f"{type(e).__name__}: {e}"}
    print(json.dumps(out, ensure_ascii=False, default=str))
    sys.exit(0)


def run(argv: list[str], *, cwd: str | None = None, timeout: float = 60, stdin: str | None = None,
        ok: tuple[int, ...] | None = (0,), env: dict | None = None) -> subprocess.CompletedProcess:
    """Run without a shell. ok=None accepts any exit code."""
    clean = {**os.environ, "LC_ALL": "C.UTF-8", "NO_COLOR": "1", "TERM": "dumb", "GIT_PAGER": "cat", "PAGER": "cat", **(env or {})}
    for k in ("FORCE_COLOR", "CLICOLOR_FORCE"):  # the runtime asks tools for color; parsing wants none
        clean.pop(k, None)
    try:
        p = subprocess.run(argv, cwd=cwd, input=stdin if stdin is not None else "", capture_output=True,
                           text=True, errors="replace", timeout=timeout, env=clean)
    except FileNotFoundError:
        if cwd and not os.path.isdir(cwd):
            raise Fail(f"no such directory: {cwd}") from None
        raise Fail(f"{argv[0]} is not installed here") from None
    except subprocess.TimeoutExpired:
        raise Fail(f"{argv[0]} did not finish in {timeout:g}s") from None
    if ok is not None and p.returncode not in ok:
        raise Fail(tail(p.stderr or p.stdout, 1500) or f"{argv[0]} exited {p.returncode}")
    return p


def tail(text: str, chars: int = 4000) -> str:
    text = text.strip()
    return text if len(text) <= chars else "…" + text[-chars:]


def head(text: str, chars: int = 4000) -> str:
    return text if len(text) <= chars else text[:chars] + f"\n… {len(text) - chars} more characters"


def human(n: float) -> str:
    for unit in ("B", "KiB", "MiB", "GiB"):
        if abs(n) < 1024:
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024
    return f"{n:.1f} TiB"
