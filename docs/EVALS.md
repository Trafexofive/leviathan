# Evaluation protocol

Goal: produce numbers that answer the judges' first criterion with evidence —
*does this depend on Savant seeing a large context in one request, in a way a
short-context model with retrieval couldn't match?* — plus technical
execution numbers (latency, tokens, cache, cost).

---

## Arms

Every scenario runs in four arms through the same harness and the same
questions:

| Arm | Context given to the model | Purpose |
|---|---|---|
| **A — Full 4M** | Entire workspace/history/corpus in one Savant request | The claim. |
| **B — Retrieval** | Same Savant model, only top-k retrieved chunks for the query (k = 8 / 16 / 32) | The judges' comparison: short-context + retrieval. |
| **C — Compacted history** | Same harness with default trim/compaction enabled (long-horizon scenarios) | The harness's own pre-contextmax baseline. |
| **D — (where useful) small context model** | A free/small model with retrieval, if available in the lane config | Secondary sanity check; optional. |

Arms B and C never receive the full input; their token counts are recorded so
the gap is attributable to omitted evidence, not to prompt style.

## Metrics

| Metric | Definition | Applies to |
|---|---|---|
| Exact match | Answer string equals ground truth (for forensic verbatim questions, after whitespace normalization) | Demo 2 |
| Citation validity | Cited `file:line` / doc locator / turn id exists in the source and contains the quoted text | Demos 1–3 |
| Exhaustive recall | Found items / ground-truth items for enumeration tasks | Demo 1, 3 |
| Absence correctness | Whether the model's "no other X exists" claim is true (and avoids false absences) | Demo 1, 3 |
| Contradiction F1 | Precision/recall over planted contradiction pairs | Demo 3 |
| Abstain correctness | Model says "not in context" when it is not, vs hallucinating | all |
| Harness protocol compliance | Actions emitted outside XML / forged `<result>` / premature final | all |
| `prompt_tokens` / `cached_tokens` / cache hit % | From API `usage` (measured, not estimated) | all |
| Latency / wall time | First token, completion, total per request | all |
| Cost | From usage × published rates (list + free-period note) | all |
| Snap gate stats | Decisions/run, avg latency, agreement with heuristic, avoided iterations | Demo 2/4 |

## Scenario definition format (planned)

`evals/scenarios/<id>/scenario.yml`:

```yaml
id: repo-xray-authmap
demo: 1
title: Exhaustive route/auth map of a pinned repo snapshot
category: coding
inputs:
  repo: https://github.com/OWNER/REPO
  commit: "<sha>"
  # or: corpus: ./corpus/  (documents)
questions:
  - id: routes
    prompt: "List every HTTP entrypoint ... output JSON per schema"
    schema: ./schemas/routes.schema.json
  - id: unguarded
    prompt: "Which routes have no auth guard? Prove completeness."
ground_truth: ./ground_truth.json
arms: [full, retrieval_k8, retrieval_k16, retrieval_k32]
judge:
  type: exact_set            # exact_set | citation_valid | planted_pairs | verbatim
  scorer: scripts/score.py
```

Ground truth lives next to the scenario (hand-labeled or planted-by-construction).
No scenario ships without ground truth.

## Runs & reporting

- `runs/<YYYYMMDD-HHMMSS>-<scenario>-<arm>/` holds: `request.json` (or size +
  sha256 if huge), `raw_response.json`, `context-report.json`, `dump/` (harness
  dev dump when applicable), `score.json`.
- `runs/` is gitignored. Committed summary: `evals/results/<scenario>.md` (or
  `runs.md`) with a table per arm + the harness commit SHA + model IDs.
- A result is only quoted in the README when its `score.json` exists locally
  and its path is listed in the results file.

## Protocol / integrity rules

- Same questions, same judge, same schema across arms.
- Arms run against the same pinned input snapshot (commit SHA / corpus hash).
- Savant requests: temperature omitted (always 1), reasoning effort recorded,
  exact model ID `subq-savant-1.4`.
- Retries on 429 with exponential backoff + jitter; retries and 429 counts are
  recorded, never hidden.
- Cost numbers use the published list rates ($0.10/M input, $0.01/M cached,
  $0.50/M output) and state the free-period status separately.
- No cherry-picking: report every run of a scenario, including failures; a
  failed request is a row in the table, not a deletion.

## Reporting template (per scenario)

```
Scenario: <id>            Harness: cortex-mk3 <version> @ <agent-lib-cpp sha>
Input: <snapshot>         Tokens: <full-context token count>
Model (A/B/C): subq-savant-1.4

| Arm | Prompt tokens | Cached % | Latency | Cost | Score (metric) | Notes |
|-----|--------------:|---------:|--------:|-----:|---------------:|-------|
| A full 4M | | | | | | |
| B retrieval k=16 | | | | | | |
| C compacted | | | | | | |
```

## Scenario backlog

| ID | Demo | Status |
|---|---|---|
| `repo-xray-routes` | 1 | ⬜ |
| `repo-xray-change-impact` | 1 | ⬜ |
| `uncompacted-forensics` | 2 | ⬜ |
| `contradiction-planted` | 3 | ⬜ |
| `contradiction-real-corpus` | 3 | ⬜ |
| `snap-gates-live` | 4 | ⬜ |
