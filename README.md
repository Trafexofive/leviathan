# LEVIATHAN

**The uncompacted agent harness for [SubQ Savant](https://subq.ai).**

A context-native agent runtime where a whole repository, an entire agent
session, or a document corpus stays in **one 4M-token request** — no chunking,
no retrieval, no summarization — and **SubQ Snap** (the decision model) steers
the runtime's gates, routing and loop detection instead of hard-coded
heuristics.

Built on **CORTEX MK3** (`cortex-mk3`) — a C++17 agent runtime with an XML
containment protocol, tools, sub-agents, sessions and the inkcell TUI. This
repository is the competition fork of
[`Trafexofive/agent-lib-cpp`](https://github.com/Trafexofive/agent-lib-cpp): the
harness source plus the entry package (thesis, scenarios, evals, demos,
submission).

> **Status:** competition build (2026-12-15) for
> [The Contextmaxxing Competition](https://subq.ai/contextmax) — deadline
> **Fri 2026-12-18 23:59 PT** (Sat 2026-12-19 08:59 UTC+1).
> The harness is working; the SubQ integration, evals and demo numbers land on
> this branch as they are produced (see [`docs/PLAN.md`](docs/PLAN.md)).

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

## Repository map

| Path | What |
|---|---|
| `src/` | `cortex-mk3` runtime: core agent loop, XML protocol parser, providers, tools, feeds, sessions, inkcell UI, CLI |
| `manifests/` | Agents, harness tiers, tools, system/persona prompts |
| `Makefile`, `main.cpp`, `server_main.cpp` | Build system and entrypoints |
| `docs/protocol/CANON.md` | MK3 Agent Protocol authority |
| [`docs/COMPETITION.md`](docs/COMPETITION.md) | Rules, prizes, judging, exact checklist |
| [`docs/THESIS.md`](docs/THESIS.md) | Contextmaxxing thesis and inverted invariants |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Savant + Snap integration surfaces in the harness |
| [`docs/DEMOS.md`](docs/DEMOS.md) | Flagship demonstrations (repo x-ray, uncompacted agent, contradiction finder, Snap control plane) |
| [`docs/EVALS.md`](docs/EVALS.md) | Evaluation protocol and baselines |
| [`docs/PLAN.md`](docs/PLAN.md) | 72-hour execution plan |
| [`docs/RESEARCH.md`](docs/RESEARCH.md) | SubQ API facts (models, limits, params, caching) |
| [`docs/SUBMISSION.md`](docs/SUBMISSION.md) | Entry form answers + checklist |
| [`docs/LAUNCH_POST.md`](docs/LAUNCH_POST.md) | X and LinkedIn drafts |
| [`docs/CONTEXTMAXXING.md`](docs/CONTEXTMAXXING.md) | Harness work items for this track |
| [`evals/`](evals/README.md) · [`scripts/`](scripts/README.md) · [`demo/`](demo/README.md) · [`assets/`](assets/README.md) | Scenarios, runners, captures (scaffold) |

The rest of this README documents the harness itself.

---

## CORTEX MK3 — what it is

**Production agent runtime + inkcell-native TUI.**
XML protocol harness, multi-provider LLM backends, sandboxed tools, sub-agents,
sessions — daily-driven as `cortex-mk3`.

| | |
|--|--|
| **Binary** | `cortex-mk3` (CLI + experimental/inkcell TUI) |
| **Protocol** | MK3 Agent Protocol v3 — [`docs/protocol/CANON.md`](docs/protocol/CANON.md) |
| **UI** | inkcell App (`src/ui/`) — hub + chat instrument |
| **Version** | v3.1.x (`cortex-mk3 version`) |

CORTEX is a **containment harness for LLMs**, not a chat wrapper:

1. **Protocol** — model emits `<action>` / `<thought>` / `<response final="true">`; runtime injects `<result>`. Bare prose does not finish a turn.
2. **Tools & sub-agents** — exec, fs, grep, list, tree, ask_tool, `wait`/`join`, delegated agents (`type="agent"`).
3. **inkcell TUI** — hub (home / sessions / manifests / tools / settings) + chat with live footer instrument, Ctrl-O body views (stream · compact · canvas).
4. **Sessions & dumps** — JSON sessions under `~/.cortex/`; dev dumps for autopsy when `CORTEX_DEV_MODE=1` or Settings → dev mode / `/export-dump`.

Product UI lives in **`src/ui/`** (inkcell). Legacy `src/tui` is oracle-only (`--tui legacy` if present).

### Quick start (harness)

```bash
# build + install (user bin)
make -j"$(nproc)" install
# → ~/.local/bin/cortex-mk3

# interactive TUI (default inkcell / experimental)
cortex-mk3
cortex-mk3 -m default                    # agent under manifests/agents/
cortex-mk3 --provider opencode-go --model deepseek-v4-flash

# headless one-shot (for scripts / dumps)
CORTEX_DEV_MODE=1 cortex-mk3 --ephemeral --no-session \
  --provider opencode-go --model deepseek-v4-flash \
  run -p 'list path=. max_entries=20'
# dumps → ~/.cortex/dev/<session>/  (history.md iterations.md protocol.md raw.md)
```

**Providers:** deepseek · openrouter · xai / x-ai · openai-codex · groq · zen · opencode / opencode-go · together · fireworks · nvidia · ollama · ollama-cloud · llamacpp · …

Keys via env (`DEEPSEEK_API_KEY`, `OPENCODE_API_KEY`, `OPENROUTER_API_KEY`, `OLLAMA_API_KEY`, …) or pi auth store (`~/.pi/agent/auth.json` for xAI OAuth).

> SubQ provider row (`subq-savant-1.4` / `subq-snap-1.3`) is the work in progress
> of [`docs/PLAN.md`](docs/PLAN.md) Phase 1.

### Layout

```
src/
  core/         Agent loop, prompts, manifests, session dump, sub-agents
  protocol/     Streaming XML parser
  providers/    OpenAI-compatible clients (DeepSeek, OpenRouter, xAI, OpenCode, …)
  tools/        Built-ins (exec, list, grep, fs_*, sleep, ask_tool, …)
  feeds/        Context feeds
  session/      Persistence
  ui/           inkcell product (app · scenes · chat · model · theme · gfx)
  cli/          Flags, run, serve, completions

manifests/
  agents/       Launchable agents (default, coder, …)
  harness/      Protocol harness text (CANON projection)
  tools/        Script tools (e.g. tree)
  system/ persona/

docs/
  protocol/CANON.md
  CONTINUITY/           session checkpoints for long grinds
  AUDITS/REPORTS/       dump autopsies
  tui-qol/              chat/footer design notes
```

### Protocol (short)

Authority: **[`docs/protocol/CANON.md`](docs/protocol/CANON.md)**.

```xml
<thought>…</thought>
<action type="tool" name="list" id="a1" mode="sync">{"path":"src","max_entries":30}</action>
<!-- runtime --><result id="a1" ok="true" ms="1.2" bytes="400">…full body…</result>
<response final="true">…operator-facing answer…</response>
```

| Rule | |
|------|--|
| Final | only `<response final="true">` |
| Results | runtime-only; model never forges `<result>` |
| History SoT | tool/sub-agent bodies stay **full** in history (UI may truncate paint) |
| Sub-agents | prefer `mode="sync"`; hollow `{}` agent bodies are rejected |
| Join | `wait` / `join` tool — not `sleep` as await |

### TUI cheatsheet

| | |
|--|--|
| **Hub** | `m` dashboard · section keys on home · Enter launch |
| **Chat** | Enter send · S-Enter newline · Esc composer↔timeline |
| **Cancel** | Ctrl-C stop turn (then quit if idle) |
| **Views** | **Ctrl-O** stream → compact → canvas |
| **Footer pane** | Ctrl-F live · sess · eng |
| **Dev dumps** | Settings → DEV MODE, or `CORTEX_DEV_MODE=1` |

Footer (live): RUNNING badge · NOW line · context pressure bar · turn/iter/tools/stream/hist · last/open · panes.

### Build / test / install

```bash
make -j"$(nproc)"              # cortex-mk3
make install                   # ~/.local/bin/cortex-mk3 (+ leviathan → cortex-mk3 link)
make test-parser test-ui-model test-chat-scene
make test-protocol             # fixture suite when available
```

`leviathan` is the MK4 alias for the runtime binary; the full identifier rename
lands after the contest (see [`docs/decisions/0003-rebrand-leviathan.md`](docs/decisions/0003-rebrand-leviathan.md)).

inkcell is a sibling checkout (`../inkcell` or `INKCELL_ROOT`).

### Continuity & dumps

Long sessions leave checkpoints under `docs/CONTINUITY/`.
Operator dump autopsies: `docs/AUDITS/REPORTS/`.

```bash
# after a headless turn with CORTEX_DEV_MODE=1
ls -td ~/.cortex/dev/*/ | head -1
# history.md · iterations.md · protocol.md · raw.md
```

### Status

Active branch work targets a **daily-driver** harness: honest protocol export,
full result SoT in history, inkcell chat instrument, sub-agent join, and the
contextmax/Snap track described above. See [`TODO.md`](TODO.md) for the live
backlog and `docs/CONTINUITY/*-checkpoint.md` for open ROI.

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

CORTEX MK3 (`cortex-mk3`) is the author's own C++17 agent runtime
([`Trafexofive/agent-lib-cpp`](https://github.com/Trafexofive/agent-lib-cpp));
this repository is its competition fork. SubQ Savant and SubQ Snap are
third-party models provided by Subquadratic (<https://subq.ai>). Other
third-party dependencies are credited in the build files.

```
GODSPEED
```
