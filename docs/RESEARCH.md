# Research notes — SubQ API facts

Compiled 2026-12-15 from <https://docs.subq.ai> (markdown pages under
`docs.subq.ai/markdown/...`). Verify before relying on pricing/free status.

## Models

| Model | ID | Alias | Endpoint(s) | Context | In → Out | Price |
|---|---|---|---|---|---|---|
| SubQ Savant 1.4 (preview) | `subq-savant-1.4` | `subq-savant-latest` | Chat Completions, Responses | **4M tokens** | text+image → text | list: $0.10/M in · $0.01/M cached · $0.50/M out; **currently free** |
| SubQ Snap 1.3 | `subq-snap-1.3` | `subq-snap-latest` | Decisions (`/v1/systemone`) | **384K tokens** | text+image(≤16) → typed decisions | **free** |

Base URL: `https://api.subq.ai/v1` · `Authorization: Bearer $SUBQ_API_KEY`.

## Savant (`subq-savant-1.4`)

- Always reasons before answering. `reasoning_effort`: `low | high | max`
  (default `high`). `none` → `400 unsupported_value`.
- Samples at temperature `1`. Omit `temperature` or send `1`; any other value
  → `400`.
- Reasoning tokens bill as output (`completion_tokens`).
- Chat Completions endpoint: `POST /v1/chat/completions`; Responses:
  `POST /v1/responses` (server-managed history via `previous_response_id` /
  `conversation`, `instructions`, built-in web search only on Responses).
- Structured outputs: `response_format: {type: "json_schema", json_schema: {name, strict, schema}}`
  on Chat Completions; `text.format.*` on Responses. Root `object`, all props
  required, `additionalProperties: false`. No native datetime type.
- Function calling: nested shape on Chat Completions (`{"type":"function","function":{...}}`),
  flattened on Responses.
- Files: inline base64 `file_data` (≤25 MiB per request incl. base64 overhead);
  or `POST /v1/files` → `file_id` (≤50 MiB/file, 10 MiB/image). Chat accepts
  PDF/Word/text/MD/CSV/TSV/JSON/XML/PNG/JPEG/WebP inline; Responses inline text
  formats only PDF/images — other text upload first. JSONL upload-only.
- Prompt caching: `usage.prompt_tokens_details.cached_tokens`; improve hits by
  sending the same `prompt_cache_key` or `x-session-id` header on every turn.
- Cache-aware cost example from docs: reading 1M-token contract set + 2K output
  (incl. reasoning) ≈ input price once + 0.2% of output price.
- Also on OpenCode (built-in SubQ provider) and Vercel AI Gateway
  (`subquadratic/subq-savant-1.4`).

## Snap / Decisions API (`POST /v1/systemone`)

Not OpenAI-compatible. Body: `{model, state, questions:{name:{type, instructions, criteria?}}}`.
`state` may be text, object, or array.

| Type | Question | Answer fields |
|---|---|---|
| `noul` | yes/no gate | `noul`: probability of yes ∈ [0,1] |
| `choice` | pick 1 of 2–2,500 named options | `choice`, per-option `probabilities`, `confidence` |
| `score` | rating on 2–10 ordered levels (score may fall between levels) | `score`, `probabilities`, `confidence` |

`criteria` sharpens the decision (`{true: "...", false: "..."}` for noul; option
→ description map for choice; ordered level list for score). `criteria` values
may be `null` to exclude an option. Images: up to 16 alongside text. Errors come
in a `detail` object with `error_type`.

## Rate limits (org-wide defaults, per model)

| Limit | `subq-savant-1.4` | `subq-snap-1.3` |
|---|---:|---:|
| Requests / min | 250 | 1,200 |
| Tokens / min | 5,500,000 | 6,000,000 |
| Input tokens / min | 5,000,000 | 6,000,000 |
| Output tokens / min | 500,000 | 6,000,000 |
| Concurrent requests | 10 | 100 |
| Concurrent input tokens | 5,000,000 | 6,000,000 |
| Pool | separate per exact model ID | separate |

- Limits are checked on an estimate at arrival, corrected to actual on finish;
  a large request can be refused up front.
- `429` for org limit (`error.code: rate_limit_exceeded`) or busy model
  (`model_rejected_request`). No `Retry-After` / `x-ratelimit-*` headers → use
  exponential backoff with jitter. Decisions 429 → `detail.error_type: rate_limit_error`.
- Alias IDs (`-latest`) count in the shared pool, not the model's separate pool —
  use exact IDs for heavy runs.

## Data retention

- Chat Completions / Decisions inputs+outputs deleted within 60 days; zero-data
  retention (ZDR) available in console settings for orgs with a payment method.
- Conversation history (Responses) persists until the conversation is deleted.
- Inline PDF/Word on Chat Completions is stored and cannot be deleted via API —
  upload via Files API to control deletion.
- SubQ always records model, token counts, timing, metadata tags (no prompt/completion).

## Relevant links

- Quickstart: <https://docs.subq.ai/markdown/index.md>
- Models: <https://docs.subq.ai/markdown/using-the-api/models.md>
- Generate text: <https://docs.subq.ai/markdown/using-the-api/generate-text.md>
- Decisions: <https://docs.subq.ai/markdown/using-the-api/make-a-decision.md>
- Files: <https://docs.subq.ai/markdown/using-the-api/file-inputs.md>
- Rate limits: <https://docs.subq.ai/markdown/using-the-api/rate-limits.md>
- Chat Completions ref: <https://docs.subq.ai/markdown/endpoints/chat-completions-api.md>
- Responses ref: <https://docs.subq.ai/markdown/endpoints/responses-api.md>
- OpenCode setup: <https://docs.subq.ai/markdown/cookbook/coding-agents/opencode.md>
- Pi setup: <https://docs.subq.ai/markdown/cookbook/coding-agents/pi.md>

## Open research questions (for the upcoming days)

- Latency of a 1–2M-token single request: measure first-token + total; does
  streaming emit progressive tokens on Chat Completions? (doc mentions
  `data: [DONE]` terminator for Chat Completions.)
- Effective usable context: where does answer quality degrade between 1M and 4M
  on our demo question classes? (RULER@4M is claimed 92.6 for retrieval+aggregation;
  our tasks are global reasoning, not needle retrieval — measure.)
- Maximum output tokens / reasoning headroom at 4M prompts (`max_tokens` ceiling).
- Cache behavior with a changing system prompt / tools list vs fixed prefix.
- Snap `state` token limit in practice (384K claimed) and decision latency at
  large state sizes.
