# Contextmaxxing — LEVIATHAN competition track (pointer)

**Status:** planning (2026-12-15). Competition repo:
[`Trafexofive/leviathan`](https://github.com/Trafexofive/leviathan) (local:
`~/repos/active/substrate/projects/leviathan/`) is a **fork** of this repo —
harness source + entry package. Develop here, sync the fork for the entry.

## What and why

The SubQ Contextmaxxing Competition (deadline 2026-12-18 23:59 PT) rewards a
project that depends on long context in one request. `leviathan` was designed
for the scarce-context era (compaction economy); this track inverts the default
for **SubQ Savant** (4M-token context) and integrates **SubQ Snap** (384K
decision model, typed probabilities) as the runtime's reflex layer.

Read first (in the entry repo):

1. `docs/contest/THESIS.md` — context as memory / workspace / decision layer; inverted P1–P8 invariants.
2. `docs/ARCHITECTURE.md` — exact integration surfaces in this repo.
3. `docs/contest/PLAN.md` — 72-hour plan (Phase 1 is the harness work in this repo, mirrored to the fork).
4. `docs/DEMOS.md`, `docs/EVALS.md` — the proofs the harness must enable.
5. `docs/RESEARCH.md` — SubQ API facts (limits, params, caching).

## Work in this repo (leviathan)

| Item | Where (indicative) | Status |
|---|---|---|
| SubQ provider row: base URL `https://api.subq.ai/v1`, model `subq-savant-1.4`, 4M ctx; omit temperature / never `reasoning_effort:none`; `prompt_cache_key`; cached-token usage; 429 backoff | `src/providers/generic_openai.cpp`, `src/core/provider.hpp` | ⬜ |
| `context: contextmax` mode: disable trim/compaction/`history_cap` windowing, full result bodies, stable-prefix order, 4M budget check | `src/core/agent_prompts.cpp`, `src/economy/compaction.hpp`, manifests | ⬜ |
| Snap decision client + decision log (`POST /v1/systemone`, `noul|choice|score`, fail-closed) | new `src/decisions/` + `src/core/agent*.cpp` | ⬜ |
| First gates: turn gate, loop/stall gate; then dispatch `choice`, approval `noul` | same + manifest flags | ⬜ |
| Context meter: `prompt_tokens / 4M`, cached share, per-turn latency/cost, decision verdicts | footer instrument / dev dump report | ⬜ |
| Verification tests: full bodies in sent prompt, no `[elided` markers in contextmax mode, budget math; Snap fallback | `src/testing/` | ⬜ |

## Constraints (do not regress)

- Protocol containment stays: XML `<action>`/`<thought>`/`<response final="true">`; model never forges `<result>`.
- History SoT stays full-body (the "cardinal sin" was capping result bodies in history).
- Snap failure never blocks the loop — fail closed to the existing deterministic path and log it.
- Every measurement records `leviathan version` + commit SHA.
- SubQ rate limits matter for huge requests: 5M concurrent input tokens, 10 concurrent, 250 req/min on Savant; run big evals sequentially.

## Submission exercises

`make` targets and live-run commands will be added here as Phase 1 lands. Do not
commit secrets; `SUBQ_API_KEY` comes from the environment.
