# LEVIATHAN: Contextmaxxing entry

Moved out of the README on 2026-12-20 unchanged, so the README describes the harness and this file holds the
competition material: how LEVIATHAN uses SubQ Savant and Snap, the commands, the measured demos and the links.

LEVIATHAN keeps a whole repository, a full agent session lifetime, or a document
corpus in view instead of designing around eviction: the default agent runs
`subq-savant-1.4` (4M tokens), a contextmax manifest disables trim/compaction,
and files are pinned into `<pinned_context>` via `context_pin`. SubQ Snap
(`subq-snap-1.3`, `POST /v1/systemone`) powers `context_discover`, which decides
which files to pin for a task using typed `noul` probabilities and falls back
deterministically when Snap is unavailable.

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
> See [`docs/SAVANT_USAGE.md`](SAVANT_USAGE.md).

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

## Configure SubQ


```bash
export SUBQ_API_KEY=...          # or keep it in ~/.config/zsh/secrets.zsh
leviathan config set provider subq
leviathan config set model subq-savant-1.4
# current local config: provider=subq, model=subq-savant-1.4
```

Config lives in `~/.config/leviathan/config`. The SubQ key is only read from the
environment (or the discovery tool parses `~/.config/zsh/secrets.zsh` without
executing it); never commit keys.

## Pin-set discovery (offline or live Snap)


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
ok    leviathan binary found — /home/mlamkadm/.local/bin/leviathan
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

See [`evals/README.md`](../evals/README.md) for full commands/sample outputs and
[`demo/TRANSCRIPT.md`](../demo/TRANSCRIPT.md) for an honest offline demo transcript.

## Evals & demo

| Path | What |
|---|---|
| [`evals/contextmax_efficiency.py`](../evals/contextmax_efficiency.py) | deterministic offline full-repo vs discovery pin-set token/file/coverage estimate |
| [`evals/snap_smoke.py`](../evals/snap_smoke.py) | offline Snap codec (`noul`/`choice`/`score`) + mocked live discovery + fallback test |
| [`evals/context_smoke.py`](../evals/context_smoke.py) | offline binary/source/manifest/protocol/discovery/unit-test gate |
| [`evals/contextmax-agent/agent.yml`](../evals/contextmax-agent/agent.yml) | contextmax manifest fixture: SubQ Savant primary, trim/compaction disabled |
| [`evals/README.md`](../evals/README.md) | commands + sample outputs; existing live eval harness notes (`scripts/eval.sh`, `scripts/eval_compaction.sh`) |
| [`demo/VIDEO_SCRIPT.md`](../demo/VIDEO_SCRIPT.md) | 2-minute video storyboard with exact steps/timings for the operator to record |
| [`demo/TRANSCRIPT.md`](../demo/TRANSCRIPT.md) | real offline transcript (no fabricated live model output) |
| [`demo/DEMO2_UNCOMPACTED.md`](../demo/DEMO2_UNCOMPACTED.md) | live Savant uncompacted 10-turn task + forensic follow-up (5/5 exact recovery) |
| [`demo/DEMO3_CONTRADICTION.md`](../demo/DEMO3_CONTRADICTION.md) | live Savant whole-corpus contradiction sweep (12/12 planted pairs, recall 1.0, precision 1.0) |
| [`demo/DEMO4_SNAP.md`](../demo/DEMO4_SNAP.md) | live Snap (`subq-snap-1.3`) context_discover decisions (probabilities 0.9716 / 0.9034) |
| [`demo/WHOLE_REPO_XRAY.md`](../demo/WHOLE_REPO_XRAY.md) | live Savant whole-repo one-request X-Ray (~1.74M prompt tokens) |
| [`docs/SAVANT_USAGE.md`](SAVANT_USAGE.md) | precise Savant + Snap usage, parameter rules, rate limits, implemented vs planned |
| [`docs/SUBMISSION_CHECKLIST.md`](SUBMISSION_CHECKLIST.md) | entry form fields, X post, video/repo checks, evidence paths, gaps/owners |
| [`docs/X_POST.md`](X_POST.md) | X post drafts (main 258 chars; weighted 242 on X) + char-count snippet |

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
- Working brief: [`docs/COMPETITION.md`](COMPETITION.md)
- Submission checklist: [`docs/SUBMISSION_CHECKLIST.md`](SUBMISSION_CHECKLIST.md)

Entry requires: public repo with README explaining Savant use + X post (repo
link, demo video or screenshots, `@subquadratic`, `#BuiltWithSavant` `#contest`)
+ entry form.
