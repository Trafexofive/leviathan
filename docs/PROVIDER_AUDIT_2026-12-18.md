# LEVIATHAN provider layer audit

Scope: `src/providers/{generic_openai.cpp,generic_openai.hpp,factory.hpp}`, `src/core/provider.hpp`, `src/core/cost.hpp`, and the call sites in `src/core/loop/stream.cpp`, `run_loop.cpp`, `agent.hpp`, `agent.cpp`, `server.cpp`, `manifest_*.hpp`. Repo was read-only. Uncommitted `prompt_cache_key` edits are included (section 2.9).

Labels: **PROVEN** = reproduced with a throwaway program (scratch copy, local fake server on 127.0.0.1, no real API calls, no keys printed). **SUSPECTED** = from reading code or from an upstream API contract I did not exercise. Repro files: `/tmp/claude-1000/s/069290108241/scratchpad/proof/{srv.py,t.cpp}`, run output quoted inline. The 120 lines of the harness that matter are `stream.cpp:144-192` (callback) and `:193-380` (catch/failover).

Line numbers are for the working tree (including the uncommitted diff).

## 0. Fix status (updated as steps land)

| Finding | Status | Commit |
|---|---|---|
| Testability: no provider tests | in-process fake SSE server tests (`make test-provider-wire`, in all-tests) | 64d1129 |
| 2.1 replay after delivered bytes | FIXED (retry only when zero bytes delivered) | 394716d |
| 2.2 unterminated last SSE event | FIXED (pure `SseParser`, `finish()` flush) | daf873f |
| 2.3 errors at HTTP 200 | FIXED (finish=error + provider message in lastError; no throw) | daf873f |
| 2.4 reasoning_content / isFinal | FIXED (independent fields, one final at [DONE]/EOF) | 44cbf23 |
| 2.5 DeepSeek cache hits, Anthropic double count / subset semantics | FIXED | f3c1c70 |
| 2.5 pricing $0 for unknown models | FIXED as explicit Unknown/Free/Metered + one warning when a cap is set; no new prices (none citable in repo) | 2de2ec6 |
| 2.5 discarded empty-retry attempt usage | FIXED; generation-cut / transport-failed attempts still unrecorded (upstream sends no usage) | 7ef4979 |
| 2.8 / live evidence: silent retries, provider message lost, stacked retry layers | FIXED: one bounded retry budget, Retry-After honored, typed `ProviderError{exhausted}` -> harness fails over, retry visible, message scrubbed | see git log (`unify retry policy`) |
| Finding 10 Gemini include_usage | FIXED (documented in aistudio.google.com/docs/openai sample) | see git log |

---

## 1. Architecture map (as it is)

```
Agent::runLoop (run_loop.cpp)
  └─ streamUntilSettled (loop/stream.cpp)         harness retry (empty stream / thrown transport) + tier failover ring
       └─ provider_->generateStream(msgs, cb)     ILlmProvider (provider.hpp)   <- only one real impl
            └─ GenericOpenAIClient                (generic_openai.{hpp,cpp}, 829 + 1339 lines)
                 ├─ buildRequestBody()            switch on config_.apiMode string: anthropic / codex / chat
                 ├─ httpPost()                    curl handle per attempt, header build, PROVIDER retry loop (network + 429/5xx)
                 │    └─ streamCb()               SSE framing + JSON parse + THREE wire-format parsers inline + usage capture
                 │         └─ cb(token, isFinal)  -> parser.feed() (XML tool protocol, actions EXECUTE during the stream)
                 └─ lastStats_  (StreamStats)     pulled by Agent after the call; recordUsage() -> cost.hpp::estimateCostUsd
Config: OpenAIProviderConfig presets (positional aggregate init) <- factory.hpp::createProvider (string if-chain)
Credentials: OpenAIProviderConfig::resolveApiKey() (hpp:46-283, 240 lines, reads env + 4 credential files)
```

Ownership: `Agent` owns `LlmProviderPtr provider_`. Failover constructs a **new** `GenericOpenAIClient` via `makeFailoverProvider` (agent.cpp:238) and swaps with `setProvider` (agent.hpp:362). The client owns config, key, sampling params, retry policy, `lastStats_`, model cache, abort flag. There is no transport object, no adapter object, no capability object.

Tools are NOT native function calls. The model emits an XML protocol in plain text, and `streamCb` never parses `tool_calls`. `ChatRole::TOOL` is never produced in production (only `ChatMessage::tool()` factory; grep shows no non-test caller). `config.supportsTools` is never read anywhere. This matters: all the tool-role mapping in the Anthropic/Codex builders is dead code that is also wrong (2.6).

### The design smell, plainly
One 2,100-line god-class, `GenericOpenAIClient`, is three wire protocols (OpenAI chat, Anthropic Messages, Codex Responses) plus the transport, the retry policy, the credential resolver, the model catalog, and a provider-specific quirks table, glued together with `config_.name == "..."` and `config_.apiMode == "..."` string compares. The class name says "OpenAI"; Anthropic and Codex are bolted on via `if (apiMode == ...)` at 9 sites. Every provider quirk is an `if` somewhere else, so there is no single place to answer "what does provider X support?". The failure mode is silent degradation: unknown/unsupported fields get sent, usage fields get dropped, errors get swallowed, and nothing tells the operator.

