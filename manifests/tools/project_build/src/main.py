#!/usr/bin/env python3
"""Build and parse the errors."""
from __future__ import annotations

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from diag import diagnostics  # noqa: E402
from modkit import Fail, run, tail, tool  # noqa: E402


def detect(root: Path, target: str, jobs: int) -> tuple[str, list[str]]:
    t = [target] if target else []
    if (root / "build.ninja").exists():
        return "ninja", ["ninja", f"-j{jobs}", *t]
    if any((root / m).exists() for m in ("Makefile", "makefile", "GNUmakefile")):
        return "make", ["make", f"-j{jobs}", *t]
    for d in ("build", "cmake-build-debug", "out"):
        if (root / d / "CMakeCache.txt").exists():
            return "cmake", ["cmake", "--build", d, f"-j{jobs}", *(["--target", target] if target else [])]
    if (root / "CMakeLists.txt").exists():
        raise Fail("CMake project that is not configured yet: run cmake -B build first")
    if (root / "meson.build").exists():
        return "meson", ["meson", "compile", "-C", "build", *t]
    if (root / "Cargo.toml").exists():
        return "cargo", ["cargo", "build", "--message-format=short", f"-j{jobs}", *t]
    if (root / "go.mod").exists():
        return "go", ["go", "build", *(t or ["./..."])]
    if (root / "package.json").exists():
        return "npm", ["npm", "run", "--silent", target or "build"]
    raise Fail(f"no build system found in {root}; pass command")


@tool
def main(path: str = ".", target: str = "", command: list = (), jobs: int = 0, max_diagnostics: int = 40, timeout_sec: int = 540):
    root = Path(path)
    if not root.is_dir():
        raise Fail(f"no such directory: {path}")
    if target.startswith("-"):
        raise Fail("target has to be a name")
    jobs = jobs or max(1, (os.cpu_count() or 2) // 2)
    system, argv = ("command", [str(w) for w in command]) if command else detect(root, target, jobs)
    start = time.monotonic()
    p = run(argv, cwd=path, timeout=timeout_sec, ok=None)
    rows = diagnostics(p.stdout + "\n" + p.stderr)
    errors = sum(r["level"] != "warning" for r in rows)
    out = {"built": p.returncode == 0, "system": system, "command": argv, "seconds": round(time.monotonic() - start, 1),
           "errors": errors, "warnings": len(rows) - errors, "diagnostics": rows[:max_diagnostics]}
    if p.returncode and not errors:
        out["log"] = tail(p.stdout + "\n" + p.stderr, 3000)
    return out
