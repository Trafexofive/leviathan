# CORTEX 4M

**The uncompacted agent harness for [SubQ Savant](https://subq.ai).**

A context-native agent runtime where a whole repository, an entire agent
session, or a document corpus stays in **one 4M-token request** — no chunking,
no retrieval, no summarization — and **SubQ Snap** (the decision model) steers
the runtime's gates, routing and loop detection instead of hard-coded
heuristics.

> **Status:** competition scaffold (2026-12-15). Building for
> [The Contextmaxxing Competition](https://subq.ai/contextmax) — deadline
> **Fri 2026-12-18 23:59 PT** (Sat 2026-12-19 08:59 UTC+1).
> Results and demo assets land here as they are produced.

---

## How this project uses SubQ Savant (required by the contest)

The *core long-context work* runs on Savant in one request per task:

| Where | Model | What goes in the one request | Why it has to be 4M |
|---|---|---|---|
| **Repo X-Ray** | `subq-savant-1.4` | The entire repository snapshot (all source files, pinned commit) | Exhaustive cross-file questions: every entrypoint/auth path, every unguarded route, "prove no other occurrence". Retrieval selects top-k and cannot prove absence. |
| **The Uncompacted Agent** | `subq-savant-1.4` | The full agent lifetime: harness, prompts, every `<action>`/`<result>` pair at full body, every thought | Forensic recall of exact early-turn evidence after hundreds of tool calls. Summaries/compaction destroy exact strings and the original reasoning trail. |
| **Contradiction Finder** | `subq-savant-1.4` | Hundreds of documents (one corpus, one request) | Cross-document contradictions require seeing both statements at once; chunk-then-retrieve destroys the linkage. |

Integration facts:

- **Base URL:** `https://api.subq.ai/v1` (OpenAI-compatible Chat Completions and Responses).
- **Model:** `subq-savant-1.4` — 4M-token context, text + images in, text out, always reasons.
- **Prompt caching:** append-only context assembly with a stable prefix and a per-session `prompt_cache_key` so every next turn reuses the cached prefix (`usage.prompt_tokens_details.cached_tokens`).
- **Constraints honored by the harness:** Savant samples at temperature `1` only (we omit `temperature`), reasoning effort `low|high|max` (never `none`), structured outputs via `response_format: json_schema`, large static inputs via inline base64 or the Files API.
- Other models are used only for non-long-context side work; Savant does the long-context work.

### SubQ Snap (the runtime's decision layer)

`subq-snap-1.3` — the 384K-context decision model at `POST /v1/systemone` —
answers typed questions with probabilities (`noul` yes/no, `choice`, `score`).
The harness uses it as a cheap reflex layer inside the agent loop: turn gate
(finalize vs continue), loop/stall detection, tool approval gates, sub-agent
dispatch/routing, and eval judging. Every decision is logged with its
probability and confidence. See [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md).

---

## What is in this repo

| Path | What |
|---|---|
| [`docs/`](docs/) | Competition brief, thesis, architecture, demos, evals, plan, submission and launch-post drafts |
| [`evals/`](evals/README.md) | Long-context evaluation scenarios + data schema (same-harness baselines: full context vs retrieval vs compacted history) |
| [`scripts/`](scripts/README.md) | Runners, data packaging, reporting (to be implemented) |
| [`demo/`](demo/README.md) | Demo recordings/screenshots index and repro commands |
| [`assets/`](assets/README.md) | Logos, diagrams, captured artifacts |
| [`runs/`](runs/) | Raw eval outputs (gitignored, kept locally) |

The harness itself — **CORTEX MK3** (`cortex-mk3`, C++17 runtime, XML
containment protocol, inkcell TUI, tools, sub-agents, providers, sessions) —
lives in [`Trafexofive/agent-lib-cpp`](https://github.com/Trafexofive/agent-lib-cpp).
Competition features (Savant provider row, `contextmax` mode, Snap decision
layer) are developed there; this repository is the competition entry package:
scenarios, baselines, measurements, docs and submission.

Starting points:

1. [`docs/COMPETITION.md`](docs/COMPETITION.md) — rules, prizes, judging, exact checklist.
2. [`docs/THESIS.md`](docs/THESIS.md) — why this is contextmaxxing and why a small-context + retrieval setup cannot match.
3. [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — how Savant + Snap plug into `cortex-mk3`.
4. [`docs/DEMOS.md`](docs/DEMOS.md) — the flagship demonstrations.
5. [`docs/PLAN.md`](docs/PLAN.md) — the 72-hour execution plan.
6. [`docs/SUBMISSION.md`](docs/SUBMISSION.md) — entry form, X post, checklist.

---

## Quickstart

> Filled in as the `cortex-mk3` integration lands. Target shape:

```bash
# 1. build + install the harness (agent-lib-cpp)
git clone git@github.com:Trafexofive/agent-lib-cpp.git
cd agent-lib-cpp && make -j"$(nproc)" install   # → ~/.local/bin/cortex-mk3

# 2. SubQ credentials
export SUBQ_API_KEY=...

# 3. one-request repo audit with Savant 4M
cortex-mk3 --provider subq --model subq-savant-1.4 \
  --contextmax --ephemeral --no-session \
  run -p 'audit repo path=. question="list every auth path and any unguarded route"'
```

(Exact flags settle during implementation; the currently working harness
quickstart is in the [agent-lib-cpp README](https://github.com/Trafexofive/agent-lib-cpp).)

---

## Competition

- Contest: **The Contextmaxxing Competition** — <https://subq.ai/contextmax>
- Official rules: <https://subq.ai/contextmax/rules>
- Prizes: $20,000 Grand Prize · $5,000 Best Coding Application · $5,000 Best
  Document Intelligence · $5,000 Best Agent Workflow · $5,000 Most Viral
- Judging: use of long context · technical execution · usefulness · originality
- Entry needs: public repo with a README explaining Savant use + an X post
  (repo link, demo, `@subquadratic`, `#BuiltWithSavant #contest`) + the entry form.

## License & credits

Repository contents: [MIT](LICENSE).

Built on **CORTEX MK3** (`cortex-mk3`, [agent-lib-cpp](https://github.com/Trafexofive/agent-lib-cpp)),
the author's own C++17 agent runtime. Selected third-party open-source
dependencies are credited in the harness repository.

```
GODSPEED
```