Second smell: **two retry layers that don't know about each other** (provider `httpPost` loop and harness `streamUntilSettled`), and the inner one violates the invariant the outer one enforces ("never replay an attempt that already ran an action", stream.cpp:484).

---

## 2. Correctness bugs

### 2.1 P0: provider-level retry replays the stream into a live parser; actions can run twice. PROVEN (duplication)
`generic_openai.cpp:570-596` retries `CURLE_RECV_ERROR / SEND_ERROR / PARTIAL_FILE / GOT_NOTHING / OPERATION_TIMEDOUT` by looping to line 471 and re-POSTing with the same `cb`. Tokens from the failed attempt were already delivered to `cb` (and thus to `parser.feed`, which executes actions as they complete; the harness itself relies on this, see `actionsAtAttemptStart`, stream.cpp:57,204,484). The second attempt then re-streams from the start into the same parser.

Repro (server sends `Hello world ` then truncates the chunked body; second request succeeds):
```
[A mid-stream reset+retry] tokens='Hello world Hello world !' finals=2 ...
```
Consequences: duplicated text in the parse stream, duplicated `<action>` blocks, i.e. a command or file write executed twice, and `isFinal` delivered twice. The harness guard "retry suppressed: an action already executed this attempt" (stream.cpp:204-211) never fires because the retry happens below it. `LOW_SPEED` 90s/1 B/s (line 553-557) produces `CURLE_OPERATION_TIMEDOUT`, which is in the retry set, so a stalled stream is the most common trigger. Each replay is also billed again.
Fix: provider must retry only if zero bytes were delivered to `cb` (`ctx.anyBytes == false` / `httpStatus < 200`); otherwise throw and let the harness (which knows about actions) decide.

### 2.2 P0/P1: final SSE event without a trailing blank line is dropped, losing usage and finish_reason. PROVEN
`streamCb` only processes events terminated by `\n\n` or `\r\n\r\n` (721-743). After `curl_easy_perform` returns, nothing flushes `ctx.buffer` (563-669). Repro:
```
[B usage chunk w/o trailing blank line] tokens='hi' ... prompt=0 compl=0 total=0
```
Real gateways that close the connection right after the last `data:` line (some proxies, some local servers) produce exactly this. Result: zero tokens recorded, cost zero, cap never trips.

### 2.3 P1: errors delivered as HTTP 200 are swallowed and misreported as `finish=stop`. PROVEN
- JSON error body at 200 (`{"error":{"message":"quota exceeded"}}`): `lastErrorBody` is captured (714-716) but only read on `httpCode >= 400` (631). Success path (663-669) never copies it to `lastStats_.lastError`.
```
[D HTTP200 JSON error] tokens='' anyContent=0 finish='stop' lastError='' exc=''
```
  The harness sees "empty response", retries N times, and never shows the real reason. `finishReason` is hard-defaulted to `"stop"` (664) for a request that produced nothing.
- Anthropic `event: error` / `overloaded_error` mid-stream: `finishReason="error"` set (850) but `lastError` empty and no throw:
```
[F anthropic error event @200] anyContent=0 finish='error' lastError='' exc=''
```
- Codex `response.failed` / `response.incomplete`: treated as normal completion (939-942), the error body in `lastErrorBody` (944) is also never surfaced. `finishReason` is set to `resp.status` (e.g. "failed"), which is not an error the harness classifier knows.
Fix: after perform, if `ctx.lastErrorBody` non-empty or finishReason in {error, failed} and `!anyContent`, set `lastError` and throw a classified `ProviderError`.

### 2.4 P1: `reasoning_content` is dropped when the delta also carries `"content": ""`. PROVEN
`generic_openai.cpp:958-963`: `if (delta.isMember("content") && !null) {...} else if (reasoning_content)`. A delta `{"content":"","reasoning_content":"thinking..."}` takes the first branch (content empty), never the second:
```
[C content:"" + reasoning_content] tokens='answer' thoughts='' ...
```
Gateways that emit empty-string content next to reasoning (vLLM/llama.cpp-style, several OpenRouter backends) lose all thinking. That also breaks the generation-cut logic that depends on thinking tokens (stream.cpp:152-170). Other reasoning field names (`reasoning`, `reasoning_details`) are not read at all. Also `isFinal` is computed only when the delta has non-empty content (965-982), so a content chunk carrying `finish_reason:"stop"` yields `cb(tok,true)` and then `[DONE]` yields a second `cb("",true)` (`finals=2` in A and E), while a final chunk with empty content yields none until `[DONE]`; streams without `[DONE]` and with content never get an `isFinal` at all (452 only fires when `!anyContent`).

