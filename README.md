# LEVIATHAN

**A context-first agent harness for long-running coding work — C++17, inkcell-native,
built for SubQ Savant's 4M-token context window with SubQ Snap as the pin-set decision layer.**

LEVIATHAN is a C++17 agent runtime and terminal interface built around a simple
goal: give an agent enough durable context to do real work. It keeps tool
results, sub-agent work, session history and operator-visible reasoning inside a
controlled protocol loop instead of relying on a chat wrapper. The provider
layer is replaceable, agents/tools/workflows are loaded from YAML manifests,
and runtime behavior is configurable per agent — useful today and more capable
as model context windows grow.

LEVIATHAN keeps a whole repository, a full agent session lifetime, or a document
corpus in view instead of designing around eviction: the default agent runs
`subq-savant-1.4` (4M tokens), a contextmax manifest disables trim/compaction,
and files are pinned into `<pinned_context>` via `context_pin`. SubQ Snap
(`subq-snap-1.3`, `POST /v1/systemone`) powers `context_discover`, which decides
which files to pin for a task using typed `noul` probabilities and falls back
deterministically when Snap is unavailable.

Built as **LEVIATHAN** — the author's C++17 inkcell-native agent harness
(continued from the earlier `agent-lib-cpp` codebase), carrying the runtime
source plus the competition entry package (docs, offline evals, demo scripts,
submission checklist). A public hackathon is a proof context for the harness,
not its architecture or identity.

## What it provides

- **Contained agent loop** — structured XML protocol (attribute-first scalar
  args, JSON/XML/text bodies), runtime-owned tool results (model cannot forge
  `<result>`), explicit `<response final="true">` or terminal action
  `final="true"` completion, bounded iteration, retry/completion policies,
  autonomous no-stoppage continuation with stall escalation/backoff/tier switch,
  live steering and cooperative cancel.
- **Multi-provider support** — OpenAI-compatible backends, SubQ Savant/Snap,
  local models and hosted providers through a shared `ILlmProvider` interface
  and provider factory. Includes **Anthropic Claude** (subscription OAuth from
  pi auth or ANTHROPIC_API_KEY; native Messages streaming/usage) and **Google
  Gemini** (AI Studio OpenAI-compatible endpoint via GEMINI_API_KEY with daily
  quota).
- **Tools and sub-agents** — shell/filesystem/search/context tools, background
  exec sessions (`exec background` + `exec_output`/`exec_kill`/`exec_sessions`),
  multi-file `apply_patch`, named `context_yank` (``${yank_name}`` repaste),
  `plan_todo`, `context_status`/`context_compact`, self-manifest CRUD
  (`manifest_self`), local manifest VCS/disaster recovery (`manifest_vcs`), and
  validate-first hot reload (`manifest_reload`); feeds, delegated manifests,
  `session_bundle`/`context_analyze` + `harness-analyst` 4M audit agent, async
  partial tool-result streaming, sandbox policy + process-mode bubblewrap OS
  confinement for exec (ro root, rw workspace/allowed binds, private /tmp,
  optional network namespace).
- **Manifest-driven configuration** — providers, models, prompts, tools,
  sub-agents, workflows, limits, money cap, sandbox and context behavior in YAML
  with multi-root PROD/lab discovery, package import/export/archive and a
  structured agent-config editor.
- **Configurable context policy** — trim/compaction toggles, profiles,
  triggers/cooldowns, pin/unpin/peek, archive-first elision, ctx:// refs; or a
  contextmax profile that disables both for uncompacted 4M-token sessions.
- **Persistent sessions** — resumable sessions, fork lineage (`forked_from`),
  nested sub-agent tree, per-CWD or global prompt history, ui_prefs, exports.
- **Terminal interface** — full-bleed inkcell hub (Home/Sessions/Manifests/
  Tools/Relics/Feeds/Workflows/Evals/Settings) + chat instrument (progressive/
  classic snapshot streaming modes; **Outline**, **Inspector** and **Agent** views
  and a context map beside the stream; customizable command palette
  (Settings·PALETTE: width/height/rows/density/match/backdrop/hints/animation);
  block operators; stacked slash/arg completion; animated contextual help).
  Evals page browses cases/scenarios/results/scripts/docs with kind filters,
  tinted scrollable preview and yank/refresh keys.
