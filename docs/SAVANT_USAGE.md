# How LEVIATHAN uses SubQ Savant and Snap

Last verified against source + installed binary: 2026-12-17 (`leviathan v3.1.0`,
build `Dec 17 2026 04:38:48`, commit `9f931a2`). This document separates what is
implemented and verified from what is planned, so the README and submission
claims stay grounded.

---

## 1. Savant (`subq-savant-1.4`, 4M-token context)

### Provider wiring (implemented)

| Item | Where | Behavior |
|---|---|---|
| Provider preset | `src/providers/generic_openai.hpp` `subqConfig()` | name `subq`, base URL `https://api.subq.ai/v1`, key env `SUBQ_API_KEY`, default model `subq-savant-1.4`, API mode `chat-completions` |
| 4M context window | `src/providers/generic_openai.cpp` `knownContextWindow()` | `subq-savant-1.4`, `subq-savant-latest`, `subq-savant-1.4-free` resolve to `4,000,000` tokens for the footer/context meter |
| Temperature rule | `buildRequestBody()` | for provider `subq`, always sends `"temperature": 1.0`; Savant samples at 1 only |
| `top_k` rule | `subqConfig().supportsTopK = false` | `top_k` is omitted; SubQ rejects it |
| Reasoning effort | `buildRequestBody()` | sends `reasoning_effort`; SubQ preset leaves `reasoningEffort` empty, which defaults to `"high"` in the client. Manifest `thinking_level` is currently a prompt-level budget hint, **not** mapped to the API `reasoning_effort` field (roadmap) |
| Streaming | `generateStream()` | streaming requests set `stream: true` and (for `subq`, `deepseek`, `openrouter`, `opencode-go`) `stream_options: {include_usage: true}` |
| Usage/cache parsing | `src/providers/generic_openai.cpp` | parses `usage.prompt_tokens`, `completion_tokens`, `prompt_tokens_details.cached_tokens`; `/cost` and `/context` display token totals incl. cached |
| Retry | `src/providers/generic_openai.cpp` | retryable HTTP/network errors (429, 502/503/504, 413 rate-limit body) use exponential backoff capped at 120 s (`maxRetries_ = 6`) |
| Prompt cache key | — | **not wired yet**: no `prompt_cache_key` / `x-session-id` header is sent. Cached tokens are parsed if the API reports them; exact cache-key reuse is roadmap |
| SubQ pricing | `src/core/cost.hpp` | pricing table does not yet have a SubQ row; SubQ is in its free period, so `/cost` shows `$0` while token counters still track prompt/completion/cached usage |

### Default agent

`manifests/agents/default/agent.yml` configures:

```yaml
cognitive_engine:
  primary:
    provider: subq
    model: subq-savant-1.4
    parameters:
      temperature: 1.0
      max_tokens: 65536
  alt:                                  # optional mid-tier (e.g. free fallback)
    provider: opencode-go
    model: subq-savant-1.4-free
    parameters: { temperature: 1.0, max_tokens: 65536 }
    retry: { provider_max_retries: 2 }
  fallback:
    provider: opencode-go
    model: iceman-contributor-free
    parameters: { temperature: 0.35, max_tokens: 16384 }
```

Failover order is `primary → alt → fallback`; each tier can override retry
policy under `cognitive_engine.<tier>.retry` (harness + provider transport
retries).

The installed config `~/.config/leviathan/config` can also set the default
provider/model (current local config: `provider=subq`, `model=subq-savant-1.4`).

Configuration validation is verified offline with:

```bash
leviathan --provider subq --model subq-savant-1.4 --dry-run run -p "ping"
# provider: subq / model: subq-savant-1.4 / ✓ Provider resolved / ✓ Configuration valid
```

### How contextmax features use the 4M window

1. **Whole-workspace capacity.** The 4M window is exposed to the agent/footer;
   the repository itself scans to 885 text files, ~5.43 MB, ~1.36M tokens by
   the discovery tool's `bytes/4` estimate — it fits inside one Savant request
   with room for reasoning output. (Estimate, not tokenizer-exact.)
2. **Uncompacted configuration.** The default agent still enables trim and
   compaction (`trigger.context_tokens: 30k`) for cheap short sessions. The
   contextmax fixture `evals/contextmax-agent/agent.yml` explicitly disables
   both:
   ```yaml
   runtime:
     trim: { enabled: false }
     compaction: { enabled: false }
   ```
   With that manifest, prompt assembly keeps the full session history (tool
   results stay full-body in history; session history on disk is already full
   SoT). Run it with
   `leviathan --manifest evals/contextmax-agent/agent.yml`.
   There is **no separate `context: contextmax` keyword** in the manifest loader
   yet; it is a configuration profile today.
3. **Pinning (`context_pin` / `context_peek` / `context_unpin`).**
   - `context_pin` reads a file and injects the full body under
     `<pinned_context>` every turn until unpinned (64 KB per entry unless
     `force: true`).
   - `context_peek` injects an ephemeral file with a cycle count and auto-evicts.
   - `context_unpin` removes a pinned entry.
   - Compaction profiles with archiving write `ctx://` addresses recoverable via
     `context_peek`.
   Pinning is how LEVIATHAN turns a discovery pin set into durable workspace
   context on top of the Savant window.