### 2.5 P1: cache and usage accounting is wrong for the providers that matter. PROVEN (parser) + SUSPECTED (upstream field names)
- DeepSeek reports cache hits as `prompt_cache_hit_tokens` / `prompt_cache_miss_tokens`; `parseUsageJson` (23-64) only knows `prompt_tokens_details.cached_tokens`. Repro:
```
[E deepseek cache_hit usage] prompt=1000 compl=10 cached=0   (server sent prompt_cache_hit_tokens=900)
```
  `cost.hpp` has a dedicated `cachedPerM` (0.028 vs 0.14 for v4-flash). With cached=0 every hit is billed as fresh input: 1M prompt tokens with 900k hits shows $0.14 instead of $0.0392 (computed in the repro: `estimateCostUsd("deepseek","deepseek-v4-flash",1e6,0,9e5)=0.0392`). Cost and `maxCostUsd` cap overstate ~3.5x for a cache-friendly agent loop, which is the loop this harness exists to run. (Upstream field name is from DeepSeek's documented usage object; I did not call the API.)
- `stream_options.include_usage` is requested only for names in a hard-coded list `{deepseek, openrouter, subq, opencode-go}` (444-449). groq, xai, together, fireworks, cerebras, sambanova, hyperbolic, nvidia, llm7, zen, ollama, llamacpp, gemini get no usage in streams (most OpenAI-compatible servers omit usage unless asked) so tokens read 0 and the session footer/economy gets nothing. SUSPECTED per-provider, trivially correct for the ones that default to omitting.
- Anthropic usage (801-845):
  - `input_tokens` already excludes cache reads, but `StreamStats.cachedTokens` is documented as "cache-read subset of prompt" (provider.hpp:104) and `estimateCostUsd` does `fresh = prompt - min(cached, prompt)`. For Anthropic cached > prompt, so the clamp hides the discrepancy: wrong semantics for any future Anthropic pricing row.
  - `cache_creation_input_tokens` is added to prompt twice: once by `message_start` (814) and again by the generic `parseUsageJson(root["usage"])` at 794 when `message_delta.usage` repeats it. Repro:
```
[G anthropic cache usage] prompt=410 compl=20 cached=5000
   (message_start input=10 + creation=200; message_delta repeats creation=200; correct = 210)
```
- Attempts that are discarded still cost money but are never recorded: `recordUsage` (run_loop.cpp:544) sees only the last attempt's `lastStreamStats()`. Failed/aborted/empty-retried attempts, and generation-cut (billed thinking waste, line 603-608 returns with zero usage), are invisible to the cap.
- `cost.hpp:16-28`: `deepseek` factory default model is `deepseek-chat` (factory.hpp:80), which matches neither `deepseek-v4-pro` nor `deepseek-v4-flash` substring, so default DeepSeek cost is exactly $0 (repro: `cost deepseek-chat 1M in/1M out = 0`). Anthropic, xAI, OpenAI, Groq, Together, Gemini all price to 0 (`cost anthropic claude-sonnet = 0`), i.e. `maxCostUsd` silently never trips for them. Pricing keys on substring of the model id regardless of provider, so `openrouter` + `deepseek/deepseek-v4-flash` gets DeepSeek-direct prices. The rates also disagree with AGENTS.md (0.27/1.10 vs 0.14/0.28 here); one of them is wrong. `-free` / `:free` substring (`contains("-free")`) would also zero-price any id containing that text.

### 2.6 P2 (latent, dead today): role mapping for Anthropic and Codex is lossy and wrong
- Anthropic (192-232): `ChatRole::TOOL` becomes a user text `"[tool result name #id] ..."` (PROVEN in request dump above); no `tool_use`/`tool_result` blocks; empty-text messages are dropped silently (216); consecutive user messages are not merged; assistant message ordering is not validated (Messages API wants alternating, starts with user).
- Codex (271-276): emits `function_call_output` with a `call_id` but never emits the matching `function_call` item for the assistant turn, which the Responses API rejects. ASSISTANT turns lose any tool calls.
- Chat (340-343): a `tool` message without a preceding assistant `tool_calls` is rejected by strict OpenAI-compatible servers.
This is dead code only because the harness never creates TOOL messages. It will bite the day someone does.

### 2.7 P1: sampling params sent that the provider rejects or the config contradicts. PROVEN (what is sent) / SUSPECTED (what each API does)
Wire bodies captured from the repro server:
- Anthropic: `temperature:0.7, top_p:0.95, top_k:40` all sent together (197-199). Current Claude models reject specifying both temperature and top_p (SUSPECTED, upstream contract). `top_k` is gated by nothing but `topK_ > 0`, while `supportsTopK=false` in `anthropicConfig` is ignored in this branch.
- SubQ via `opencode-go` (the exact alt-tier in `manifest_semantics_test.cpp:627-628`, `subq-savant-1.4-free` on `opencode-go`): body carried `"temperature":0.3` and no `prompt_cache_key`. SubQ's temperature=1 rule and stall extension are keyed on `config_.name == "subq"` (301, 320, 491) not on the model, so the same model through a different gateway loses the temperature clamp, the effort rewrite, the 300s stall window (then `LOW_SPEED` 90s fires `OPERATION_TIMEDOUT`, retried 6x per 2.1), and the cache key. SUSPECTED effect, PROVEN omission.
- SubQ: `getTemperature()` returns the user's 0.3 while the wire sends 1.0 (PROVEN: `subq getTemperature()=0.3`, body `"temperature":1.0`). The UI/footer lies, and there is no validation error to the operator.
- `reasoning_effort: "high"` is sent to every chat-completions provider except gemini (317-322), including ollama, llamacpp, groq, together, fireworks, cerebras, sambanova, nvidia (PROVEN for ollama in the dump). Servers with strict schemas (SUSPECTED: xAI grok-4 and non-reasoning OpenAI-family models reject it) fail with 400, which is non-retryable and not classified as "config error".
- `max_tokens` is `defaultMaxTokens` = 65536 for most presets (hpp:465 etc.), regardless of the model's output cap, and `setMaxTokens` has no clamp (hpp:311). Providers with a lower hard cap return 400 (SUSPECTED: Groq llama-3.3-70b). No per-model max.
- `top_p` default 0.95 and `top_k` 40 are always sent unless `supportsTopK` is false; `ILlmProvider` has no `getTopP`/`getTopK`, so agents can't read what is sent (scripted_provider_test.cpp:134 notes this).

### 2.8 P1: error classification relies on string-matching exception text; non-retryable transport errors are common
- Retryable curl set (571-573) omits `CURLE_COULDNT_CONNECT`, `COULDNT_RESOLVE_HOST`, `SSL_CONNECT_ERROR`, `HTTP2`, `HTTP2_STREAM` (92, the usual way a long SSE stream dies on HTTP/2). These throw immediately and go through the harness's `classifyTransportError(msg, ...)`, which parses `e.what()` text (stream.cpp:196). Exceptions are bare `std::runtime_error` with ad hoc strings (`"CURL error: ..."`, `"HTTP 500 — response: ..."`, `"cancelled"`, `"stream stall: ..."`). The harness even special-cases a substring of curl's own message (`"Failed writing received data"`, stream.cpp:216).
- HTTP retry set is 429/502/503/504 (+413 rate-limit); 500, 408, 520-529 (Cloudflare, which opencode/zen/openrouter sit behind) and 529 (Anthropic overloaded) are fatal. `Retry-After` is ignored; backoff is a fixed exponential from 10s (hpp:436-439), so a 429 with `Retry-After: 2` waits 10s and a 60s one still retries at 10s.
- Defaults compose multiplicatively: provider 6 retries (10s, 20s, 40s, 80s, 120s, 120s = 390s) per harness attempt, times `1+er.maxRetries` harness attempts, times up to 5 tier switches (stream.cpp:271-376). The operator can wait tens of minutes on a dead provider before failover starts. `setRetryPolicy` clamps to 50 (hpp:334).

### 2.9 The uncommitted `prompt_cache_key` edits (fresh; P2, one P1-ish)
- `hpp:340` places `setPromptCacheKey` under the comment `// Manifest-configurable stream stall cutoff`, which now describes the wrong method (comment is detached from `setStreamStallTimeoutSec`, which moved to hpp:341).
- Gate is `config_.name == "subq"` (hpp:391), same string-compare smell; SubQ-on-opencode-go never gets the key (2.7).
- Key is set once per `runLoop` on `provider_` (run_loop.cpp:137-146). After failover, `setProvider` (agent.hpp:362-378) installs a new client with an empty key; primary-revisit restores the old client (fine) but alt/fallback never get the key for the rest of the turn. Key should be provider state that `setProvider` re-applies.
- Verified on the wire: body for `name="subq"` contains `"prompt_cache_key":"sess:agent"` and `"temperature":1.0`. `generate()` path also applies it. OK.
- Hashing: key = `sessionId + ":" + agentName`; two agents with identical names but different prefixes in one session share the key (harmless for routing, but it defeats "distinct per agent"). Fallback uses a steady_clock tick, unique per process only.
- Cache hits from `prompt_tokens_details.cached_tokens` are parsed (38-44), so the SubQ cache effect is observable in `[LEVIATHAN:DEBUG] usage` (run_loop.cpp:545-550) once `include_usage` is on (it is for subq).

### 2.10 Concurrency and resource ownership
- **P1 SUSPECTED**: `Agent::requestStop` reads `provider_->abortGeneration()` (agent.cpp ~225) from a UI/WS thread while the worker may be inside `setProvider` (agent.hpp:362) assigning `provider_` (a non-atomic `shared_ptr`). Concurrent read/write of a `shared_ptr` is UB.
- **P1 SUSPECTED**: `listModels()` (1230-1297) mutates `cachedModels_`, `modelTopKSupport_` (an `unordered_map`) with no lock, while `buildRequestBody` (const, line 309) reads `modelTopKSupport_.find()` on the generation thread. The model picker calls `listModels` from the UI thread (cli/provider_picker.hpp:86-137, commands.hpp:121). Rehash during a find is a crash.
- **P1**: `lastStats_` (mutable, non-atomic, hpp:429) is written by the generating thread and read through `lastStreamStats()` by whoever polls; fine when single-threaded, a data race for the UI footer reading while a sub-agent streams. Because each agent has its own provider, the exposure is the UI reader only. SUSPECTED.
- **P2 PROVEN-by-reading**: `abortGeneration_` is reset at the top of `generateStream` (439) and also used as "operator stop" via `requestStop`. An operator stop landing between "agent decides to stream" and line 439 is erased unless `g_running` (the per-agent run control) also catches it; `abortCheckCb` does check `g_running` (1007), so in practice covered, but the provider treats `generationAborted()+ABORTED_BY_CALLBACK` as a clean `generation_cut` (603-608) and returns normally rather than throwing "cancelled". Two meanings, one flag.
- **P1 (leak on one path, read-proven)**: `httpPost` allocates the curl handle (472) and the header slist (503-518), then calls `resolveCodexAccountId(apiKey_)` at 520, which throws `std::runtime_error` when the token is not a JWT and there is no account id (156-159, 167, 175). That throw skips `curl_slist_free_all` / `curl_easy_cleanup` (567-568). Every Codex request with a bad/expired token leaks a handle and slist per call, and the key/account-id files are re-read from disk inside the retry loop on every attempt. Needs RAII (`unique_ptr<CURL, ...>`, slist wrapper).
- **P2**: `curl_global_init` is never called (grep over `src/`), and `CURLOPT_NOSIGNAL` is not set. `curl_easy_init` lazily inits globals, which is not thread-safe the first time two threads race (sub-agents/WS server). With `CURLOPT_TIMEOUT` and the synchronous resolver libcurl may use SIGALRM without NOSIGNAL in multi-threaded programs (SUSPECTED, depends on the curl build; Arch's curl uses the threaded resolver, so low risk).
- **P2**: stall detection in `streamCb` (703-709) checks silence at the moment the *next* chunk arrives, so a stream silent for longer than `stallTimeoutSec` is aborted *when data finally arrives* and that data is thrown away. The real silent-stall abort lives in `abortCheckCb` (1012) which is correct; the write-callback check is redundant and wrong.
- **P2**: after `st.taskComplete` the callback ignores tokens (stream.cpp:146) but the connection keeps downloading to the end; no early `abortGeneration`. Minor token waste.

### 2.11 Unknown provider handling is silent
- `server.cpp:1329-1335`: if `createProvider` returns null the server silently rewrites the agent to `provider="subq"`, keeps the model from the other provider if set, and carries on. A typo in an agent manifest therefore sends the prompts, tools output and project context to a different third party with no warning. P1 security/behavior.
- `manifest_autoload.hpp:104-106` and `manifest_loader.hpp:1299-1301`: unknown provider on a sub-agent is a bare `continue`, the sub-agent just disappears. P1 silent failure.
- `factory.hpp`: three parallel string if-chains (`createProvider`, `availableProviders`, `defaultProviderModel`) drift: aliases `claude-code`, `codex`, `opencode` resolve in `createProvider` but several are missing from `availableProviders()`, and `opencode` maps to `zenConfig()` whose `name` is `"zen"` so `providerName()` != the configured name.

---

## 3. Security

| # | Sev | Finding |
|---|---|---|
| S1 | P1 | `resolveApiKey()` (hpp:46-283) scans, in code, `~/.config/zsh/secrets.zsh`, `~/.pi/agent/auth.json`, `~/.codex/auth.json`, `~/.grok/auth.json`. It is called from the constructor, so every failover tier construction re-parses all of them. This is "borrow other CLIs' tokens by default" behavior, with no opt-in, no log of which source won, and a parse of an arbitrary zsh file with `line.find("KEY=")`. It also reads the whole `auth.json` including unrelated providers. The stated project rule is `.env`/env vars only. |
| S2 | P1 | `OPENAI_API_KEY` is the env var for the `openai-codex` preset (hpp:494) whose `baseUrl` is `https://chatgpt.com/backend-api` (hpp:493). Line 139-141 returns a normal platform key `sk-...` from env first and sends it as the Bearer token to the ChatGPT backend: a credential sent to a host it was not issued for, and it shadows the working pi/codex OAuth token, since env is consulted before the auth files. SUSPECTED effect, PROVEN by reading. |
| S3 | P1 | Anthropic OAuth path (505-510) sends `sk-ant-oat...` subscription tokens (from `~/.pi/agent/auth.json`) with `anthropic-beta: claude-code-20250219,oauth-2025-04-20`. Using a Claude subscription OAuth token from a third-party harness is a terms-of-service risk, and the token is a different credential class than the API key. Policy risk, check before shipping to anyone else. |
| S4 | P2 | Header injection: `"Authorization: Bearer " + apiKey_` and `"x-api-key: " + apiKey_` are passed to `curl_slist_append` raw. A key with an embedded newline (env var set via `$(cat file)`, or a secrets.zsh value with `\r` mid-string) injects a header; curl does not sanitize. `readShellSecret` strips trailing spaces/CR only. Presets' `extraHeaders` are compile-time constants, so there is no config-driven injection today. |
| S5 | P2 | API key is never written to logs or error messages in the provider (grep: only header construction and `listModels`); error bodies are echoed up to 500 chars (`lastError`, exception text), and those can contain upstream request echoes. Request bodies are not dumped. Fine. |
| S6 | P2 | TLS: the provider sets no `CURLOPT_SSL_VERIFY*`, so libcurl defaults (verify on) apply. No `CURLOPT_PROTOCOLS`/redirect restriction, but `FOLLOWLOCATION` is off by default so a redirect cannot carry the bearer to another host. Good. Note `src/utils/curl_client.hpp:210,279` has `cfg.verifySsl` toggles for the tool HTTP client (out of scope). |
| S7 | P2 | Key sits in process memory and in the sandbox: `sandbox_launcher.hpp:319-320` passes `-e DEEPSEEK_API_KEY -e OPENROUTER_API_KEY -e GROQ_API_KEY -e OPENAI_API_KEY -e SUBQ_API_KEY -e XAI_API_KEY` into the agent's exec sandbox. An injected tool call (`env`) exfiltrates the keys. Keys do not need to enter the sandbox, since the provider runs on the host. Also `process.cpp:46` iterates `environ`; check what exec passes through. |
| S8 | P2 | Auth tokens from `~/.pi/agent/auth.json` are not checked for expiry except xAI (190-209); expired Codex/Anthropic/Gemini tokens produce a 401, which is not retried and not distinguished from a bad config. |

---

## 4. Model-agnosticism: every provider-specific branch

`config_.name == ...` / `apiMode == ...` sites (this is the full list; the first two columns are what to replace with capability fields):

| Location | Branch | What it special-cases |
|---|---|---|
| hpp:97 | `name=="anthropic" \|\| envVar=="ANTHROPIC_API_KEY"` | key sources |
| hpp:108 | `name=="gemini"/"google"/"google-gemini" \|\| envVar` | key sources, reject `ya29.` OAuth tokens |
| hpp:131 | `envVar=="OPENCODE_GO_API_KEY"` | key preference |
| hpp:143 | `envVar=="OPENAI_API_KEY"` | codex token files (see S2) |
| hpp:185 | `envVar=="XAI_API_KEY"` | grok token files, expiry |
| hpp:391 | `name=="subq"` | `prompt_cache_key` |
| cpp:192, 233 | `apiMode` | body builder switch |
| cpp:301 | `name=="subq"` | force temperature 1.0 |
| cpp:312 | `name!="gemini"` | no `top_k` |
| cpp:317 | `name!="gemini"` | no `reasoning_effort` |
| cpp:320 | `name=="subq" && effort=="none"` | effort rewrite |
| cpp:364 | `apiMode=="openai-codex-responses"` | `generate()` is stream-and-concat |
| cpp:399 | `apiMode=="anthropic-messages"` | non-stream response parse |
| cpp:444-446 | `apiMode!=anthropic && name!="gemini" && name in {deepseek, openrouter, subq, opencode-go}` | `stream_options.include_usage` |
| cpp:480-481 | `apiMode` | picks stream parser in `StreamCtx` |
| cpp:491 | `name=="subq" && model contains "savant"` | 300s stall window |
| cpp:504 | `apiMode=="anthropic-messages"` | auth headers, OAuth beta header |
| cpp:519 | `apiMode=="openai-codex-responses"` | codex headers, account id |
| cpp:531, 1260 | `name=="opencode-go"` | `x-opencode-session` header (duplicated in `listModels`) |
| cpp:802, 854 | `ctx->anthropicMessages`, `ctx->codexResponses` | SSE dialect |
| cpp:1155-1170 | `provider in {opencode-go, opencode, zen} / openrouter / xai / subq` | static context-window tables (200+ hard-coded model ids in a `.cpp`) |
| cpp:1233 | `apiMode=="openai-codex-responses"` | hard-coded model list |
| cpp:1310 | `cfg.name=="openai-codex"` | fallback context 272000 |
| cost.hpp:21 | `provider in {opencode-go, ollama, llamacpp}` | free providers |
| cost.hpp:23-26 | model substring | pricing |
| factory.hpp:19-61, 79-117 | alias chains | creation, default model |
| stream.cpp, `server.cpp:1331` | fallback provider literal `"subq"` | silent substitution |

What breaks or silently degrades on a swap (concrete):
- Swap deepseek -> anthropic: cost drops to $0, `top_p`+`temperature` both sent, tool role flattened to user text, cache accounting different (2.5, 2.6, 2.7).
- Swap subq -> opencode-go (same model): temperature rule, cache key, stall window, effort rewrite all stop applying (2.7).
- Swap to any non-whitelisted OpenAI-compatible provider: no usage in stream so token counters and economy/compaction triggers read 0 (2.5).
- Swap to a provider that returns reasoning in a different field: thinking is invisible (2.4).
- Swap to Codex: `generate()` and stream share an SSE parser that treats `response.failed` as success (2.3).
- Models with an id the static tables don't know get context window 64K (cpp:1311 fallback), "quietly strangling long sessions" by the file's own comment on 1203-1205.

---

## 5. Testability

What exists: `provider_model_info_test.cpp` (preset flags, `modelInfoFromJson`), `scripted_provider.hpp` + `generation_cut_test.cpp`, `completion_policy_test.cpp` (failover ring, with a fake `FailOnceProvider`), and several hand-rolled `ILlmProvider` fakes (6+ copies of the same `abortGeneration_`/`lastStats_` boilerplate). That tests the harness well and the real provider not at all.

Not tested at all: SSE framing, chunk-boundary handling, `[DONE]`, usage extraction (any dialect), error-at-200, Anthropic/Codex body mapping, header construction, retry set, `resolveApiKey` precedence, cost table, factory aliases. The proof repro (`proof/t.cpp`) found 8 bugs in one afternoon with a 50-line fake server, which is the cost of that gap.

Seams to introduce (all cheap):
1. `SseParser` (pure): `feed(bytes) -> vector<SseEvent>`, with `finish()` to flush the tail. Test with every chunk split of a golden stream (fuzz the split point).
2. `WireFormat` interface per dialect: `buildBody(msgs, Settings) -> Json`, `parseEvent(SseEvent, StreamSink&)`, `parseUsage(Json) -> Usage`. Golden-file tests from recorded payloads, no network.
3. `Transport` interface: `post(url, headers, body, WriteSink&) -> TransportResult{curlCode, http, ...}`. A `FakeTransport` replays scripted failures (partial stream then error, 429 with Retry-After, 200+JSON error). This is what proves 2.1 and 2.8 without a socket.
4. `Credentials` interface (`get(providerId) -> optional<string>`) so tests don't read `$HOME`, and the repro that touched `~/.pi/agent/auth.json` can't happen.
5. `Capabilities` data struct (below) so a table-driven test asserts the wire body per provider/model.
6. Make `cost.hpp` data-driven (table of `{provider, model glob, in, out, cached}`) with a unit test that every `defaultProviderModel` resolves to either a price row or an explicit "free" row.

---

## 6. Refactor plan (ordered; each step shippable alone and behavior-preserving unless it says FIX)

Target shape, C++17, curl + jsoncpp only:
```
ProviderSpec { id, aliases[], baseUrl, endpoints, defaultModel, auth{envVars[], optional fileSources[]}, extraHeaders, Capabilities, wire: Wire::OpenAIChat|AnthropicMessages|CodexResponses }
Capabilities { temperature{fixed|range|omit}, supportsTopK, supportsReasoningEffort, usageInStream{always|via_stream_options|never}, cacheKeyField(optional string), maxOutputTokens, stallWindowSec(model glob -> sec), cachedTokenFields[], reasoningFields[] }
IWireFormat   (openai_chat.cpp, anthropic_messages.cpp, codex_responses.cpp)
ITransport    (curl_transport.cpp)  +  FakeTransport for tests
RetryPolicy   (one object: retryable classes, Retry-After, jitter, "no replay after first delivered byte")
ILlmProvider  (unchanged interface; one `Provider` impl composing the above)
```

| # | Step | Behavior change? | Proving test | Fixes |
|---|---|---|---|---|
| 1 | **Characterization tests first.** Add `provider_wire_test`: local fake socket server (or `FakeTransport` once step 4 lands) with the 7 scenarios from `proof/srv.py`; assert current behavior, mark the buggy ones `EXPECT_BUG` with the expected-fixed value next to them. No source change. | none | the test itself | locks in baseline, finds nothing new |
| 2 | **Extract `SseParser`** from `streamCb` (688-760): pure class, `feed()` + `finish()`; `streamCb` calls it. Flush the tail in `httpPost` after perform. | tail flush = FIX | chunk-split fuzz over golden SSE; scenario B returns usage 100/5 | **P0/P1 2.2** |
| 3 | **RAII for curl/slist** (`CurlHandle`, `HeaderList`), and resolve the Codex account id *before* allocation, once per client not per attempt. | none | codex bad-token test under ASAN/LSan: zero leaks over 1000 calls | **P1 leak 2.10** |
| 4 | **Define `ITransport` + `FakeTransport`; move `curl_easy_*` into `CurlTransport`.** `httpPost` becomes orchestration. | none | existing generation_cut and failover tests unchanged | prerequisite |
| 5 | **Single `RetryPolicy` + "no replay after delivered bytes" rule.** Provider retries only when `bytesDelivered==0`; otherwise throw a typed `ProviderError{kind, http, retryable, retryAfter}`. Add 500/408/52x/529, `HTTP2*`, `COULDNT_CONNECT`; honor `Retry-After`; cap total provider wait (e.g. 60s) so failover starts sooner; harness consumes the `kind` instead of substring-matching `what()`. | FIX | FakeTransport: partial stream then RECV_ERROR yields one delivery of tokens and a typed throw; scenario A no longer duplicates; classify tests replace string tests | **P0 2.1**, P1 2.8 |
| 6 | **Typed errors out of the stream.** After perform: if error body / `finish in {error, failed}` and `!anyContent`, set `lastError` and throw `ProviderError{kind=Upstream}`; classify Anthropic `error` event and Codex `response.failed`. Stop defaulting `finishReason` to `"stop"` on empty. | FIX | scenarios D, F expect exception with message "quota exceeded" / "Overloaded" | **P1 2.3** |
| 7 | **`Capabilities` table + `ProviderSpec` registry** replacing `config_.name ==` at hpp:391, cpp:301/312/317/320/444-446/491/531/1260 and the `OpenAIProviderConfig` positional initializers (use designated field setters or a builder; positional aggregates here are a bug magnet). Keyed by provider **and model glob**, so `subq-savant*` rules follow the model onto `opencode-go`. `createProvider`, `availableProviders`, `defaultProviderModel` generated from the one registry; unknown provider returns an error, never silent. | the SubQ-through-opencode fix = FIX; rest none | table-driven wire-body test per provider/model (temperature, top_k, reasoning_effort, stream_options, cache key); `availableProviders()` ⊇ aliases test | **P1 2.7, 2.9, 2.11** |
| 8 | **Split wire formats** into `openai_chat.cpp`, `anthropic_messages.cpp`, `codex_responses.cpp` behind `IWireFormat` (body, event parse, usage parse, non-stream parse). Move the 3 inline parsers out of `streamCb`. Golden-file tests per dialect. | none | golden payloads from recorded streams; byte-identical request bodies vs step-1 snapshots | enables 9-10 |
| 9 | **Usage normalization.** One `Usage{input, cacheRead, cacheWrite, output}` model; dialect parsers fill it; `StreamStats` exposes `promptTokens` as total input incl. cache reads; read `prompt_cache_hit_tokens` (DeepSeek), `cache_read_input_tokens` (Anthropic, additive not subset), `cached_tokens` (OpenAI); fix Anthropic double count; always request `include_usage` where `usageInStream != never`. | FIX | scenarios E and G expect cached=900 and prompt=210 | **P1 2.5** |
| 10 | **Data-driven pricing** (`pricing.tsv`/array compiled in, `{provider, model glob, in, out, cacheRead, cacheWrite}`), unknown model -> explicit "unpriced" flag surfaced in the footer instead of silent $0; record usage for discarded/failed attempts (provider returns per-attempt usage through the error or a callback). | FIX | `defaultProviderModel` of every priced provider resolves; cap trips for anthropic row | **P1 2.5** |
| 11 | **Streaming parser fixes:** read `reasoning_content`/`reasoning` independently of `content`; single well-defined `isFinal` (emit once at end of stream, from the stream terminator or EOF, never per chunk). | FIX | scenario C expects thoughts='thinking...'; `finals==1` | **P1 2.4** |
| 12 | **Concurrency:** `std::atomic<std::shared_ptr>` or a mutex around `provider_`; mutex for model cache and `modelTopKSupport_`; `lastStats_` returned by value under a mutex or an atomic snapshot; split `abortGeneration` (cut one generation) from operator stop (`throw Cancelled`). `curl_global_init` once in `main`, `CURLOPT_NOSIGNAL=1`. | none | TSAN run of a test that calls `listModels` + `generateStream` + `requestStop` concurrently | P1 2.10 |
| 13 | **Credentials:** `ICredentialSource` chain, default = env only; file sources behind explicit manifest/CLI opt-in with a one-line "using key from X" log; reject keys containing CR/LF; Codex preset stops consulting `OPENAI_API_KEY`; don't pass keys into the sandbox. | FIX (opt-in) | tests with a temp `$HOME`; header-injection test | P1 S1, S2, S4, S7 |
| 14 | **Cleanup:** delete or implement the dead tool-role mapping and `supportsTools`; move 200 context-window ids to a data file (`models.tsv`); remove the 6 copies of fake-provider boilerplate in tests in favor of `ScriptedProvider`; fix the misplaced comment at hpp:339-340. | none | existing suite | P2 |

Smallest high-value order if time is short: **2, 5+6, 9, 11** (all the proven correctness bugs), then 7 (kills the string-compare class), then 3/12.

---

## 7. Evidence log

Build and run (scratch only):
```
g++ -std=c++17 -O0 -g -fsanitize=address -I<prov-copy> proof/t.cpp prov-copy/src/providers/generic_openai.cpp -lcurl -ljsoncpp -lpthread
python3 proof/srv.py &   # 127.0.0.1:18777 fake SSE server
./proof/t
```
Output (verbatim):
```
[A mid-stream reset+retry] tokens='Hello world Hello world !' thoughts='' finals=2 anyContent=1 finish='stop' lastError='' exc='' prompt=0 ...
[B usage chunk w/o trailing blank line] tokens='hi' finals=0 anyContent=1 finish='stop' ... prompt=0 compl=0 total=0
[C content:"" + reasoning_content] tokens='answer' thoughts='' finals=2 ...
[D HTTP200 JSON error] tokens='' finals=1 anyContent=0 finish='stop' lastError='' exc='' ...
[E deepseek cache_hit usage] tokens='x' finals=2 ... prompt=1000 compl=10 cached=0 total=1010
[F anthropic error event @200] anyContent=0 finish='error' lastError='' exc='' ...
[G anthropic cache usage] tokens='ok' finish='end_turn' prompt=410 compl=20 cached=5000 total=430
subq getTemperature()=0.3
cost deepseek-chat 1M in/1M out = 0
cost deepseek-v4-flash 1M in(900k cached) = 0.0392
cost anthropic claude-sonnet = 0
```
Request bodies captured at `proof/reqs.log` (opencode-go+subq-savant: `temperature:0.3`, no `prompt_cache_key`; subq: `temperature:1.0` + `prompt_cache_key`; ollama: `reasoning_effort:"high"`; anthropic: `temperature`+`top_p`+`top_k`, tool turn as `[tool result t #id1] res` in a user message).

Not done: no live API calls; Anthropic/Codex/Gemini/DeepSeek upstream contract claims (marked SUSPECTED) were not exercised; the repo's own test suite was not run (provider layer has no tests that touch these paths); TSAN/race findings are by reading. `make` targets were not built; only `generic_openai.cpp` was compiled standalone.
