# Demos — the flagship proofs

## Evidence status (2026-12-18)

- **Offline baseline (verified, re-runnable):**
  - `python3 evals/contextmax_efficiency.py`: full repo 943 text files / 6,276,952 bytes / ~1.57M estimated tokens; 60k-budget pin sets 12–52 files, 96.18–97.29% reduction (26–37x).
  - `python3 evals/snap_smoke.py`: PASS (codec, mock live Snap, offline fallback, budget/pin set).
  - `python3 evals/context_smoke.py`: PASS (Savant provider preset/4M listing, dry-runs, streaming usage/cached tokens, HTTP 429 backoff, context fixtures, discovery CLI/unit tests).
  - `make all-tests`: PASS; iteration-cap 1/1, manifest-semantics 16/16, completion-policy 85/85.
- **Live Savant evidence already captured:**
  - Demo 1 whole-repo X-Ray: `demo/WHOLE_REPO_XRAY.md` + `demo/WHOLE_REPO_XRAY.json` — one Savant request over 943 files (~1.65M est tokens; actual 1,737,013 prompt tokens / 16,082 completion tokens) produced an HTTP/WS entrypoint map + auth summary + ranked risk list with explicit confidence/caveats (~16 min wall).
  - Uncompacted session audit: `session_bundle` + `context_analyze` (mode both) on saved session `substrate-1797539193025` — Snap quality 2.25/4 + 64k-token Savant 4M audit producing ranked root causes; full record in `docs/SESSION_1797539193025_ANALYSIS.md`.
- **Demo 2 live evidence captured:** `evals/contextmax-agent` (trim/compaction disabled) executed a 6-tool-action task on a fixture tree; same session forensic follow-up recovered exact error line, retry strategy, pressure limit, config values, ordered tool actions, and report first line — 5/5 PASS; artifacts `demo/DEMO2_UNCOMPACTED.md/.json`; also fixed headless `--ephemeral` named session persistence (10 turns saved).
- **Demo 3 live evidence captured:** synthetic 26-doc corpus with 12 planted contradiction pairs + 3 singleton claims sent in ONE `subq-savant-1.4` request; result 12/12 pairs found, 1.0 recall/precision, 3/3 planted singletons, 50.8s; artifacts `demo/DEMO3_CONTRADICTION.md/.json`, reproducible via `evals/demo3/`.
- **Demo 4 live Snap decision capture:** `context_discover --live` on `src/ui` with task "Fix manifest debug overlay and hub page selection state" → subq-snap-1.3 selected 2 HIGH files (`manifest_debug_model.hpp` p=0.9716, `main_scene.hpp` p=0.9034, ~8.8k tokens); artifacts `demo/DEMO4_SNAP.md/.json`.
- **Still pending:** full runtime turn/loop gate transcript (gate hooks not wired), Demo 1 retrieval baseline, compaction-enabled Demo 2 baseline; 2-min video record/screenshots + X post/form are operator-gated.

Each demo is designed around a question class that **retrieval + short context
cannot answer**, not one it merely answers worse. Every run keeps its raw dump
and a one-screen result artifact under `runs/` (gitignored) and commits the
summary + screenshots/video under `demo/`.

Status legend: ⬜ not started · 🟡 in progress · ✅ measured + artifact committed.

---

## Demo 1 — Whole-Repo X-Ray  (Best Coding Application)

**Input:** an entire repository snapshot at a pinned commit, sent to
`subq-savant-1.4` in **one request** — every source file, manifest, config, test
file; no chunking, no embeddings, no grep-select.

**Tasks (structured output):**

1. **Route/auth map** — enumerate every HTTP entrypoint / handler / export, the
   middleware/guard chain applied, and a verdict: `guarded | unguarded | n/a`.
2. **Exhaustive call graph slice** — for a chosen symbol/function: every
   definition, call site and indirect reference with `file:line` evidence.
3. **Change-impact** — "what breaks if `<type/enum/function>` changes?": list
   every dependent site, grouped by risk.
4. **Global invariants** — e.g. "list every DB write that does not go through
   the repository layer".