- **Operator controls** — `/doctor`, `/stats`, `/cost`, `/budget`, `/context`,
  `/compact`, `/trim`, `/pin`, `/peek`, `/refs`, `/new`, `/undo`, `/redo`,
  `/expand`, `/ask --refs`, `/voice`, `/debug`, settings with live runtime
  module toggles, CLI `sessions`/`manifest`/`voice`/`serve`.
- **Server mode S1** — folded `leviathan serve` with REST `/api/v1/self`,
  sessions CRUD/prompt/stream/cancel, real-time chunked SSE streaming (bounded
  queues, disconnect abort), OpenAI-compatible `/v1/chat/completions` (unique
  chatcmpl ids), constant-time bearer/`X-Api-Key` auth, explicit CORS allowlist
  (wildcard opt-in), body/frame caps, plus `/ws/v1` (hello/welcome, attach+since
  replay, async prompt worker, bounded queue, steer/cancel, idempotency,
  fan-out; disconnect cancels active turns/queues).

> **Competition:** [The Contextmaxxing Competition](https://subq.ai/contextmax)
> · rules: <https://subq.ai/contextmax/rules> · deadline **Fri 2026-12-18 23:59 PT**
> (**2026-12-19 07:59 UTC**). Prizes: $20k Grand, $5k Best Coding Application,
> $5k Best Document Intelligence, $5k Best Agent Workflow, $5k Most Viral.
> Judging: use of long context, technical execution, usefulness, originality.
> Verified binary snapshot: `~/.local/bin/leviathan`, rebuilt from this tree during the 2026-12-17 sprint; run `make install` after pulling.

---

## How this project uses SubQ Savant (required by the contest)

**Savant is the runtime's long-context model, not a side call.**

| Surface | Implementation (verified in source/binary) |
|---|---|
| Provider | `subq` provider in `src/providers/generic_openai.hpp` (`subqConfig()`): base URL `https://api.subq.ai/v1`, key env `SUBQ_API_KEY`, default model `subq-savant-1.4` |
| 4M context | `knownContextWindow()` returns `4,000,000` for `subq-savant-1.4` / `-latest` / `-free`; the footer context meter uses it |
| Default agent | `manifests/agents/default/agent.yml` primary + fallback = `subq` / `subq-savant-1.4`, `max_tokens: 65536` |
| Savant rules | request body always sends `temperature: 1.0`; `top_k` is disabled for SubQ; `reasoning_effort` defaults to `high` |
| Streaming | SSE streaming requests set `stream_options.include_usage: true` for SubQ; provisional action bodies and live partial tool results stream into the TUI |
| Usage | parses `prompt_tokens`, `completion_tokens`, `prompt_tokens_details.cached_tokens`; `/cost` and `/context` show tokens/cached/spend |
| Retry | retryable HTTP/network errors (429, 5xx, rate-limit 413 body) use exponential backoff capped at 120 s |
| Contextmax profile | `evals/contextmax-agent/agent.yml` disables `trim` and `compaction` so the full session lifetime stays in the request; validate with `--dry-run` |
| Pinning | `context_pin` injects a full file under `<pinned_context>` until `context_unpin` (64 KB/entry; `force: true` override); `context_peek` is ephemeral with cycle eviction |
| Snap integration | `manifests-lab/tools/context_discover/` calls `subq-snap-1.3` (`POST /v1/systemone`) with one typed `noul` question per candidate (`pin_f{i}`), state = task + manifest + excerpt; emits a pin tree with priority/probability/token estimate/budget/order; offline heuristic fallback |

**Why the 4M window matters here:** this repository scans to 943 text files,
~6.28 MB, **~1.57M tokens by the discovery tool's `bytes/4` estimate** — it fits
in one Savant request with room for reasoning output. The contextmax profile
does not evacuate history; pinning adds full files as durable workspace context;
the discovery tool prunes a task to a ~60k-token pin set (a ~95% estimate
reduction) without chunking the session. Token figures are byte/4 estimates,
not tokenizer-exact, and are labelled as estimates throughout.

### SubQ Snap (decision model)

`context_discover` — a standalone Python 3 stdlib tool wired as a LEVIATHAN
manifest tool (`manifests-lab/tools/context_discover/tool.yml`) — asks Snap
which candidate files should be pinned for a task. It returns probabilities and
priorities, supports a `--budget-tokens` cap, and falls back to deterministic
heuristics (`mode: offline-fallback`, `fallback_reason` recorded) if Snap errors.
`--strict-live` turns failures into exit code 3. The Snap client handles
`noul` / `choice` / `score` typed responses, 429/5xx backoff + jitter, fail-fast
4xx, and resolves `SUBQ_API_KEY` from env or `~/.config/zsh/secrets.zsh` without
executing it or logging it.

> **Current state, stated plainly:** Savant provider/streaming/usage/contextmax
> configuration, the Python Snap discovery layer, `context_analyze` (offline
> stats + SubQ Snap typed decisions + Savant 4M session audits), `session_bundle`
> and the `harness-analyst` agent are implemented and verified. Automatic Snap
> gates (turn gate / loop-stall / approval / dispatch) inside the C++ agent loop,
> `prompt_cache_key`/session cache headers, and a first-class
> `context: contextmax` manifest keyword remain roadmap — not claimed as working.
> See [`docs/SAVANT_USAGE.md`](docs/SAVANT_USAGE.md).

---

## Why it fits Contextmaxxing

Agent harnesses designed for 100K–200K windows assume scarcity: retrieve top-k,
summarize, trim, elide. A 4M window changes the failure mode from *fitting the
context* to *engineering the agent around an uncompacted context*:

- **Global questions retrieval cannot prove:** exhaustive route/auth maps,
  "prove no other occurrence", change-impact slices, cross-file invariants.
- **Uncompacted forensic memory:** with trim/compaction disabled, every thought,
  action, and full tool-result body remains in the session and request; exact
  early-turn evidence is not replaced by a summary.
- **Pin-set engineering under a budget:** discovery ranks the working set,
  emits a directory tree and pin order, and lets the operator stay under a token
  budget while keeping the full-flavor files available.
- **Auditable decisions:** Snap returns typed probabilities, not free-form text;
  discovery records `selected_by: snap|heuristic`, priorities, and fallback
  reasons. Offline mode reproduces the same pin tree without a network call.

Non-claims: this is not "RAG is dead" for corpora larger than 4M tokens, and the
runtime still offers trim/compaction for cheap short sessions — the default
agent manifest keeps them enabled by design. Contextmax is a configuration
profile plus pinning today.

---

## Quickstart

### Build / install (from source)

```bash
# requires a sibling inkcell checkout (../inkcell or INKCELL_ROOT)
make -j"$(nproc)" install
# → ~/.local/bin/leviathan (plus leviathan-server if built)
```

The installed binary used for the verification excerpts below is
`~/.local/bin/leviathan`. The CMake-free Makefile also defines test targets
(`make test-parser test-ui-model test-chat-scene test-compaction test-context
test-protocol …`) and `make eval` / `make eval-compaction` for live provider
evals (not run as part of this offline verification).

### Configure SubQ

```bash
export SUBQ_API_KEY=...          # or keep it in ~/.config/zsh/secrets.zsh
leviathan config set provider subq
leviathan config set model subq-savant-1.4
# current local config: provider=subq, model=subq-savant-1.4
```

Config lives in `~/.config/leviathan/config`. The SubQ key is only read from the
environment (or the discovery tool parses `~/.config/zsh/secrets.zsh` without
executing it); never commit keys.

### Sign in to Grok

`/login grok` in the chat, or `leviathan login grok`.
It shows an address and a code, so it works over SSH too. The sign-in is kept in
`~/.config/leviathan/auth.json`, renews itself, and goes before `XAI_API_KEY` and
the tokens of pi and the Grok CLI until `/logout grok`. A new provider is a row in
`src/auth/auth_providers.hpp`.

### Run

```bash
# interactive inkcell TUI (hub + chat)
leviathan
leviathan -m default                       # agent under manifests/agents/
leviathan --manifest evals/contextmax-agent/agent.yml   # trim/compaction off

# headless one-shot
leviathan --provider subq --model subq-savant-1.4 \
  --no-session --ephemeral --no-ansi run -p "explain this repo"

# validate config without calling the model
leviathan --provider subq --model subq-savant-1.4 --dry-run run -p "ping"
leviathan --manifest evals/contextmax-agent/agent.yml --dry-run run -p "ping"
```

### Pin-set discovery (offline or live Snap)

```bash
# deterministic offline heuristics (no network, no key)
python3 manifests-lab/tools/context_discover/subq_discover.py \
  --task "fix slash completion arg parsing" --path . --offline --format tree

# budget-constrained flat list
python3 manifests-lab/tools/context_discover/subq_discover.py \
  --task "fix slash completion arg parsing" --path . --offline \
  --budget-tokens 60000 --format list

# live SubQ Snap decision (subq-snap-1.3)
python3 manifests-lab/tools/context_discover/subq_discover.py \
  --task "fix slash completion arg parsing" --path . --live --format json

# manifest-tool mode (JSON in / JSON out)
echo '{"task":"fix slash completion arg parsing","path":".","offline":true,"budget_tokens":60000}' \
  | python3 manifests-lab/tools/context_discover/subq_discover.py
```

Then pin the returned `ordered` paths inside a session with `context_pin`
(`/pin` is the text/block pin command; the tool is `context_pin` with
`{"path": "..."}`), or wire `context_discover` into a manifest tool import as in
`evals/contextmax-agent/agent.yml`.

---

## Proven usage (real command output excerpts)

All excerpts below were produced by running the installed binary / Python tools
offline in this repo; they are not fabricated model outputs. Re-run after edits
— numbers are repo-state dependent.

### 1. Binary + SubQ model listing

```text
$ leviathan version
leviathan v3.1.0
  Build: Dec 17 2026 04:38:48
  Commit: 9f931a2
  Standard: C++17
  Protocol: LEVIATHAN Agent Protocol v3

$ leviathan list --models subq
Models for subq:
  subq-savant-1.4 (SubQ Savant 1.4) — 4M ctx
  subq-savant-latest (SubQ Savant Latest) — 4M ctx
  ...
```

### 2. Validated configs (no live call)

```text
$ leviathan --provider subq --model subq-savant-1.4 --dry-run run -p "test connectivity"
[dry-run] Validating configuration...
  provider: subq
  model:    subq-savant-1.4
  ✓ Provider resolved
  ✓ Harness prompt: manifests/harness/default.md
  ✓ System prompt: manifests/system/default.md
  ✓ Persona prompt: manifests/persona/default.md
  sandbox:  off
  ✓ Configuration valid. Use without --dry-run to execute.

$ leviathan --manifest evals/contextmax-agent/agent.yml --dry-run run -p "contextmax dry run"
[dry-run] Validating configuration...
  provider: subq
  model:    subq-savant-1.4
  ✓ Provider resolved
  ✓ Manifest: .../evals/contextmax-agent/agent.yml
  ✓ Configuration valid. Use without --dry-run to execute.
```

### 3. Discovery pin tree (offline heuristics)

```text
$ python3 manifests-lab/tools/context_discover/subq_discover.py \
    --task "fix slash completion arg parsing" --path . --offline --format tree
PIN TREE — fix slash completion arg parsing
root: .../leviathan | mode: offline | model: heuristic-v1
selected 24 / 80 evaluated (885 scanned) | ~102,734 tokens | 410,906 bytes | budget: unlimited

|-- src/
|   |-- ui/
|   |   |-- chat/
|   |   |   |-- chat_command_catalog.hpp  [HIGH p=0.90] ~6,823 tok · 26.7KB — matched task terms: slash, completion, arg, parsing, co-located (same directory as related file)
...
Recommended pin order (budget: unlimited):
   1. [HIGH  ] src/ui/chat/chat_command_catalog.hpp (~6,823 tok, cumulative ~6,823)
   2. [HIGH  ] src/protocol/parser.cpp (~16,029 tok, cumulative ~22,852)
...
Total pin estimate: ~102,734 tokens (410,906 bytes, 24 files)
```

### 4. Offline efficiency eval (pin set vs naive full repo)

```text
$ python3 evals/contextmax_efficiency.py
CONTEXTMAXXING EFFICIENCY EVAL (offline, deterministic)
full repo scan: 943 text files | 6,276,952 bytes | ~1,569,618 tokens
| Task | Budget | Files (pin/all) | Pin ~tokens | Reduction | Factor | Fits | Term coverage | Dropped |
| fix slash completion arg parsing | 60,000 | 13/943 | ~59,881 | 96.18% | 26.21x | yes | 4/4 | 10 |
| add a new inference provider row | 60,000 | 12/943 | ~42,548 | 97.29% | 36.89x | yes | 3/3 | 0 |
| document manifest lab root discovery | 60,000 | 52/943 | ~59,967 | 96.18% | 26.17x | yes | 5/5 | 28 |
```

### 5. Offline verification gate

```text
$ python3 -m unittest discover -s manifests-lab/tools/context_discover -v
...
Ran 14 tests in 0.511s
OK

$ python3 evals/context_smoke.py
LEVIATHAN OFFLINE CONTEXT / SAVANT SMOKE (no network, no keys)
ok    leviathan binary found — ~/.local/bin/leviathan
ok    --dry-run validates contextmax manifest (trim/compaction off) — exit=0
ok    streaming requests include usage for subq
ok    cached_tokens parsed from usage
...
CONTEXT SMOKE PASS

$ python3 evals/snap_smoke.py
SUBQ SNAP OFFLINE SMOKE (codec + discovery mock, no network)
ok    mock Snap discovery runs in live mode — mode=live
ok    Snap failure falls back offline — mode=offline-fallback
...
SNAP SMOKE PASS
```

See [`evals/README.md`](evals/README.md) for full commands/sample outputs and
[`demo/TRANSCRIPT.md`](demo/TRANSCRIPT.md) for an honest offline demo transcript.

---

## Protocol model

The XML protocol keeps model-visible history explicit; the runtime owns `<result>` blocks:

```xml
<thought>Reasoning and planning.</thought>
<action type="tool" name="list" id="a1" mode="sync">
  {"path":"src","max_entries":30}
</action>
<result id="a1" ok="true" ms="1.2" bytes="400">
  Full runtime result.
</result>
<response final="true">Operator-facing answer.</response>
```

Sessions, archives and dump tooling keep completed work inspectable, while
operators choose whether each kind of history is kept whole, trimmed or
summarized. The protocol authority is [`docs/protocol/CANON.md`](docs/protocol/CANON.md).

## Architecture highlights

- **inkcell TUI (`src/ui/`)** — hub (home / sessions / manifests / tools /
  relics / settings) + chat instrument with live footer (context pressure bar,
  turn/iter/tool/stream/history counters, cost/token state), Ctrl-O body views
  (stream, outline, inspector, agent), contextual help and settings pages.
- **XML containment protocol** — model emits `<thought>`, `<action>`,
  `<response final="true">`; runtime injects `<result>`; model never forges
  results. Session history on disk stays full-body; UI truncation is paint-only.
- **Streaming** — provider SSE streaming; provisional action body streaming and
  live partial tool results upsert into the timeline, then the final result
  replaces the partial event.
- **Context economy & pinning** — trim/compaction profiles (archive-first
  recoverable elision with `ctx://` + `context_peek`), `/trim`, `/compact`,
  `/context`, `/cost`, `/budget`, and `context_pin` / `context_peek` /
  `context_unpin` tools plus `/pin` / `/unpin` / `/peek` / `/refs` commands.
- **Commands & manifests** — builtin slash commands + declarative command
  manifests (`manifests/commands/{plan,review,commit-msg}/command.yml`, schema in
  [`docs/COMMANDS.md`](docs/COMMANDS.md)); agents, harness tiers, tools, personas,
  prompts, workflows, feeds, relics.
- **Multi-root prod/lab policy** — `manifests/` is production-only (default,
  brainstormer, deepsearch agents); experimental/unpolished modules live in
  `manifests-lab/` (coder, generalist, inkcell-builder, live-lab, qa, tui-operator,
  `tools/context_discover`, staged modules). `manifests-lab/` is **opt-in only**
  for global discovery via `--manifest-dir <paths>`, `LEVIATHAN_MANIFEST_DIRS`,
  config `manifest_dirs`, or Settings · Extra Manifest Dirs (never auto-walked);
  an agent may explicitly path-import a lab tool (e.g. default imports
  `context_discover`), shown under that agent in the Manifests tree.
- **Sessions** — JSON sessions under `~/.leviathan/`, `/fork` deep-copy with
  `forked_from`, `/tree` renders fork + sub-agent parent nesting, `/session`,
  per-workspace prompt history, persisted UI preferences.
- **Server mode (S1 REST subset live)** — `leviathan serve` is folded into the
  main binary (also `leviathan-server` wrapper). Live: `/health`,
  `/api/v1/self` capability manifest, `/api/v1/sessions` CRUD +
  prompt/stream/cancel, legacy `/api/v1/agents` aliases, OpenAI-compatible
  `/v1/chat/completions` (provider factory, ephemeral or `X-Session-Id`),
  `/api/v1/providers`, bearer/`X-Api-Key` auth, CORS, clean stop on SIGTERM.
  Minimal `/ws/v1` WebSocket endpoint is live: `hello`/`welcome`, `ping`/`pong`,
  `attach` with `since` replay from bounded per-session `seq` event ring,
  `detach`, async `prompt` worker (`ack`/`turn_started`/`token`/`turn_finished`)
  with `request_id` idempotent ack replay, concurrent `steer`/`cancel`, live
  fan-out to other sockets attached to the same session, and a bounded prompt
  queue (cap 8) drained sequentially.
  Not yet: full snapshot events, REST prompt queue parity, peer federation
  (docs/SERVER_MODE.md S2/S3).
- **Chat block operators** — Esc/timeline selection: `x` delete block(s), `J/K`
  move, `u/U` undo/redo, `Y` yank stable refs, `/ask --refs`, plus `v`/`V`
  pick/range visual selection; `?` is context-sensitive for the selected block.
- **Responsive Home + Manifest/Sessions/Tools/Relics pages** — Home layout
  solver across Tiny/Short/Portrait/M/L/XL; manifest ownership tree on by
  default (`v`, header shows `tree on/flat`), group headers, export (`e`) and
  archive-to-.trash (`d` twice) package actions, CLI `leviathan manifest`
  list/validate/import/export/fork/disable/enable/archive; sessions nest forks
  under parents (`forked_from`); Settings STYLE includes layouts/Arcade etc.
- **Voice surface** — shared STT/TTS abstraction (`src/voice/voice.hpp`,
  docs/VOICE.md): OpenAI-compatible HTTP via curl (Groq free tier or
  self-hosted base URLs), command templates (whisper.cpp/piper), espeak-ng
  fallback; `leviathan voice status|transcribe|speak` and `/voice ...`.

---

## Evals & demo

| Path | What |
|---|---|
| [`evals/contextmax_efficiency.py`](evals/contextmax_efficiency.py) | deterministic offline full-repo vs discovery pin-set token/file/coverage estimate |
| [`evals/snap_smoke.py`](evals/snap_smoke.py) | offline Snap codec (`noul`/`choice`/`score`) + mocked live discovery + fallback test |
| [`evals/context_smoke.py`](evals/context_smoke.py) | offline binary/source/manifest/protocol/discovery/unit-test gate |
| [`evals/contextmax-agent/agent.yml`](evals/contextmax-agent/agent.yml) | contextmax manifest fixture: SubQ Savant primary, trim/compaction disabled |
| [`evals/README.md`](evals/README.md) | commands + sample outputs; existing live eval harness notes (`scripts/eval.sh`, `scripts/eval_compaction.sh`) |
| [`demo/VIDEO_SCRIPT.md`](demo/VIDEO_SCRIPT.md) | 2-minute video storyboard with exact steps/timings for the operator to record |
| [`demo/TRANSCRIPT.md`](demo/TRANSCRIPT.md) | real offline transcript (no fabricated live model output) |
| [`demo/DEMO2_UNCOMPACTED.md`](demo/DEMO2_UNCOMPACTED.md) | live Savant uncompacted 10-turn task + forensic follow-up (5/5 exact recovery) |
| [`demo/DEMO3_CONTRADICTION.md`](demo/DEMO3_CONTRADICTION.md) | live Savant whole-corpus contradiction sweep (12/12 planted pairs, recall 1.0, precision 1.0) |
| [`demo/DEMO4_SNAP.md`](demo/DEMO4_SNAP.md) | live Snap (`subq-snap-1.3`) context_discover decisions (probabilities 0.9716 / 0.9034) |
| [`demo/WHOLE_REPO_XRAY.md`](demo/WHOLE_REPO_XRAY.md) | live Savant whole-repo one-request X-Ray (~1.74M prompt tokens) |
| [`docs/SAVANT_USAGE.md`](docs/SAVANT_USAGE.md) | precise Savant + Snap usage, parameter rules, rate limits, implemented vs planned |
| [`docs/contest/SUBMISSION_CHECKLIST.md`](docs/contest/SUBMISSION_CHECKLIST.md) | entry form fields, video/repo checks, evidence paths, gaps/owners |

**Measured live (artifacts committed):** whole-repo X-Ray (Demo 1), uncompacted
agent forensic Q&A 5/5 (Demo 2), 26-doc contradiction sweep 12/12 recall &
precision (Demo 3), Snap `context_discover` decisions (Demo 4).

**Still pending / roadmap:** retrieval top-k baseline comparisons,
compaction-enabled Demo 2 baseline, full turn/loop gate hooks in the C++ loop,
longer 50–150-tool-call campaigns, and operator-gated video/X/form.

---

## Competition links

- Contest: **The Contextmaxxing Competition** — <https://subq.ai/contextmax>
- Official rules: <https://subq.ai/contextmax/rules>
- SubQ docs: <https://docs.subq.ai> · console API keys: <https://console.subq.ai/api-keys>
- Working brief: [`docs/contest/COMPETITION.md`](docs/contest/COMPETITION.md)
- Submission checklist: [`docs/contest/SUBMISSION_CHECKLIST.md`](docs/contest/SUBMISSION_CHECKLIST.md)

Entry requires: public repo with README explaining Savant use + X post (repo
link, demo video or screenshots, `@subquadratic`, `#BuiltWithSavant` `#contest`)
+ entry form.

---

## Limitations & roadmap

- No `context: contextmax` manifest keyword yet — use the disable-trim/compaction
  configuration profile (`evals/contextmax-agent/agent.yml`); default agent
  still trims/compacts at 30k tokens.
- No `prompt_cache_key` / `x-session-id` header yet; cached tokens are parsed if
  the provider returns them.
- Snap gates are not wired into the C++ agent loop; Snap is integrated through
  the Python discovery tool (manifest tool + CLI).
- `thinking_level` is a prompt hint; API `reasoning_effort` defaults to `high`
  for SubQ (not mapped from manifest yet).
- SubQ pricing row is absent from `src/core/cost.hpp`; tokens/cached are tracked
  and SubQ is currently free, so `/cost` shows `$0`.
- No automatic whole-repo prompt packing yet: use discovery + pinning/attach.
- Server mode S1 subset is live (REST sessions API + /ws/v1 with hello/welcome, attach/replay, async prompt streaming, queue, steer/cancel, idempotency, fan-out); full actor snapshots/peer federation pending.
- `/tree` renders fork/subagent relationships; full interactive branch switching
  is a follow-up.

---

## Repository map

| Path | What |
|---|---|
| `src/` | runtime: agent loop, XML protocol parser, providers, tools, feeds, sessions, server, inkcell UI, CLI |
| `manifests/` | production manifests: agents (default, brainstormer, deepsearch), harness, system, persona, tools, commands |
| `manifests-lab/` | experimental/lab modules + `tools/context_discover` (SubQ Snap pin-set discovery) |
| `evals/` | offline eval scripts, contextmax manifest fixture, live eval cases |
| `demo/` | 2-min video script + honest offline transcript |
| [`docs/`](docs/README.md) | architecture, commands, protocol, Savant usage; contest entry, plans, audits and dev notes in their own folders |
| `scripts/` | live eval runners (`eval.sh`, `eval_compaction.sh`), QA scripts |
| `tests/` | protocol fixtures, integration/harness tests, real-scenario runner |
| `Makefile`, `main.cpp`, `server_main.cpp` | build system + CLI/server entrypoints |

---

## License & credits

Repository contents: [MIT](LICENSE).

LEVIATHAN is the author's own C++17 agent runtime; earlier it lived at
`Trafexofive/agent-lib-cpp` and this repository is its active release home. SubQ Savant and SubQ Snap are
third-party models provided by Subquadratic (<https://subq.ai>). Other
third-party dependencies are credited in the build files. ASCII protocol from
`docs/protocol/CANON.md` remains the protocol authority.

```
GODSPEED
```
