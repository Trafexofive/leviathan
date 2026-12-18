#!/usr/bin/env python3
"""Unit tests for tools/discovery (run: python3 -m unittest discover -s tools/discovery -v)."""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import subq_discover as disc  # noqa: E402
import subq_snap as snap  # noqa: E402


TASK = "fix slash completion arg parsing"


def make_fixture(root: Path) -> None:
    files = {
        "src/ui/chat/slash_commands.cpp": (
            "// slash command completion and argument parsing\n"
            "parseSlashCommand(input, args);\n"
        ),
        "src/ui/chat/slash_view.cpp": (
            "// slash command completion and argument parsing view\n"
            "void renderSlashCompletion() { /* dropdown */ }\n"
        ),
        "src/ui/chat/chat_view.cpp": (
            "// renders chat view; placeholder chrome\n"
            "void render() { /* unrelated chrome */ }\n"
        ),
        "src/core/unrelated.cpp": "int add(int a, int b) { return a + b; }\n",
        "docs/notes.md": "# random notes about deployment\n",
        "build/generated.cpp": "// should be skipped\n",
        ".gitignore": "build/\nignored.cpp\n",
        "ignored.cpp": "// ignored by gitignore fallback\n",
    }
    for rel, content in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")


class SnapCodecTests(unittest.TestCase):
    def test_build_and_validate_request(self):
        req = snap.build_decision_request(
            "some state",
            {
                "gate": {
                    "type": "noul",
                    "instructions": "Proceed?",
                    "criteria": {"true": "yes", "false": "no"},
                },
                "pick": {
                    "type": "choice",
                    "instructions": "Pick one",
                    "criteria": {"a": "option a", "b": None},
                },
                "rate": {
                    "type": "score",
                    "instructions": "Rate it",
                    "criteria": ["low", "medium", "high"],
                },
            },
            model="subq-snap-1.3",
        )
        self.assertEqual(req["model"], "subq-snap-1.3")
        self.assertEqual(req["state"], "some state")
        self.assertEqual(set(req["questions"]), {"gate", "pick", "rate"})

    def test_invalid_requests_rejected(self):
        with self.assertRaises(ValueError):
            snap.build_decision_request("", {"q": {"type": "noul", "instructions": "x"}})
        with self.assertRaises(ValueError):
            snap.build_decision_request(
                "state", {"q": {"type": "choice", "instructions": "x", "criteria": {"only": None}}}
            )
        with self.assertRaises(ValueError):
            snap.build_decision_request(
                "state", {"q": {"type": "score", "instructions": "x", "criteria": ["one"]}}
            )
        with self.assertRaises(ValueError):
            snap.build_decision_request(
                "state", {"q": {"type": "bogus", "instructions": "x"}}
            )

    def test_parse_response_types(self):
        payload = {
            "model": "subq-snap-1.3",
            "answers": {
                "escalate": {"type": "noul", "noul": 0.92},
                "queue": {
                    "type": "choice",
                    "choice": "nurse_line",
                    "probabilities": {"nurse_line": 1},
                    "confidence": 1,
                },
                "acuity": {
                    "type": "score",
                    "score": 1.86,
                    "legend": {"0": "week", "1": "day", "2": "hour"},
                    "probabilities": {"2": 0.87},
                    "confidence": 0.79,
                },
            },
            "usage": {"input_tokens": 477, "output_tokens": 0},
        }
        parsed = snap.parse_decision_response(
            payload, expected_questions=["escalate", "queue", "acuity"]
        )
        self.assertEqual(parsed["answers"]["escalate"]["noul"], 0.92)
        self.assertEqual(parsed["answers"]["queue"]["choice"], "nurse_line")
        self.assertAlmostEqual(parsed["answers"]["acuity"]["score"], 1.86)
        self.assertEqual(parsed["usage"]["input_tokens"], 477)

    def test_parse_error_and_missing_answers(self):
        with self.assertRaises(snap.SnapError) as cm:
            snap.parse_decision_response(
                {"detail": {"error_type": "validation_error", "message": "bad question"}}
            )
        self.assertEqual(cm.exception.error_type, "validation_error")
        with self.assertRaises(snap.SnapError):
            snap.parse_decision_response(
                {"answers": {"a": {"type": "noul", "noul": 0.5}}},
                expected_questions=["a", "b"],
            )

    def test_request_retry_and_auth_errors(self):
        calls = {"n": 0}
        sleeps: list[float] = []

        def flaky(url, headers, body, timeout):
            calls["n"] += 1
            self.assertEqual(url, "https://api.subq.ai/v1/systemone")
            self.assertEqual(headers["Authorization"], "Bearer test-secret-key")
            if calls["n"] == 1:
                return 429, json.dumps({"detail": {"error_type": "rate_limit_error", "message": "slow down"}})
            return 200, json.dumps(
                {
                    "model": "subq-snap-1.3",
                    "answers": {"q": {"type": "noul", "noul": 0.8}},
                    "usage": {"input_tokens": 10, "output_tokens": 0},
                }
            )

        result = snap.request_decision(
            "test-secret-key",
            "state",
            {"q": {"type": "noul", "instructions": "Is it good?"}},
            transport=flaky,
            sleep_fn=sleeps.append,
            max_retries=2,
        )
        self.assertEqual(result["answers"]["q"]["noul"], 0.8)
        self.assertEqual(calls["n"], 2)
        self.assertEqual(len(sleeps), 1)

        def unauthorized(url, headers, body, timeout):
            return 401, json.dumps({"detail": {"error_type": "authentication_error", "message": "bad key"}})

        with self.assertRaises(snap.SnapError) as cm:
            snap.request_decision(
                "test-secret-key",
                "state",
                {"q": {"type": "noul", "instructions": "Is it good?"}},
                transport=unauthorized,
                sleep_fn=sleeps.append,
            )
        self.assertEqual(cm.exception.status, 401)
        self.assertFalse(cm.exception.retryable)
        self.assertNotIn("test-secret-key", str(cm.exception))

    def test_resolve_api_key_from_secrets_file(self):
        with tempfile.TemporaryDirectory() as td:
            f = Path(td) / "secrets.zsh"
            f.write_text('# comment\nexport SUBQ_API_KEY="abc-123"\n', encoding="utf-8")
            old = snap.SECRETS_FILES
            try:
                snap.SECRETS_FILES = (f,)
                self.assertEqual(snap.resolve_api_key(env={}), "abc-123")
                self.assertEqual(snap.resolve_api_key(env={"SUBQ_API_KEY": "env-key"}), "env-key")
            finally:
                snap.SECRETS_FILES = old


class DiscoveryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        make_fixture(self.root)

    def tearDown(self):
        self.tmp.cleanup()

    def test_offline_heuristic_selection(self):
        result = disc.discover(TASK, self.root, live=False)
        self.assertEqual(result["mode"], "offline")
        pin_set = set(result["pin_set"])
        self.assertIn("src/ui/chat/slash_commands.cpp", pin_set)
        self.assertNotIn("src/core/unrelated.cpp", pin_set)
        self.assertNotIn("docs/notes.md", pin_set)
        # Build dir is excluded; .gitignore ignored.cpp skipped in walk mode.
        self.assertNotIn("build/generated.cpp", pin_set)
        self.assertNotIn("ignored.cpp", pin_set)
        top = result["files"][0]
        self.assertEqual(top["path"], "src/ui/chat/slash_commands.cpp")
        self.assertEqual(top["priority"], "HIGH")
        self.assertIn("slash", top["reason"])
        self.assertEqual(
            result["totals"]["tokens_estimate"],
            sum(f["tokens_estimate"] for f in result["files"]),
        )

    def test_explicit_path_named_in_task_wins(self):
        result = disc.discover("update src/core/unrelated.cpp behavior", self.root, live=False)
        self.assertEqual(result["pin_set"][0], "src/core/unrelated.cpp")
        self.assertEqual(result["files"][0]["priority"], "HIGH")
        self.assertIn("explicitly named", result["files"][0]["reason"])

    def test_tree_output(self):
        result = disc.discover(TASK, self.root, live=False)
        tree = disc.render_tree(result)
        self.assertIn("CONTEXT MAP", tree)
        self.assertIn("src/", tree)
        self.assertIn("slash_commands.cpp", tree)
        self.assertIn("[HIGH", tree)
        self.assertIn("Selection order", tree)
        self.assertIn("Total selection estimate", tree)
        self.assertIn("|--", tree)

    def test_budget_respected(self):
        full = disc.discover(TASK, self.root, live=False, min_priority="LOW")
        first = full["ordered"][0]
        tight = disc.discover(TASK, self.root, live=False, min_priority="LOW",
                              budget_tokens=first["tokens_estimate"])
        self.assertTrue(tight["totals"]["fits_budget"])
        self.assertEqual(tight["pin_set"], [first["path"]])
        self.assertGreater(len(tight["budget_dropped"]), 0)
        zero = disc.discover(TASK, self.root, live=False, min_priority="LOW", budget_tokens=0)
        self.assertEqual(zero["pin_set"], [])
        self.assertTrue(zero["totals"]["fits_budget"])

    def test_live_snap_mock_overrides_heuristic(self):
        def fake_snap(state, questions):
            self.assertIn("TASK:", state)
            answers = {}
            for name, q in questions.items():
                path_hint = q["instructions"]
                is_target = "slash_commands.cpp" in path_hint
                answers[name] = {"type": "noul", "noul": 0.97 if is_target else 0.05}
            return {
                "model": "subq-snap-1.3",
                "answers": answers,
                "usage": {"input_tokens": 123, "output_tokens": 0},
            }

        result = disc.discover(TASK, self.root, live=True, snap_client=fake_snap)
        self.assertEqual(result["mode"], "live")
        self.assertEqual(result["model"], "subq-snap-1.3")
        self.assertEqual(result["pin_set"], ["src/ui/chat/slash_commands.cpp"])
        self.assertEqual(result["files"][0]["selected_by"], "snap")
        self.assertEqual(result["totals"]["snap_answers_used"], result["totals"]["candidates_evaluated"])

    def test_live_failure_falls_back_or_strict_raises(self):
        def broken(state, questions):
            raise snap.SnapError("Snap HTTP 401: bad key", status=401, error_type="authentication_error")

        result = disc.discover(TASK, self.root, live=True, snap_client=broken)
        self.assertEqual(result["mode"], "offline-fallback")
        self.assertIn("401", result["fallback_reason"])
        self.assertIn("src/ui/chat/slash_commands.cpp", result["pin_set"])
        with self.assertRaises(snap.SnapError):
            disc.discover(TASK, self.root, live=True, snap_client=broken, strict_live=True)

    def test_default_budget_and_priority_floor(self):
        result = disc.discover(TASK, self.root, live=False)
        self.assertEqual(result["budget_tokens"], disc.DEFAULT_BUDGET_TOKENS)
        self.assertEqual(result["min_priority"], "HIGH")
        self.assertTrue(all(f["priority"] == "HIGH" for f in result["files"]))
        all_pri = disc.discover(TASK, self.root, live=False, min_priority="LOW")
        self.assertGreaterEqual(len(all_pri["files"]), len(result["files"]))

    def test_max_files_and_exclusions(self):
        full = disc.discover(TASK, self.root, live=False, min_priority="LOW")
        first = full["pin_set"][0]
        capped = disc.discover(TASK, self.root, live=False, min_priority="LOW", max_files=1)
        self.assertEqual(len(capped["pin_set"]), 1)
        delta = disc.discover(TASK, self.root, live=False, min_priority="LOW",
                              exclude_paths=[first])
        self.assertNotIn(first, delta["pin_set"])
        self.assertGreaterEqual(delta["excluded_files"], 1)
        # root-relative prefix prefix passed by an agent is tolerated too
        prefix = str(self.root).rstrip("/") + "/" + first
        delta2 = disc.discover(TASK, self.root, live=False, min_priority="LOW",
                               exclude_paths=[prefix])
        self.assertNotIn(first, delta2["pin_set"])
        self.assertGreaterEqual(delta2["excluded_files"], 1)
        delta_dir = disc.discover(TASK, self.root, live=False, min_priority="LOW",
                                  exclude_paths=["src/ui/chat"])
        self.assertNotIn(first, delta_dir["pin_set"])
        self.assertGreaterEqual(delta_dir["excluded_files"], 1)
        # manifest accepts pinned alias + string exclude
        import subprocess
        payload = {"task": TASK, "path": str(self.root), "offline": True,
                   "min_priority": "LOW", "pinned": first, "format": "json"}
        proc = subprocess.run([sys.executable, str(HERE / "subq_discover.py"),
                               json.dumps(payload)], capture_output=True, text=True,
                              timeout=30, check=False)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        out = json.loads(proc.stdout)
        self.assertNotIn(first, out["pin_set"])
        self.assertIn("CONTEXT MAP", out["tree"])  # json mode tree field holds requested render

    def test_colocation_requires_real_term_match(self):
        # sibling unrelated file in same dir must not be selected or boosted above
        # a real task-term file
        root = self.root
        sib = root / "src/ui/chat/sibling_unrelated.cpp"
        sib.write_text("// placeholder renderer\nvoid unrelated_view() {}\n", encoding="utf-8")
        result = disc.discover(TASK, root, live=False, min_priority="LOW")
        by = {f["path"]: f for f in result["files"]}
        self.assertNotIn("src/ui/chat/sibling_unrelated.cpp", by)
        self.assertEqual(result["pin_set"][0], "src/ui/chat/slash_commands.cpp")

    def test_manifest_mode_cli(self):
        params = {
            "task": TASK,
            "path": str(self.root),
            "format": "json",
            "offline": True,
        }
        proc = subprocess.run(
            [sys.executable, str(HERE / "subq_discover.py"), json.dumps(params)],
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        out = json.loads(proc.stdout)
        self.assertTrue(out["success"])
        self.assertIn("tree", out)
        self.assertIn("pin_set", out)
        self.assertIn("src/ui/chat/slash_commands.cpp", out["pin_set"])

    def test_cli_formats(self):
        for fmt in ("tree", "list", "json"):
            proc = subprocess.run(
                [
                    sys.executable,
                    str(HERE / "subq_discover.py"),
                    "--task", TASK,
                    "--path", str(self.root),
                    "--offline",
                    "--format", fmt,
                ],
                capture_output=True,
                text=True,
                timeout=30,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            if fmt == "json":
                out = json.loads(proc.stdout)
                self.assertEqual(out["files"][0]["path"], "src/ui/chat/slash_commands.cpp")
            elif fmt == "list":
                self.assertIn("slash_commands.cpp", proc.stdout)
            else:
                self.assertIn("CONTEXT MAP", proc.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