**Why retrieval fails:** exhaustive enumeration and *proof of absence* ("no
other unguarded route"). Top-k retrieval returns evidence *for* a query; it
cannot certify that nothing exists outside the retrieved chunks. Cross-file
auth paths break at chunk boundaries.

**Verification / metric:**

- Ground truth: hand-labeled on a small repo (or seeded defects in a snapshot
  where the ground-truth set is known).
- Metrics: route-path recall, unguarded-route precision/recall, evidence
  precision (cited `file:line` exists), false "nothing found" statements.
- Baseline: same model + retrieval top-k (k tuned: 8/16/32) on the same repo, and
  the harness's compacted-history mode over the same task.
- Also report: prompt tokens sent, cached tokens, wall-clock latency, cost.

**Demo artifact:** terminal capture of the TUI footers/report + result table +
the JSON findings. **Status:** 🟡 live Savant run captured (`demo/WHOLE_REPO_XRAY.md`), symbol-anchored findings; exact numbered-line/proof-of-absence + retrieval baseline pending.

---

## Demo 2 — The Uncompacted Agent  (Best Agent Workflow / Grand Prize)

**Input:** a real multi-step task driven through LEVIATHAN — e.g. a test
failure hunt / refactor / dependency audit spanning 50–150 tool calls — with
`context: contextmax`. Every iteration sends the **full lifetime**: harness,
prompts, every `<thought>`, `<action>` and full `<result>` body, every
`<response>`. No trim, no compaction, no 2KB caps.

**The proof step:** after the task, ask forensic questions whose answers exist
only in early turns (or only in a raw tool output that a summarizer would
compress):

- "Quote the exact error text from the first failing test at turn N."
- "What did the dependency probe report for package P at turn M — exact
  versions?"
- "Repeat the operator's original request verbatim."
- "Which file did the first `exec` call touch, and what was its exit code?"
- "Was the hypothesis H1 ever falsified? Show the exact result that did it."

**Why retrieval/compaction fails:** summarization elides exact strings and the
reasoning trail; compacted history (the harness's own default) demonstrably
drops/elides those lines (`[elided …]` markers are the evidence). The uncompacted
request still contains the original bytes.

**Verification / metric:**

- Ground truth = the dev dump of the run (`history.md` / raw transcript), which
  is the runtime SoT.
- Metrics: exact-match rate against the dump, citation validity (turn id +
  tool id), plus the baseline: same task with compaction/trim defaults on,
  same post-task questions.
- Also report: turns, tool calls, context size at final turn, cached-token
  share per turn, cumulative cost, wall time; show Snap gates (turn-gate /
  loop-gate) decisions and their probabilities.

**Demo artifact:** animation/recording of the session footer showing context
growing toward 4M, plus the forensic Q&A table. **Status:** 🟡 live 6-tool-action
run + forensic follow-up 5/5 PASS (`demo/DEMO2_UNCOMPACTED.md`); compaction baseline + longer campaign pending.

---

## Demo 3 — Contradiction Finder  (Best Document Intelligence)

**Input:** a corpus of hundreds of documents (public papers / filings /
contracts, or a synthetic corpus built from public-domain texts) mounted to one
`subq-savant-1.4` request (inline text or Files API for PDFs).

**Tasks:**

1. "List every pair of statements across different documents that contradict
   each other; quote both with document id and locator."
2. "Build a cross-document evidence table for questions that require ≥3
   documents to answer; cite every cell."
3. "Identify claims that appear in only one document and are unsupported
   elsewhere" (coverage / singleton detection).

**Why retrieval fails:** a contradiction is a property of *two* statements.
Chunk-and-retrieve almost never returns both statements for the same query
unless the query is literally the contradiction; the corpus-wide sweep has no
retrieval query to condition on. Singletons can only be identified by looking at
the whole corpus.

**Verification / metric:**

- Controlled corpus with **planted** contradictions/duplicates (ground truth by
  construction) + a real-corpus qualitative pass.
- Metrics: contradiction precision/recall/F1, citation precision (quote exists
  at locator), cross-doc answer accuracy vs gold.
- Baseline: same model + retrieval top-k over the same corpus; and a
  "summarize-then-answer" pipeline.
- Also report: corpus tokens, request tokens, cached share, latency, cost.

**Status:** 🟡 synthetic planted corpus measured live — 12/12 contradiction pairs, recall 1.0, precision 1.0, 3/3 singletons, 50.8s (`demo/DEMO3_CONTRADICTION.md`); real-corpus qualitative pass + retrieval baseline pending.

---

## Demo 4 — Snap as the Runtime's Decision Layer  (Best Agent Workflow)

**Input:** a live LEVIATHAN TUI session running with SubQ Snap gates active.

**What to show:**

- Every gate decision rendered in the transcript with type, probability,
  confidence and latency: turn gate, loop/stall gate, approval gate, dispatch
  `choice`, evidence sufficiency.
- A side-by-side count: Snap gate verdicts vs deterministic heuristic verdicts;
  cases where Snap stopped a wasted generation or caught a stall earlier;
  average decision latency (target: sub-second, cheap vs a Savant iteration).
- Failure handling: a Snap outage/timeout falls back to the deterministic path
  without breaking the session.

**Why it depends on long context:** Snap's `state` is the *whole* recent
context (up to 384K), not just the last message — the gate sees the entire
action/result trail, which is what makes "is the agent stuck?" a real question
rather than a substring check.

**Status:** 🟡 live Snap decision capture via `context_discover` (`demo/DEMO4_SNAP.md`); runtime turn/loop gate hooks + live TUI transcript pending.

---

## Capture & evidence rules

- Every committed result references its `runs/<timestamp>/` directory and the
  `agent-lib-cpp` commit SHA + `LEVIATHAN version`.
- Screenshots/video are stored under `demo/` (compressed, or linked if large);
  raw dumps stay local/gitignored.
- No result in the README without a matching run artifact. No exceptions.
