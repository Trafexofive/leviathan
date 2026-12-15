# Demos — the flagship proofs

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
the JSON findings. **Status:** ⬜

---

## Demo 2 — The Uncompacted Agent  (Best Agent Workflow / Grand Prize)

**Input:** a real multi-step task driven through `cortex-mk3` — e.g. a test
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
growing toward 4M, plus the forensic Q&A table. **Status:** ⬜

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

**Status:** ⬜

---

## Demo 4 — Snap as the Runtime's Decision Layer  (Best Agent Workflow)

**Input:** a live `cortex-mk3` TUI session running with SubQ Snap gates active.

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

**Status:** ⬜

---

## Capture & evidence rules

- Every committed result references its `runs/<timestamp>/` directory and the
  `agent-lib-cpp` commit SHA + `cortex-mk3 version`.
- Screenshots/video are stored under `demo/` (compressed, or linked if large);
  raw dumps stay local/gitignored.
- No result in the README without a matching run artifact. No exceptions.
