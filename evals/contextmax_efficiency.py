#!/usr/bin/env python3
"""Offline contextmaxxing efficiency eval (deterministic, no network).

Compares two context strategies for a task on a repository:

  naive_full_repo   send every scanned text file in one request (token estimate)
  discovery_pin_set run the Snap/heuristic discovery tool (offline mode) and
                    pin only the selected files, optionally under a token budget

Token counts are *estimates* using the discovery tool's bytes/4 heuristic over
scanned text files (binary and >max-file-bytes files excluded). They are not
tokenizer-exact and are labelled as estimates everywhere. Coverage is a
deterministic task-term heuristic over selected file paths/excerpts, not a
model-quality measurement.

Usage:
  python3 evals/contextmax_efficiency.py
  python3 evals/contextmax_efficiency.py --repo . --budget-tokens 25000,60000
  python3 evals/contextmax_efficiency.py --task "fix slash completion arg parsing" --format json
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
DISCOVERY_DIR = REPO_ROOT / "manifests-lab" / "tools" / "context_discover"
sys.path.insert(0, str(DISCOVERY_DIR))

import subq_discover as sd  # noqa: E402

DEFAULT_TASKS = [
    "fix slash completion arg parsing",
    "add a new inference provider row",
    "document manifest lab root discovery",
]


def parse_budgets(raw: str) -> list[int | None]:
    out: list[int | None] = []
    for part in raw.split(","):
        part = part.strip()
        if not part:
            continue
        if part.lower() in ("0", "none", "unlimited"):
            out.append(None)
        else:
            out.append(int(part))
    return out or [None]


def term_coverage(task: str, selected_paths: list[str], records_by_path: dict[str, dict[str, Any]]) -> tuple[int, int, list[str]]:
    """Deterministic heuristic: how many task term groups appear in selected files."""
    groups = sd.build_term_groups(task)
    if not groups:
        return 0, 0, []
    covered = 0
    uncovered: list[str] = []
    for group in groups:
        forms = group["forms"]
        hit = False
        for path in selected_paths:
            rec = records_by_path[path]
            hay_path = path.lower()
            hay_content = rec.get("_content_lower", "")
            for form in forms:
                if len(form) <= 4:
                    if form in set(sd._split_words(path)) or form in set(sd._split_words(hay_content[:32768])):
                        hit = True
                        break
                elif form in hay_path or form in hay_content:
                    hit = True
                    break
            if hit:
                break
        if hit:
            covered += 1
        else:
            uncovered.append(group["term"])
    return covered, len(groups), uncovered


def run_eval(repo: Path, tasks: list[str], budgets: list[int | None], max_candidates: int) -> dict[str, Any]:
    repo = repo.resolve()
    records, scan_stats = sd.scan_repo(repo)
    records_by_path = {r["path"]: r for r in records}
    full_files = len(records)
    full_bytes = sum(r["bytes"] for r in records)
    full_tokens = sum(r["tokens_estimate"] for r in records)

    rows: list[dict[str, Any]] = []
    for task in tasks:
        for budget in budgets:
            result = sd.discover(
                task,
                repo,
                live=False,
                budget_tokens=budget,
                max_candidates=max_candidates,
            )
            totals = result["totals"]
            pin_tokens = int(totals["tokens_estimate"])
            pin_files = int(totals["selected_files"])
            reduction_pct = 0.0 if full_tokens == 0 else (1.0 - pin_tokens / full_tokens) * 100.0
            file_reduction_pct = 0.0 if full_files == 0 else (1.0 - pin_files / full_files) * 100.0
            factor = (full_tokens / pin_tokens) if pin_tokens else 0.0
            covered, total_terms, uncovered = term_coverage(task, result["pin_set"], records_by_path)
            rows.append({
                "task": task,
                "budget_tokens": budget,
                "mode": result["mode"],
                "model": result["model"],
                "selected_files": pin_files,
                "selected_bytes": int(totals["bytes"]),
                "pin_tokens_estimate": pin_tokens,
                "fits_budget": bool(totals["fits_budget"]),
                "budget_dropped": len(result.get("budget_dropped", [])),
                "reduction_pct": round(reduction_pct, 2),
                "file_reduction_pct": round(file_reduction_pct, 2),
                "compression_factor": round(factor, 2),
                "task_term_coverage": f"{covered}/{total_terms}",
                "uncovered_terms": uncovered,
                "root_dirs": result.get("root_dirs", []),
                "high_priority_files": sum(1 for f in result["files"] if f["priority"] == "HIGH"),
            })
    return {
        "repo": str(repo),
        "estimator": "ceil(bytes/4) over scanned text files; estimates only",
        "scan": scan_stats,
        "full_repo": {
            "files_scanned": full_files,
            "bytes": full_bytes,
            "tokens_estimate": full_tokens,
        },
        "rows": rows,
    }


def render_markdown(payload: dict[str, Any]) -> str:
    full = payload["full_repo"]
    scan = payload["scan"]
    lines = [
        "CONTEXTMAXXING EFFICIENCY EVAL (offline, deterministic)",
        f"repo: {payload['repo']}",
        f"full repo scan: {full['files_scanned']} text files | {full['bytes']:,} bytes | ~{full['tokens_estimate']:,} tokens",
        f"scan source={scan['source']} skipped_binary={scan['skipped_binary']} skipped_large={scan['skipped_large']} truncated={scan['truncated']}",
        f"estimator: {payload['estimator']}",
        "",
        "| Task | Budget | Files (pin/all) | Pin ~tokens | Reduction | Factor | Fits | Term coverage | Dropped |",
        "|---|---:|---:|---:|---:|---:|:---:|---:|---:|",
    ]
    for r in payload["rows"]:
        budget = "unlimited" if r["budget_tokens"] is None else f"{r['budget_tokens']:,}"
        lines.append(
            f"| {r['task']} | {budget} | {r['selected_files']}/{full['files_scanned']} | "
            f"~{r['pin_tokens_estimate']:,} | {r['reduction_pct']:.2f}% | {r['compression_factor']:.2f}x | "
            f"{'yes' if r['fits_budget'] else 'NO'} | {r['task_term_coverage']} | {r['budget_dropped']} |"
        )
    lines.append("")
    lines.append("Notes:")
    lines.append("- Token counts are bytes/4 estimates over scanned text files (binaries and files >512KiB excluded).")
    lines.append("- Reduction = 1 - pin_tokens/full_repo_tokens; factor = full_repo_tokens/pin_tokens.")
    lines.append("- Term coverage is a deterministic heuristic: task synonym groups present in selected files.")
    lines.append("- Offline mode uses the discovery tool's heuristic scorer, not a model call.")
    return "\n".join(lines)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--repo", default=str(REPO_ROOT), help="Repository root to scan (default: this repo)")
    p.add_argument("--task", action="append", help="Task text (repeatable; default: built-in tasks)")
    p.add_argument("--budget-tokens", default="60000", help="Comma-separated token budgets, or 'unlimited'")
    p.add_argument("--max-candidates", type=int, default=80)
    p.add_argument("--format", choices=["markdown", "json"], default="markdown")
    args = p.parse_args()
    tasks = args.task or DEFAULT_TASKS
    payload = run_eval(Path(args.repo), tasks, parse_budgets(args.budget_tokens), args.max_candidates)
    if args.format == "json":
        print(json.dumps(payload, indent=2))
    else:
        print(render_markdown(payload))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
