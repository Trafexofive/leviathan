#!/usr/bin/env python3
"""Run tests, report failures."""
from __future__ import annotations

import json
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from diag import diagnostics  # noqa: E402
from modkit import Fail, run, tail, tool  # noqa: E402


def detect(root: Path, select: str) -> tuple[str, list[str]]:
    if (root / "go.mod").exists():
        return "go", ["go", "test", "-json", *(["-run", select] if select else []), "./..."]
    if (root / "Cargo.toml").exists():
        return "cargo", ["cargo", "test", *([select] if select else [])]
    for d in (root / "build", root):
        if (d / "CTestTestfile.cmake").exists():
            return "ctest", ["ctest", "--test-dir", str(d.resolve()), "--output-on-failure", *(["-R", select] if select else [])]
    if any((root / f).exists() for f in ("pytest.ini", "conftest.py", "tests", "pyproject.toml", "setup.cfg")) and (
            any(root.glob("test_*.py")) or any(root.glob("tests/**/test_*.py")) or (root / "conftest.py").exists()) or any(root.glob("test_*.py")):
        return "pytest", ["python3", "-m", "pytest", "-q", "--tb=short", "--no-header", "-p", "no:cacheprovider", *(["-k", select] if select else [])]
    mk = root / "Makefile"
    if mk.exists() and re.search(r"^test\s*:", mk.read_text(errors="replace"), re.M):
        return "make", ["make", select or "test"]
    raise Fail(f"no test runner found in {root}; pass command")


def failures(system: str, text: str) -> tuple[list[dict], dict]:
    bad: list[dict] = []
    counts: dict = {}
    if system == "go":
        logs: dict = {}
        for line in text.splitlines():
            try:
                e = json.loads(line)
            except ValueError:
                continue
            key = (e.get("Package"), e.get("Test"))
            if e["Action"] == "output":
                logs.setdefault(key, []).append(e["Output"])
            elif key[1] and e["Action"] in ("pass", "fail", "skip"):
                counts[e["Action"]] = counts.get(e["Action"], 0) + 1
                if e["Action"] == "fail":
                    bad.append({"test": f"{key[0]}.{key[1]}", "why": tail("".join(logs.get(key, [])), 1200)})
        return bad, counts
    if system == "pytest":
        for m in re.finditer(r"^_{3,} (.+?) _{3,}\n(.*?)(?=^_{3,} |^={3,} |\Z)", text, re.M | re.S):
            bad.append({"test": m[1], "why": tail(m[2], 1200)})
        for m in re.finditer(r"(\d+) (passed|failed|error|errors|skipped|xfailed)", text.splitlines()[-1] if text.strip() else ""):
            counts[m[2].rstrip("s") if m[2] == "errors" else m[2]] = int(m[1])
    elif system == "ctest":
        bad = [{"test": m[1], "why": m[2]} for m in re.finditer(r"^\s*\d+ - (\S+) \((\w[^)]*)\)", text, re.M)]
        if m := re.search(r"(\d+) tests? failed out of (\d+)", text):
            counts = {"failed": int(m[1]), "total": int(m[2])}
    elif system == "cargo":
        bad = [{"test": m[1], "why": tail(m[2], 1200)} for m in re.finditer(r"^---- (\S+) stdout ----\n(.*?)(?=^----|^failures:)", text, re.M | re.S)]
        for m in re.finditer(r"(\d+) (passed|failed|ignored)", text):
            counts[m[2]] = counts.get(m[2], 0) + int(m[1])
    return bad, counts


@tool
def main(path: str = ".", select: str = "", command: list = (), timeout_sec: int = 540):
    root = Path(path)
    system, argv = ("command", [str(w) for w in command]) if command else detect(root, select)
    start = time.monotonic()
    p = run(argv, cwd=path, timeout=timeout_sec, ok=None)
    text = p.stdout + ("\n" + p.stderr if p.stderr else "")
    bad, counts = failures(system, text.strip())
    out = {"passed": p.returncode == 0, "runner": system, "command": argv, "seconds": round(time.monotonic() - start, 1), "counts": counts, "failures": bad[:25]}
    if p.returncode and not bad:
        out["diagnostics"] = diagnostics(text)[:20]
        out["log"] = tail(text, 3000)
    return out
