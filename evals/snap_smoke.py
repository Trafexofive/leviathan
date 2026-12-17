#!/usr/bin/env python3
"""SubQ Snap decision-model codec + discovery integration smoke test (offline mock).

No network, no API key. Exercises the real subq_snap request/response codec and
the real discovery tool against a mocked Snap transport:
  1. build/validate noul + choice + score request, parse typed responses
  2. live-mode discovery with a mock Snap client (selected_by=snap)
  3. Snap failure -> deterministic offline fallback (fail-closed, no crash)
  4. budget enforcement on the selected pin set

Exit 0 on pass, 1 on any failed assertion.
"""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
DISCOVERY_DIR = REPO_ROOT / "manifests-lab" / "tools" / "context_discover"
sys.path.insert(0, str(DISCOVERY_DIR))

import subq_discover as sd  # noqa: E402
import subq_snap as snap  # noqa: E402

FAILURES: list[str] = []


def check(ok: bool, label: str, detail: str = "") -> None:
    print(f"{'ok  ' if ok else 'FAIL'}  {label}" + (f" — {detail}" if detail else ""))
    if not ok:
        FAILURES.append(label)


def write_fixture(root: Path) -> None:
    files = {
        "src/ui/chat_command_catalog.hpp": "// slash command completion and arg parsing catalog\nstruct CommandCatalog { int args; };\n",
        "src/ui/chat_commands.hpp": "// slash command handlers parse args and completion\n",
        "src/protocol/parser.cpp": "// xml parser for command arg parsing\n",
        "src/providers/factory.hpp": "// provider factory rows\n",
        "docs/notes.md": "notes about manifests and docs\n",
        "README.md": "project readme\n",
    }
    for rel, body in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")


def codec_check() -> None:
    state = {"task": "fix slash completion", "files": ["src/ui/chat_commands.hpp"]}
    questions = {
        "done": {
            "type": "noul",
            "instructions": "Is the task complete?",
            "criteria": {"true": "complete", "false": "not complete"},
        },
        "owner": {
            "type": "choice",
            "instructions": "Which subsystem owns the change?",
            "criteria": {"ui": "chat UI", "protocol": "parser/protocol"},
        },
        "confidence": {
            "type": "score",
            "instructions": "Rate evidence sufficiency.",
            "criteria": ["insufficient", "partial", "sufficient", "strong"],
        },
    }
    req = snap.build_decision_request(state, questions, model="subq-snap-1.3")
    check(req["model"] == "subq-snap-1.3", "request model is subq-snap-1.3")
    check(set(req["questions"]) == {"done", "owner", "confidence"}, "request carries 3 typed questions")
    check(req["questions"]["done"]["type"] == "noul", "noul question preserved")
    check(req["questions"]["owner"]["type"] == "choice", "choice question preserved")
    check(req["questions"]["confidence"]["type"] == "score", "score question preserved")

    mock_response = {
        "model": "subq-snap-1.3",
        "answers": {
            "done": {"type": "noul", "noul": 0.87},
            "owner": {
                "type": "choice",
                "choice": "ui",
                "probabilities": {"ui": 0.82, "protocol": 0.18},
                "confidence": 0.82,
            },
            "confidence": {
                "type": "score",
                "score": 2.6,
                "legend": {"0": "insufficient", "1": "partial", "2": "sufficient", "3": "strong"},
                "probabilities": {"2": 0.6, "3": 0.4},
                "confidence": 0.74,
            },
        },
        "usage": {"input_tokens": 120, "output_tokens": 8},
    }
    parsed = snap.parse_decision_response(mock_response, expected_questions=list(questions))
    check(parsed["answers"]["done"]["noul"] == 0.87, "noul probability parsed")
    check(parsed["answers"]["owner"]["choice"] == "ui", "choice parsed")
    check(parsed["answers"]["confidence"]["score"] == 2.6, "score parsed")
    check(parsed["usage"]["input_tokens"] == 120, "usage parsed")


def mock_snap_client(state: Any, questions: dict[str, Any]) -> dict[str, Any]:
    """Deterministic mock: high probability for chat/parser/command paths."""
    answers: dict[str, Any] = {}
    for name, q in questions.items():
        instructions = q["instructions"].lower()
        relevant = any(k in instructions for k in ("chat_command", "chat_commands", "parser.cpp"))
        answers[name] = {"type": "noul", "noul": 0.92 if relevant else 0.08}
    return {
        "model": "subq-snap-1.3",
        "answers": answers,
        "usage": {"input_tokens": 512, "output_tokens": 24},
    }


def failing_snap_client(state: Any, questions: dict[str, Any]) -> dict[str, Any]:
    raise snap.SnapError("mock outage 503", status=503, error_type="api_error", retryable=True)


def discovery_check() -> None:
    with tempfile.TemporaryDirectory(prefix="leviathan-snap-smoke-") as td:
        root = Path(td)
        write_fixture(root)
        task = "fix slash completion arg parsing"

        live = sd.discover(
            task,
            root,
            live=True,
            threshold=0.5,
            max_candidates=20,
            budget_tokens=4000,
            snap_client=mock_snap_client,
        )
        check(live["mode"] == "live", "mock Snap discovery runs in live mode", f"mode={live['mode']}")
        check(live["model"] == "subq-snap-1.3", "live model recorded")
        check(live["totals"]["snap_answers_used"] > 0, "snap answers used", str(live["totals"]["snap_answers_used"]))
        check(len(live["pin_set"]) >= 3, "mock Snap selects relevant files", ", ".join(live["pin_set"]))
        check(all(f["selected_by"] == "snap" for f in live["files"]), "selected files marked selected_by=snap")
        check(live["totals"]["fits_budget"] is True and live["totals"]["tokens_estimate"] <= 4000,
              "pin set respects token budget", f"~{live['totals']['tokens_estimate']} <= 4000")
        print("  Snap pin set:")
        for item in live["ordered"]:
            print(f"    {item['rank']}. {item['path']} p={item['probability']:.2f} ~{item['tokens_estimate']} tok")

        fallback = sd.discover(
            task,
            root,
            live=True,
            threshold=0.5,
            max_candidates=20,
            snap_client=failing_snap_client,
        )
        check(fallback["mode"] == "offline-fallback", "Snap failure falls back offline", f"mode={fallback['mode']}")
        check(bool(fallback["fallback_reason"]), "fallback reason recorded")
        check(len(fallback["pin_set"]) > 0, "fallback heuristic still selects files", ", ".join(fallback["pin_set"]))
        check(all(f["selected_by"] == "heuristic" for f in fallback["files"]),
              "fallback selections marked selected_by=heuristic")


def main() -> int:
    print("SUBQ SNAP OFFLINE SMOKE (codec + discovery mock, no network)")
    codec_check()
    discovery_check()
    if FAILURES:
        print(f"\nFAILED ({len(FAILURES)}): {', '.join(FAILURES)}")
        return 1
    print("\nSNAP SMOKE PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