4. **Snap-guided pin-set discovery (`manifests-lab/tools/context_discover/`).**
   Given a task and repo, the tool ranks candidate files and emits a
   directory-grouped pin tree with priority/probability/token estimate and a
   recommended pin order. In live mode it asks SubQ Snap (`subq-snap-1.3`,
   `POST /v1/systemone`) one `noul` question per candidate (`pin_f{i}`),
   passes only a task + manifest + excerpt state (not full bodies), then
   LEVIATHAN pins the real full files in `ordered` sequence. Offline mode is
   deterministic heuristics, no network/key. Budget mode drops lower-priority
   files to stay under a token cap (`--budget-tokens`).
5. **Streaming + partial tool output.** Savant streaming uses SSE with
   `include_usage`; the runtime streams provisional action bodies and live
   partial tool results into the UI, while the final full result replaces the
   partial event.
6. **Commands and cost/quota surfaces.** `/context` shows window/prompt
   estimate/history/trim/compact/spend, `/cost` shows session spend/cap and
   prompt/completion/cached tokens, `/budget` sets a money cap, `/trim` and
   `/compact` configure or run the context economy passes, and `/pin`,
   `/unpin`, `/peek`, `/refs` manage pinned/elided context.

### Deliberate non-claims

- The harness does not automatically pack an entire repository into every
  prompt; for repo-scale work, pin the discovery `ordered` set or attach files.
- `prompt_cache_key` / cache-aware stable-prefix headers are not sent yet.
- `thinking_level` does not alter the API `reasoning_effort` yet (provider
  default is `high`).
- SubQ dollar pricing is not in the local cost table yet (free period; token
  counts are tracked).

---

## 2. Snap (`subq-snap-1.3`, 384K decision model)

### Implemented (standalone decision layer + manifest tool)

`manifests-lab/tools/context_discover/subq_snap.py` is the reference Snap client:

- Endpoint: `POST https://api.subq.ai/v1/systemone` (not OpenAI-compatible).
- Auth: `Authorization: Bearer $SUBQ_API_KEY`; key resolved from env, then
  parsed from `~/.config/zsh/secrets.zsh` **without executing the file**; never
  logged or included in error strings.
- Request: `{model, state, questions: {name: {type, instructions, criteria?}}}`.
- Question types: `noul` (yes/no probability 0..1), `choice` (2–2500 options),
  `score` (2–10 ordered levels). Max 256 questions.
- Response validation: `{model, answers, usage: {input_tokens, output_tokens}}`;
  structured `SnapError` with status/error_type/retryable.
- Retries: 429/500/502/503/504/529 with exponential backoff + jitter; non-429
  4xx fail fast.
- Discovery uses one `noul` per candidate (default 80, cap 256) because pinning
  selects an arbitrary subset, not one option. State is task + repo root +
  manifest summary + per-candidate metadata/400-char excerpt, well under the
  384K Snap window.
- Fail-closed policy: Snap failure falls back to deterministic offline
  heuristics (`mode: offline-fallback`, `fallback_reason` recorded) unless
  `--strict-live`. Discovery never crashes the run on a Snap outage.
- Wired as a LEVIATHAN manifest tool
  (`manifests-lab/tools/context_discover/tool.yml`, `runtime: python3`,
  JSON params on argv/stdin, JSON result on stdout).

### Not yet implemented (roadmap)

- The C++ agent loop does **not** call Snap for turn gates, loop/stall gates,
  approval, dispatch, or eval judging yet. `src/decisions/` does not exist.
  The Python client + discovery tool are the working decision model
  integration ("decision-model readiness").
- Snap decisions are not written into the runtime transcript/dev dump; the
  discovery tool returns probabilities (`selected_by: snap|heuristic`) in its
  JSON result which can be logged by the operator/dev dump pipeline.
- Snap model context metadata in `leviathan list --models subq` currently
  shows the snap rows at 65K ctx (stale model-info table); the tool’s own
  request sizing keeps state small regardless.

---

## 3. Rate limits and operational safety

SubQ org-wide defaults (from `docs/RESEARCH.md`; exact model IDs have separate
pools, `-latest` aliases share a pool):

| Limit | Savant 1.4 | Snap 1.3 |
|---|---:|---:|
| Requests/min | 250 | 1,200 |
| Tokens/min | 5,500,000 | 6,000,000 |
| Input tokens/min | 5,000,000 | 6,000,000 |
| Output tokens/min | 500,000 | 6,000,000 |
| Concurrent requests | 10 | 100 |
| Concurrent input tokens | 5,000,000 | 6,000,000 |

- A single ~2M-token Savant request consumes ~40% of the concurrent input
  budget; run large evals sequentially, not as a fan-out. Use exact model IDs.
- A large request can be refused up front with 429 (org limit or busy model).
  There is no `Retry-After` header; retry with backoff. The C++ provider does
  exponential backoff (capped 120 s); the Python Snap client adds jitter.
- Savant reasoning tokens bill as output tokens; stay below ~3.5M prompt
  tokens to leave room for output/reasoning.
- Never print or commit keys. Keys live in the environment or
  `~/.config/zsh/secrets.zsh`; the discovery tool only reads the key into the
  Authorization header.
- Offline verification commands:
  ```bash
  python3 -m unittest discover -s manifests-lab/tools/context_discover -v
  python3 evals/context_smoke.py
  python3 evals/snap_smoke.py
  python3 evals/contextmax_efficiency.py
  ```
