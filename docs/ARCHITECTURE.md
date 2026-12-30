# Architecture — LEVIATHAN on `leviathan`

This repository (`Trafexofive/leviathan`) is the **competition fork** of
[`Trafexofive/agent-lib-cpp`](https://github.com/Trafexofive/agent-lib-cpp): it
carries the full `leviathan` harness source (XML protocol, agent loop,
providers, tools, sub-agents, sessions, compaction economy, inkcell TUI) plus
the competition entry package (thesis, scenarios, eval runners, baselines,
measurements, demo captures, submission text).

Day-to-day harness development stays in `agent-lib-cpp`; competition-ready
changes are synced/merged here so the public entry builds and runs on its own.
Every result records the harness commit SHA it was measured against (see
[`../evals/README.md`](../evals/README.md)).

---

## 1. System context

```mermaid
flowchart LR
    OP[Operator] -->|prompt| TUI[leviathan TUI / headless run]
    TUI --> LOOP[Agent loop + XML containment protocol]
    LOOP -->|context assembly| SAV[SubQ Savant subq-savant-1.4<br/>4M ctx · one request<br/>OpenAI-compatible /v1]
    LOOP <-->|typed probabilities<br/>noul · choice · score| SNAP[SubQ Snap subq-snap-1.3<br/>384K ctx · /v1/systemone]
    LOOP -->|tool action| TOOLS[exec · fs · grep · list · tree · web · sub-agents]
    TOOLS -->|full result body| LOOP
    SAV -->|thought · action · final response| LOOP
    LOOP -->|full-fidelity transcript| HIST[Session history + dev dumps<br/>~/.cortex]
    HIST -->|next turn, cached prefix| LOOP
```

### Request shape (the whole point)

Each Savant call carries:

1. **Stable prefix** — harness text, system, persona, tool schemas, pinned
   context, manifest instructions. Identical bytes every turn.
2. **Append-only history** — every prior `<thought>`, `<action>`, runtime
   `<result>` (full body), `<response>`. Never trimmed or summarized in
   contextmax mode.
3. **New turn** — operator message / next instruction.

Same `prompt_cache_key` (or `x-session-id`) on every call ⇒ the prefix is served
from cache; usage reports `prompt_tokens_details.cached_tokens`.

For whole-repo / whole-corpus demos the "new turn" is a single large user
content block (text parts, or uploaded files via the Files API for very large
PDFs/Word).

---

## 2. `leviathan` components to touch (paths under `src/`, `manifests/`)

| Area | Files (indicative) | Change |
|---|---|---|
| Provider | `src/providers/generic_openai.cpp`, `src/core/provider.hpp` | SubQ provider row: base URL `https://api.subq.ai/v1`, model `subq-savant-1.4`, context window 4,000,000, Savant constraints (omit temperature; never send `reasoning_effort: none`), `response_format` json_schema passthrough, `prompt_cache_key`, cached-token parsing from `usage.prompt_tokens_details.cached_tokens`, 429 retry/backoff. |
| Context assembly | `src/core/agent_prompts.cpp`, `src/economy/compaction.hpp`, `src/core/types.hpp` | `context: contextmax` mode: compaction/trim disabled, no `history_cap` windowing, full result bodies in history, 4M budget check before send, stable-prefix ordering, per-session cache key. |
| Decision layer | new `src/decisions/` (client + policy), wired in `src/core/agent*.cpp` | `SubqSnapClient` (`POST /v1/systemone`), typed question builders, decision log, policy hooks: turn gate, loop/stall gate, approval gate, dispatch `choice`, evidence-sufficiency `noul`, eval `score`. |
| Context meter / footer | `src/ui/model/*`, footer instrument | Show `prompt_tokens / 4M`, cached share, per-turn latency/cost, Snap verdicts. |
| Manifests | `manifests/agents/*` | `context: contextmax`, Snap gate policies, Savant primary model for the demo agents. |
| Dumps | dev dump (`CORTEX_DEV_MODE=1`) | Add `context-report.json`: prompt/cached tokens per turn, decisions with probabilities, phase timings. |

Nothing here is claimed done yet; [`PLAN.md`](contest/PLAN.md) sequences the work and
Commits in `agent-lib-cpp` (mirrored on this fork) track the actual state.

### Decision layer contract (planned)

Request:

```json
{
  "model": "subq-snap-1.3",
  "state": "<full state: transcript slice or current turn/action>",
  "questions": {
    "gate": {
      "type": "noul",
      "instructions": "Is the agent's work finished for the operator's ask?",
      "criteria": {
        "true": "The ask is fully answered and verified; no further action needed",
        "false": "Work remains or the final answer is not yet grounded"
      }
    }
  }
}
```

Response handling: `answers.gate.noul` ∈ [0,1]; compare to manifest-declared
threshold (`0.5` default, per-gate override); log `{model, question, type,
answer, probability, confidence, latency_ms}` into the transcript as a
`<system>`/decision record the operator can inspect. Snap failures are
fail-closed to the existing deterministic path — the harness never blocks on a
decision-model outage.

### Rate / capacity budget (SubQ defaults, per org)

| Limit | Savant 1.4 | Snap 1.3 |
|---|---|---|
| Requests/min | 250 | 1,200 |
| Tokens/min | 5.5M | 6M |
| Input tokens/min | 5M | 6M |
| Output tokens/min | 500K | 6M |
| Concurrent requests | 10 | 100 |
| Concurrent input tokens | 5M | 6M |
| Limit pool | separate (exact model ID) | separate |

Consequence for 4M demos: **one 2M-token request in flight ~= 40% of the
concurrent-input limit** — run large evals sequentially or with a small pool,
not as a fan-out. Use exact model IDs (not `-latest` aliases) to stay in the
separate pool. On 429: exponential backoff + jitter, no `Retry-After` header.

### Savant parameter rules

- `temperature`: omit (or `1`); any other value → `400`.
- `reasoning_effort`: `low | high | max` (default `high`); `none` → `400`.
- Structured outputs: `response_format: {type: "json_schema", json_schema: {name, strict, schema}}` (Chat Completions) or `text.format` (Responses).
- File inputs: inline `file_data` base64 (≤25 MiB request incl. overhead) or `POST /v1/files` (`file_id`, 50 MiB/file). Text formats are inline on Chat Completions; Responses inline accepts PDF/images only, other text formats need `file_id`.
- Prompt caching: same `prompt_cache_key` or `x-session-id` per session.
- 4M tokens is a model limit, not a target: stay ≤ ~3.5M to leave room for
  reasoning output (reasoning bills as output, part of `completion_tokens`).

---

## 3. Contextmax mode vs baseline mode

Both run in the same harness so the comparison isolates the context policy,
not the protocol/tools:

| Dimension | Contextmax (Savant 4M) | Baseline A — retrieval | Baseline B — compacted history |
|---|---|---|---|
| Prompt | Whole workspace/history in one request | Query → top-k chunks (grep/BM25/embeddings) → prompt | Same harness, `runtime.trim`/compaction defaults on |
| What's lost | Nothing | Tail of every file/corpus except top-k; cannot prove absence | Exact strings and early-turn evidence via elision/summaries |
| Cache | Append-only stable prefix | Rebuilt per query | Mutated history → weak cache reuse |
| Instruments | `prompt_tokens`, `cached_tokens`, latency, cost | same + retrieval recall as an upper bound | same + elided-byte count |

The retrieval baseline reports the number of tokens it actually fed the model —
so "smaller context" is honest, and the failure is attributable to what was
dropped, not to a weaker prompt.

---

## 4. Demos → harness features mapping

| Demo | Needs in `leviathan` | Entry category |
|---|---|---|
| Whole-Repo X-Ray | contextmax mode, large single-request input, structured output, cache stats, TUI/headless runner | Best Coding Application |
| The Uncompacted Agent | contextmax mode, full-body history, dev dump SoT, long-horizon task, Snap turn/loop gates | Best Agent Workflow / Grand |
| Contradiction Finder | large corpus request (text or Files API), structured output with citations | Best Document Intelligence |
| Snap Control Plane | Snap client + decision log + TUI surfacing of probabilities | Best Agent Workflow |

## 5. Failure modes to design against

- **Silent truncation regressions.** The existing "cardinal sin" from the
  harness history: history results capped at ~2KB. Contextmax mode must assert
  full bodies in the sent request and in the dump.
- **Savant parameter rejects.** Temperature ≠ 1 / reasoning `none` → 400;
  provider must not send them, and must surface the error body verbatim.
- **429 / model busy.** Backoff+jitter, per-request pacing for large prompts;
  never retry-storm a 2M request.
- **Request time/size limits.** 25 MiB inline cap; use Files API or a smaller
  snapshot; measure and document the actual token count.
- **Reasoning output budget.** `max_tokens` / `max_output_tokens` must leave
  headroom; reasoning tokens count as output and eat into the response cap.
- **Fake success.** Every demo claim is backed by a committed run artifact
  (dump + report), not a screenshot alone.
