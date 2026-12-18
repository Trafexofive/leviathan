#!/usr/bin/env python3
"""Offline context / Savant integration smoke test.

No API calls, no keys, no build. Verifies the installed (or repo) LEVIATHAN
binary and repository sources/manifests for the claims made in the README:
  - SubQ provider resolves and lists subq-savant-1.4 as 4M context
  - `--dry-run` validates default + contextmax (trim/compaction off) manifests
  - provider source enforces Savant parameter rules and captures usage/cache
    fields and handles retryable HTTP errors
  - context_pin / context_unpin protocol fixtures exist
  - context_discover manifest-mode CLI returns valid JSON offline
  - discovery tool unit tests pass

Usage: python3 evals/context_smoke.py [--binary PATH]
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
FAILURES: list[str] = []


def check(ok: bool, label: str, detail: str = "") -> None:
    print(f"{'ok  ' if ok else 'FAIL'}  {label}" + (f" — {detail}" if detail else ""))
    if not ok:
        FAILURES.append(label)


def run(cmd: list[str], *, cwd: Path | None = None, stdin: str | None = None, timeout: int = 30) -> tuple[int, str, str]:
    try:
        proc = subprocess.run(
            cmd, cwd=str(cwd) if cwd else None, input=stdin,
            capture_output=True, text=True, timeout=timeout,
        )
        return proc.returncode, proc.stdout, proc.stderr
    except (OSError, subprocess.TimeoutExpired) as exc:
        return 127, "", str(exc)


def find_binary(explicit: str | None) -> Path | None:
    candidates: list[Path] = []
    if explicit:
        candidates.append(Path(explicit))
    env = os.environ.get("LEVIATHAN_BIN")
    if env:
        candidates.append(Path(env))
    candidates.append(Path.home() / ".local" / "bin" / "leviathan")
    candidates.append(REPO_ROOT / "leviathan")
    for c in candidates:
        if c.exists() and os.access(c, os.X_OK):
            return c
    return None


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--binary", help="Path to leviathan binary (default: installed or repo)")
    args = p.parse_args()
    print("LEVIATHAN OFFLINE CONTEXT / SAVANT SMOKE (no network, no keys)")

    bin_path = find_binary(args.binary)
    check(bin_path is not None, "leviathan binary found", str(bin_path) if bin_path else "not found")
    if bin_path:
        rc, out, err = run([str(bin_path), "version"], cwd=REPO_ROOT)
        check(rc == 0 and "leviathan v" in out, "binary version responds", (out.splitlines() or [""])[0])

        rc, out, err = run([str(bin_path), "list", "--models", "subq"], cwd=REPO_ROOT)
        model_line = next((l for l in out.splitlines() if "subq-savant-1.4 " in l or l.strip().startswith("subq-savant-1.4 ")), "")
        check(rc == 0 and "subq-savant-1.4" in out, "subq provider lists subq-savant-1.4")
        check("4M ctx" in model_line, "subq-savant-1.4 advertised as 4M context", model_line.strip())

        rc, out, err = run(
            [str(bin_path), "--provider", "subq", "--model", "subq-savant-1.4",
             "--dry-run", "run", "-p", "context smoke dry run"],
            cwd=REPO_ROOT,
        )
        check(rc == 0 and "Provider resolved" in out and "Configuration valid" in out,
              "--dry-run validates subq provider config", f"exit={rc}")

        manifest = REPO_ROOT / "evals" / "contextmax-agent" / "agent.yml"
        rc, out, err = run(
            [str(bin_path), "--manifest", str(manifest), "--dry-run", "run", "-p", "contextmax dry run"],
            cwd=REPO_ROOT,
        )
        check(rc == 0 and "Configuration valid" in out,
              "--dry-run validates contextmax manifest (trim/compaction off)", f"exit={rc}")

    # Manifest checks
    default_yml = (REPO_ROOT / "manifests" / "agents" / "default" / "agent.yml").read_text(encoding="utf-8")
    check("provider: subq" in default_yml and "model: subq-savant-1.4" in default_yml,
          "default agent manifest uses subq/subq-savant-1.4")
    cm_yml = (REPO_ROOT / "evals" / "contextmax-agent" / "agent.yml").read_text(encoding="utf-8")
    check(re.search(r"trim:\s*\n\s*enabled:\s*false", cm_yml) is not None,
          "contextmax manifest disables trim")
    check(re.search(r"compaction:\s*\n\s*enabled:\s*false", cm_yml) is not None,
          "contextmax manifest disables compaction")

    # Provider source checks (static; no compile needed)
    src = (REPO_ROOT / "src" / "providers" / "generic_openai.cpp").read_text(encoding="utf-8")
    hpp = (REPO_ROOT / "src" / "providers" / "generic_openai.hpp").read_text(encoding="utf-8")
    check('config_.name == "subq"' in src and 'body["temperature"] = 1.0' in src,
          "Savant temperature=1.0 enforced in request body")
    check("subqConfig()" in hpp and "https://api.subq.ai/v1" in hpp and "SUBQ_API_KEY" in hpp,
          "SubQ provider preset uses api.subq.ai/v1 + SUBQ_API_KEY")
    check('supportsTopK' in hpp and "SubQ rejects top_k" in hpp,
          "SubQ preset disables top_k")
    check('"stream_options"' in src and '"include_usage"' in src and 'config_.name == "subq"' in src,
          "streaming requests include usage for subq")
    check('"cached_tokens"' in src, "cached_tokens parsed from usage")
    check('httpCode == 429' in src and ("waitMs" in src or "waitSec" in src), "HTTP 429 retry/backoff present")
    check('knownContextWindow' in src and 'provider == "subq"' in src and 'return 4000000' in src,
          "4M context window known for subq savant")

    # Protocol fixtures
    for name in ("16_context_management.protocol", "24_context_unpin.protocol"):
        pth = REPO_ROOT / "tests" / "protocols" / name
        check(pth.exists(), f"protocol fixture present: {name}")
    p16 = (REPO_ROOT / "tests" / "protocols" / "16_context_management.protocol").read_text(encoding="utf-8")
    p24 = (REPO_ROOT / "tests" / "protocols" / "24_context_unpin.protocol").read_text(encoding="utf-8")
    check("context_pin" in p16 and "context_peek" in p16, "protocol fixture covers context_pin/peek")
    check("context_unpin" in p24, "protocol fixture covers context_unpin")

    # Discovery tool manifest-mode CLI (offline)
    discover = REPO_ROOT / "manifests-lab" / "tools" / "context_discover" / "subq_discover.py"
    with tempfile.TemporaryDirectory(prefix="leviathan-ctx-smoke-") as td:
        root = Path(td)
        (root / "src").mkdir()
        (root / "src" / "parser.cpp").write_text("// parse slash command args\n", encoding="utf-8")
        (root / "README.md").write_text("demo\n", encoding="utf-8")
        params = f'{{"task":"fix slash arg parsing","path":"{root}","offline":true,"format":"tree"}}'
        rc, out, err = run(["python3", str(discover), params], cwd=REPO_ROOT)
        ok = False
        mode = ""
        selected = 0
        if rc == 0:
            try:
                import json
                data = json.loads(out)
                ok = bool(data.get("success")) and data.get("mode") == "offline"
                mode = str(data.get("mode"))
                selected = int(data.get("totals", {}).get("selected_files", 0))
            except Exception as exc:  # noqa: BLE001
                err = f"{type(exc).__name__}: {exc}"
        check(ok and selected >= 1, "context_discover manifest-mode CLI works offline",
              f"mode={mode} selected={selected}")

    # Unit tests
    rc, out, err = run(
        ["python3", "-m", "unittest", "discover", "-s", str(REPO_ROOT / "manifests-lab" / "tools" / "context_discover")],
        cwd=REPO_ROOT, timeout=60,
    )
    summary = next((l for l in reversed((err + "\n" + out).splitlines()) if l.strip()), "")
    check(rc == 0 and ("OK" in err or "OK" in out), "context_discover unit tests pass", summary)

    if FAILURES:
        print(f"\nFAILED ({len(FAILURES)}): {', '.join(FAILURES)}")
        return 1
    print("\nCONTEXT SMOKE PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
