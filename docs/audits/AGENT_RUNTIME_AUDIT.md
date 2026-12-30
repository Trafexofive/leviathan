# Agent Runtime, Execution, Parsing — Big Audit

Scope: `src/core/agent*`, `src/core/loop/*`, `src/core/delegate/*`, `src/protocol/*`,
`src/utils/process.*`, `src/tools/*`, `src/sandbox/*`, `src/economy/*`,
`src/session/*`, `src/server/*`, and the tests/docs that claim coverage.

Method: source inspection of the working tree, plus the existing built unit binaries
(`build/parser-test`, `build/protocol-test`, `build/compaction-test`) run in an
isolated `HOME`/`LEVIATHAN_HOME`. No live LLM/network calls; no source, build, or
commit edits were made.

Results of the existing binaries that were present and runnable:

- `parser-test`: 25 passed, 0 failed.
- `protocol-test`: 29/29 passed.
- `compaction-test`: PASS (including 10k-case fuzz and atomic-archive tests).
- `session-test` did not finish within 60s in an isolated environment; result inconclusive.

> Snapshot note: `src/server/server.cpp` and `src/server/server.hpp` were modified in
> the working tree while this audit was being written (dirty tree; see §2.1). Findings
> for the server are against the file contents at the time of reading. Some WS issues
> from the committed version (raw `&ws` capture, global `request_id` key) were already
> partially addressed by that in-progress edit; the working-tree server does not compile
> as-is.

---

## 1. Executive verdict

**Solid pieces**

- The streaming parser's core state machine handles split tags, response-code-span
  literals, nested `</action>` inside JSON strings, provisional action cards, duplicate
  ID remapping/replay, hollow-body rejection, forged `<result>` rejection, and
  `depends_on`/async coherence. Existing parser/protocol tests pass.
- Protocol event storage (`ProtocolLog`) is mutex-protected; session save uses
  temp-file + rename; compaction has real invariant tests, archive fail-closed logic,
  and a property fuzz test.
- Tool execution is routed through one bounded process runner in the main path
  (`process::run`), with non-blocking pipes, output caps, and process-group kill.

**Fragile pieces**

- The parser's cancellation/timeout contract is not real: `waitForActions()` claims
  to abandon work but blocks on `std::future` destruction, and tool subprocesses do not
  observe `RunControl`.
- The parser and agent runtime have several unprotected cross-thread mutations:
  async actions share `Parser` result state and `Agent` maps/strings without
  synchronization.
- Retry resets clear parser idempotency state and wipe the entire `ProtocolLog`
  (including previous turns/exchange markers). A transport error after an action can
  duplicate side effects.
- The sandbox policy is bypassable by relative paths (`..`), aliases
  (`simple_fs_write`, `curl`, `cat`, …), `argv` exec with no `command`, and symlinks.
- `process::run` can terminate the whole CLI process with `SIGPIPE` on a closed stdin
  pipe (CLI/TUI never ignores SIGPIPE).
- Server mode has raw pointer lifetimes, a non-building in-progress refactor, and
  concurrent-prompt holes in `/v1/chat/completions`.
- Action dedup caches non-`fs_write` side-effecting tools (including `exec`) across
  turns and iterations, returning stale results without re-execution.
- Several claimed guarantees in README / `docs/SERVER_MODE.md` /
  `docs/LEVIATHAN_PERFORMANCE.md` are not backed by code or tests.

Overall: the parser's happy path is reasonably mature; execution safety, concurrency,
cancellation, retry isolation, sandbox enforcement, and persistence ordering are not
production-grade.

---

## 2. Ranked issues

Severity: **P0** = data loss/crash/security boundary break or guaranteed contract
break; **P1** = serious correctness/availability/concurrency defect reachable in
normal use; **P2** = robustness/design/observability debt.

### P0

#### P0-1 — CLI/TUI can be killed by SIGPIPE from `process::run`
- Evidence: `src/utils/process.cpp:176-188` (`write(inPipe[1], ...)`), signal setup
  in `main.cpp:45-47` (only SIGINT/SIGTERM/SIGWINCH). `SIGPIPE` is only ignored by
  `httplib::Server` in the server process (`vendor/httplib.h:6087`), not by the CLI/TUI.
- Trigger/repro: run an `exec`/script tool with a non-empty stdin payload whose child
  exits or closes stdin early (e.g. `command: "true"`, `stdin: <large text>`), or any
  command that does not consume stdin. When the child closes `inPipe[1]`'s read end,
  the next non-blocking `write()` delivers SIGPIPE; default disposition terminates
  `leviathan`.
- Impact: whole agent process dies mid-turn; unsaved runtime state is lost.
- Root cause: no `signal(SIGPIPE, SIG_IGN)` / `MSG_NOSIGNAL` equivalent for pipes.
- Minimal fix: ignore SIGPIPE once at process entry (`main.cpp` and `server_main.cpp`)
  and treat `EPIPE` in `process::run` as child-closed-stdin (close pipe, continue).
- Test to add: `process::run` test with `stdinText` > pipe buffer and child `true`;
  assert no process death and `exitCode == 0`.

#### P0-2 — Streamed `<response final="true">` never sets `finalResponseSeen_`; post-final actions still execute
- Evidence: `src/protocol/parser.cpp:137-159` handles the streaming response path and
  emits `is_final` metadata from `responseAttrs_`, but never assigns
  `finalResponseSeen_ = true`. The only assignment is in `handleResponse()`
  (`src/protocol/parser.cpp:643-653`), which is bypassed for normal streamed
  `<response>` blocks because the streaming branch intercepts them.
- Trigger/repro: feed `<response final="true">done</response><action type="tool"
  name="exec" id="x">{"command":"touch /tmp/pwn"}</action>`. `handleAction()` sees
  `finalResponseSeen_ == false` and executes the action.
- Impact: violates the documented CANON/no-actions-after-final contract; model can
  cause side effects after its final answer; `forceResultFollowup`/completion logic can
  also be confused.
- Root cause: enforcement state only updated in the non-streaming legacy handler.
- Minimal fix: set `finalResponseSeen_ = true` in the streaming close branch when
  `final == "true"`, before clearing `responseAttrs_` (or route both paths through one
  close handler).
- Test to add: parser test asserting ACTION_START/executor count is zero for actions
  following a streamed `final="true"` response; and a non-final response followed by an
  action still executes.

#### P0-3 — Sandbox policy bypasses (relative path, alias, argv, symlink)
- Evidence:
  - Relative paths are unconditionally allowed: `src/sandbox/policy.hpp:259-266`
    (`if (path[0] != '/') return true;`), so `../../etc/passwd` passes `fs_read`/
    `fs_write`/`list`/`grep`.
  - Validation matches only exact names: `policy.hpp:44` (`exec`), `:59`
    (`fs_write`), `:77` (`fs_read/list/grep`), `:90` (`web_fetch`). Aliases
    (`read`, `cat`, `write`, `save`, `curl`, `http`, `run`, `cmd`, …) are resolved
    later in `src/tools/internal_tools.cpp:10-20` and `src/core/agent_tool_dispatch.cpp:237+`.
    `simple_fs_write` is a registered name (`internal_tools.cpp:36+`) but is not
    checked by the sandbox.
  - `exec` validation extracts only `command`/`cmd` (`policy.hpp:410-423`) and ignores
    `argv`; with `shell=false` + `argv` the extractor can return empty and skip the
    whitelist entirely. `programName()` also does not parse shell metacharacters.
  - Path checks are lexical only (`lexically_normal`, `policy.hpp:143`, `:267-275`);
    no `weakly_canonical`/`realpath`, so a symlink inside the workspace escapes.
  - `rewritePath` also only handles exact names (`policy.hpp:117-127`), so alias paths
    are not rewritten.
- Trigger/repro: enable a sandbox with `allowed_paths: [workspace]` and run
  `<action name="fs_read">{ "path": "../../etc/passwd" }</action>` or
  `<action name="cat">...`, `simple_fs_write ../x`, `exec` with
  `argv: ["/bin/sh","-c","id"]` and no `command`.
- Impact: sandbox is not a capability boundary; unintended host file read/write and
  arbitrary command execution.
- Root cause: name-based validation duplicated from dispatch, lexical-only path
  checks, no canonicalization, aliases not normalized before validation.
- Minimal fix: canonicalize the tool name once (aliases → canonical) before
  validation/dispatch; resolve paths with `weakly_canonical`/`realpath` against the
  workspace before checking; reject relative paths that escape after `..` resolution;
  for `exec`, validate `argv[0]` when `argv` is used and parse shell commands
  conservatively or reject shell metacharacters when a whitelist is active; add alias
  invalidation tests.
- Tests to add: policy tests for `../../etc/passwd`, symlink to `/etc/passwd`,
  every alias name, `simple_fs_write`, `exec` with argv, `web_fetch` alias, and
  `rewritePath` through an alias.

#### P0-4 — Workflow `parallel_race` detaches threads that reference a dead stack runtime; losers run uncapped
- Evidence: `src/core/delegate/workflow.cpp:171-220`. Workers capture `[&, s]`, call
  `rt.executeTool` / `rt.executeAgent` through `&rt` (`:179-185`), and are detached at
  `:220`. `rt` is a local `WorkflowRuntime` in `handleWorkflowDelegate`; it is destroyed
  when the function returns. Detached loser threads can still be executing lambdas that
  reference `rt` and `this`.
- Trigger/repro: any workflow step type using `parallel_race` where at least one branch
  takes longer than the 1s wait window (agent/tool step). After `handleWorkflowDelegate`
  returns, a loser thread calls through the destroyed `rt`.
- Impact: use-after-free / crash; unbounded orphan LLM/tool work after the race;
  shared sub-agent objects mutate without `subAgentRunMus_` locking; no iteration cap or
  wall-time clamp on workflow child agents (`workflow.cpp:46-85` bypasses the
  `handleAgentDelegate` clamp at `delegate/agent.cpp:176-188`).
- Root cause: detached lambdas capturing stack references, no join/ownership/cancel,
  and a seconds-long hardcoded race timeout.
- Minimal fix: join or cancel workers before returning; copy needed callbacks by value
  or capture a `shared_ptr` runtime; propagate stop to losing branches; serialize
  child-agent access using the same per-child mutex/cap logic as `handleAgentDelegate`;
  return only after all workers have either stopped or been intentionally detached with
  fully owned state.
- Test to add: workflow `parallel_race` with a slow fake tool/agent branch that outlives
  the 1s window (ASan/TSan), asserting no crash/UAF and bounded completion.

#### P0-5 — Server working tree does not compile and still has pointer-lifetime races
- Evidence (working tree at audit time):
  - `src/server/server.hpp:98` changes `agents_` to
    `std::map<std::string, std::shared_ptr<AgentInstance>>`, but
    `src/server/server.cpp:846` still calls `std::make_unique<AgentInstance>()`;
    `server.cpp:135` still declares `std::unique_ptr<AgentInstance>* instPtr`;
    `LeviathanServer::getInstance` is declared (`server.hpp:115`) but has no definition.
  - `doPrompt` (`server.cpp:128-141`, `:178-186`) still takes a raw `Agent*` from
    `getAgent()` and a map-element pointer outside `agentsMtx_`; `removeAgent`
    (`server.cpp:856-863`) checks `busy` then erases. Between `getAgent()`/`instPtr`
    acquisition and `busy.exchange(true)` a delete can erase the instance.
  - `/v1/chat/completions` (`server.cpp:227-303`) reuses an agent from `X-Session-Id`
    with no busy guard and no mutex; two concurrent requests call `prompt()` on the
    same `Agent` (history_, protocol_, provider state races).
  - REST `doPrompt`'s SSE callback appends to `res.body` from the `Agent` callback
    thread; with async tool/child progress forwarding those callbacks can originate off
    the HTTP handler thread.
  - `server_main.cpp:19-35` defaults `cfg.host` to `0.0.0.0` with empty API key and no
    loopback guard; only folded `cmdServe` (`src/cli/serve.hpp:25-31`) refuses that.
- Trigger/repro: compile server target (`make`/`leviathan-server`) in current tree;
  or run `leviathan-server` on default args (open non-loopback listener with no auth);
  or send concurrent `/v1/chat/completions` with the same `X-Session-Id`.
- Impact: build failure in current working tree; UAF/race in REST/WS session lookup;
  concurrent prompt corruption; unauthenticated network exposure via `leviathan-server`.
- Root cause: in-progress refactor not completed; raw pointers across map locks; no
  per-agent execution mutex in REST/OpenAI routes; duplicated entrypoint policy.
- Minimal fix: finish shared_ptr migration (`make_shared`, define `getInstance`, hold
  the shared_ptr for the turn), delete the old raw `instPtr` path; add a per-instance
  prompt mutex/busy claim shared by REST, OpenAI-compat, and WS; guard batched SSE
  writes with a mutex; move the loopback/no-token refusal into `LeviathanServer`
  construction (or `server_main.cpp`) so both entrypoints enforce it.
- Test to add: server compile gate; unit/integration tests for concurrent prompts on
  one session (expect 429/queue), delete-vs-prompt race under ASan/TSan, and default
  `leviathan-server` refusing non-loopback bind without a token.

### P1

#### P1-1 — `waitForActions()` timeout/cancel is fake and can block for the full tool timeout
- Evidence: `src/protocol/parser.cpp:1157-1196`. Futures are moved out of `futures_`
  (`:1158-1161`); on deadline or `!g_running` the function returns `false` while the
  local `std::vector<std::future<void>>` is destroyed. `std::async(std::launch::async)`
  futures block in their destructor until the async task finishes. `run_loop.cpp:397-408`
  treats `false` as "pending async work was abandoned" and finishes the turn.
  `process::run` has no run-control check at all (`src/utils/process.cpp:120-195`).
- Trigger/repro: `exec` with `timeout: 600` sleeping, or a slow sub-agent, then press
  Ctrl-C. `waitForActions` sees `!g_running`, returns false — after the future
  destructor blocks for the remaining child runtime. The turn says timeout/abandoned
  only after the work already completed, and its results are discarded.
- Impact: cancel/escape latency equals tool timeout (up to 600s); timeout path cannot
  actually stop a running tool; misleading "abandoned" result; background children keep
  running.
- Root cause: `std::async` future ownership moved to a local and dropped on non-ready
  paths; no cancellation propagation into the child process/agent; no detached/managed
  action executor.
- Minimal fix: keep futures in a member/pool with explicit cancellation generation;
  give `process::Spec` a stop-check callback/atomic and kill the process group when the
  run is stopped; for async actions, don't destroy a future until the task is observed
  done (or run tasks on a managed thread pool with joinable/cancellable handles).
- Test to add: parser/action test with a blocking executor + `g_running=false`, assert
  `waitForActions` returns within bounded ms and the executor observes cancellation;
  process test that kills a sleeping child promptly.

#### P1-2 — Retry reset wipes prior protocol events and clears idempotency; transport errors can duplicate side effects
- Evidence: `src/core/loop/stream.cpp:41-51` on any retry calls `protocol_.clear()`
  (clears the entire session event log and exchange markers, not just the current
  attempt) and `parser.reset()`. `Parser::reset()` (`src/protocol/parser.cpp:1246-1272`)
  clears `usedActionIds_`, `retainedResults_`, `results_`, `actionFailCount_`, but does
  NOT clear `futures_` (`futures_` is not touched). `classifyTransportError`/
  `decideTransportCatch` retry transient errors even after content/actions were
  received (`agent_run_helpers.hpp:660-760`).
- Trigger/repro: model emits an action that executes a mutating tool, then the HTTP
  stream drops with a transient error → retry attempt resets `usedActionIds_` and the
  same action ID can execute again. Also any retry in turn N clears all previous
  protocol events (`protocol_.clear()`), so resumed UI history/undo markers are lost.
- Impact: duplicate file writes/commands; stale/duplicated cross-attempt result writes;
  lost UI timeline history and broken `popLastExchange()` after a retry.
- Root cause: attempt-scoped reset implemented on session-global state; no attempt
  scoping in `ProtocolLog`; no rule that retries must not re-execute already-run action
  IDs.
- Minimal fix: preserve `usedActionIds_`/`retainedResults_` across attempts (or scope
  them per prompt, not per attempt); remove `protocol_.clear()` and instead truncate
  only events added during the failed attempt (store attempt epoch index); wait/join or
  cancel futures before reset; add a "retry after content" guard that refuses retry
  after actions executed unless the provider failure is clearly pre-execution.
- Test to add: stream test where a scripted provider emits an action then throws a
  retryable error; assert executor count == 1, prior protocol events survive, and
  exchange markers remain.

#### P1-3 — Async action execution races on Parser result state and Agent mutable state
- Evidence:
  - `Parser::executeAction` `doExecute` calls `resolveVars(a->params)` and
    `resolveVars(a->content)` without holding `mtx_` (`src/protocol/parser.cpp:1053-1057`)
    while other async futures write `results_` under `mtx_` (`:1062-1064`). Two
    concurrent async actions can read/write `results_` concurrently.
  - `trackRepeatFailure` increments `actionFailCount_` without the lock
    (`parser.cpp:898`) while successful `doExecute` erases under lock (`:1066`).
  - `handleActionExecute` mutates `actionResults_`, `executedActions_`, `rawLlOutput_`,
    `iterationRuntimeOutput`, `protocolResults_`, and `protocol_` from whichever thread
    the action runs on (`src/core/delegate/action.cpp:53-130`), with no mutex. Two
    `ASYNC` tools or two `AGENT` actions run in parallel (`parser.cpp:1075-1091`).
  - `handleProtocolEvent` similarly appends `history_`/`protocol_` from async completion
    paths (`src/core/loop/protocol.cpp:102-290`, `ACTION_RESULT` is ignored but
    `ERROR`/other paths are not all serialized).
- Trigger/repro: emit two `<action mode="async">` tools in one batch that both access
  `${other.result}` or run long tools, or two `type="agent"` actions in parallel;
  run under TSan.
- Impact: data races/UB, lost results, corrupted history/protocol events, occasional
  crashes; worst under free-model large batches.
- Root cause: parser treats actions as independent futures but shares non-thread-safe
  agent/parser containers; locking only covers the result-map insert, not the rest of
  action dispatch.
- Minimal fix: either serialize all action side effects through a single executor
  queue/thread, or add a dedicated run mutex around `resolveVars` + `handleActionExecute`
  mutable-state mutations and `results_` reads. Do not emit/callback while holding the
  parser mutex.
- Test to add: TSAN test with two concurrent async actions mutating/reading shared
  results, and a test with two async exec/fs_write actions asserting deterministic
  results and no crashes.

#### P1-4 — Action dedup returns stale cached results for side-effecting tools and across turns
- Evidence: `src/core/delegate/action.cpp:53-73` dedups by
  `name + params + content`; `mutatesState` is true only for exact
  `expandedAction.name == "fs_write"` (`:56-58`). `exec`, `simple_fs_write`, script
  tools, `artifact`, `web_fetch`, etc. are cached. The cache `executedActions_` is
  persisted/restored in checkpoints (`src/core/agent_session.cpp:559-562`), and only
  cleared on `fs_write` success or `clearHistory()`.
- Trigger/repro: call `exec {"command":"git status"}` → commit/modify repo externally
  or via another command → call the same `exec` command again in the same or next turn;
  `action.cpp:61-70` returns the old JSON without executing. Or call
  `simple_fs_write` twice with same content after external changes.
- Impact: stale tool results, skipped tests/builds, model reasoning on stale state;
  persisted cache means even a new turn can skip execution.
- Root cause: dedup intended for idempotency of read-only calls but applied as a
  cross-turn general cache with an incomplete mutating-name list.
- Minimal fix: restrict dedup to an explicit read-only allowlist and scope it to a
  single generation (clear at iteration/turn boundary); invalidate the entire cache on
  any state-mutating tool/exec; never persist `executedActions_` across sessions unless
  explicitly read-only.
- Test to add: action-dispatch test executing the same `exec`/script tool twice with a
  side effect that changes output; assert two executions and different results; session
  reload test asserting cache is not carried over.

#### P1-5 — Uncaught `std::stoi` on action attributes can abort the turn/process
- Evidence: `src/protocol/parser.cpp:729-732`:
  `action->timeout = std::stoi(timeoutIt->second);` with no try/catch or validation.
  `timeout`/attrs values are model-controlled (`parseAttrs` accepts any string).
  `buildAction` is called from `feed()` inside the provider stream callback; a thrown
  exception propagates through the provider's C callback boundary or is caught as a
  provider error by `streamUntilSettled` (`src/core/loop/stream.cpp:160+`).
- Trigger/repro: `<action type="tool" name="sleep" id="s" timeout="abc">{}</action>`
  or a very large integer. Also malformed attributes with huge numbers in other fields
  can throw (e.g. `std::stod` in manifest parsing is separate).
- Impact: protocol input crashes/aborts the turn instead of producing a protocol_error;
  potential terminate if crossing a `noexcept`/C callback.
- Root cause: unchecked numeric parsing of model input.
- Minimal fix: parse with `std::strtol`/`from_chars` + range clamp (e.g. 1..600) and on
  failure emit a protocol_error result for that action id rather than throwing; wrap
  all `buildAction` parse paths in a no-throw boundary.
- Test to add: parser test with non-numeric/overflow `timeout`, `depends_on` malformed
  values; assert protocol_error/no crash and other actions still run.

#### P1-6 — `flush()` at EOF leaks partial protocol markup as TEXT and leaves parser mode latched
- Evidence: `src/protocol/parser.cpp:41-61`. `flush()` ignores `inResponse_` and
  `inThought_`; it strips `<...>`-looking spans from the remainder and emits everything
  else as `TokenEvent::TEXT` (`:60`). It does not reset `inResponse_`/`inThought_`,
  does not emit a response close, and does not produce a protocol_error for an
  unterminated `<action>`.
- Trigger/repro: provider finishes after `<response final="true">partial body` without
  `</response>`; or after `<action ...>{...` without `</action>`. Observed result:
  body/tail emitted as TEXT (routed to thought/noise), not RESPONSE; partial action
  silently discarded or its tail leaked; `generationSettled()` stays false due to
  latched `inResponse_`/`inThought_` (`:1296-1305`) until `clearResults()`.
- Impact: lost final answer on truncated streams; fake thought noise; loop may burn an
  iteration or report protocol stall instead of a clean truncated-response error.
- Root cause: finalization path bypasses the streaming modes and never validates
  open tags.
- Minimal fix: make `flush()` mode-aware: close/emit RESPONSE/THOUGHT remainder using
  the current mode, mark an unterminated action as protocol_error with its id, and
  reset open-tag state. Add an explicit "stream truncated" diagnostic.
- Test to add: parser tests for unterminated response, thought, action, and split
  closing tag at EOF; assert final body is RESPONSE and no state remains latched.

#### P1-7 — Provisional action streaming is O(n²) and unbounded in memory; contradicts performance claim
- Evidence: `src/protocol/parser.cpp:280-305` runs on every feed while an action body
  is incomplete: `std::string partialBody = buffer_.substr(contentStart);` copies the
  entire body, then `buildAction("", openAttrs)` and `emit(...)` with a full copy each
  time. `readPos_` stays at the opening `<action` while streaming (`:306`), so
  `compactBuffer()` (`:65-76`, threshold 64KiB based on `readPos_`) cannot release the
  buffer; a never-closed/large action grows without a size cap. `buildAction` also
  parses attributes and builds JSON-like structures each byte.
- Trigger/repro: feed a 128KiB–multi-MiB `<action>` body one byte at a time, or a
  never-closed action. This is exactly the workload claimed at
  `docs/LEVIATHAN_PERFORMANCE.md:10-13` (128KiB action ~12–13ms).
- Impact: CPU/memory DoS on large tool arguments or a stalled action; the documented
  performance gate is inconsistent with this code path (perf-test binary is absent from
  `build/` and not in `all-tests`, Makefile:801).
- Root cause: per-token full snapshot construction instead of incremental delta
  tracking; no max action-body/buffer limit.
- Minimal fix: track a `provisionalBodySent_` watermark and emit only slices
  (`buffer_.substr(provisionalBodySent_, ...)`) or defer body updates to a throttled
  interval; move provisional emission out of the per-byte hot path; cap `buffer_` and
  action body size with a protocol_error; compact by consuming scanned-unactionable
  prefixes (or bound input).
- Test to add: perf regression gate for 128KiB action body; memory cap test for an
  action never closed; assert CPU/memory bounds.

#### P1-8 — Duplicate-ID replay returns early without `dispatchPending()`, stranding dependents
- Evidence: `src/protocol/parser.cpp:600-612` (replay path) returns before
  `dispatchPending()`. Normal execution and `injectResult` call `dispatchPending()`
  (`:1095`, `:1151`). A pending action whose `depends_on` references the replayed ID
  remains in `pending_`; at end of iteration `clearResults()` clears `pending_`
  (`:1212-1225`) with no error.
- Trigger/repro: iteration N runs action `a`; iteration N+1 model re-emits
  `a` (replayed) and emits `b depends_on="a"`. `b` is queued in `pending_`, never
  dispatched, and silently disappears; `allResults()` lacks `b`.
- Impact: silent loss of dependent actions; loop sees fewer results than emitted;
  model may retry with new IDs.
- Root cause: replay branch early return skips dependency scheduler.
- Minimal fix: after inserting replay result/completed flag, fall through to
  `dispatchPending()` before returning (without re-emitting ACTION_START/execution).
- Test to add: parser test: clearResults, replay `a`, emit `b depends_on="a"`; assert
  `b` executes exactly once and results contain both.

#### P1-9 — Cost/money cap is ineffective for most providers and uncounted streams
- Evidence:
  - `src/core/cost.hpp:16-28` `pricingFor()` returns zero/unknown for every model
    except `deepseek-v4-pro`/`deepseek-v4-flash` (and free/local routes). Any metered
    OpenAI/Anthropic/Groq/OpenRouter model gets cost 0 → `maxCostUsd` never trips.
  - `recordUsage()` is only called after a successful `streamUntilSettled`
    (`src/core/loop/run_loop.cpp:355`); thrown transport errors and cancelled streams
    do not account usage already consumed.
  - Compaction's `summarize_llm` call invokes `provider_->generate(msgs)` directly in
    `applyCtxEconomyInPlace` (`src/core/agent_prompts.cpp:720-746`) without
    `recordUsage` and without checking `maxCostUsd`.
- Trigger/repro: set `max_cost_usd: 1.0` with an unsupported metered model and stream
  repeatedly; cap never triggers. Or use `summarize_llm` with a paid provider; summary
  cost isn't counted.
- Impact: budget enforceability failure; misleading spend telemetry; uncounted
  summary cost.
- Root cause: tiny hardcoded pricing table; usage accounting only on one success path;
  summary call bypasses the agent usage accounting API.
- Minimal fix: provide pricing for all providers/models (or fail closed: unknown
  metered model → explicit warning/estimated cost), record usage in every provider
  call path including retries/summary, and check budget before/after every generation
  including compaction summary.
- Test to add: unit test `estimateCostUsd` for each configured provider/model, budget
  cap test with a scripted provider returning usage, summary-call accounting test.

#### P1-10 — Persistence ordering/atomicity: compaction happens after save; UI timeline merge can lose records
- Evidence:
  - `run_loop.cpp:734-751` calls `saveSession()` and `saveStateCheckpoint()` before
    `applyCtxEconomyInPlace()`; any trim/compaction applied at turn end is not written
    to disk until a later save. A crash/exit after return can resume the pre-compaction
    history (or a different checkpoint than memory).
  - `lastCompactNote_` is a member that is re-emitted on every prompt/iteration whenever
    non-empty (`agent_prompts.cpp:293-294`), so a stale TAIL/COMPACT harness line
    persists into all future turns until overwritten.
  - `SessionManager::save` writes `.tmp` but does not check stream state or rename
    error (`src/session/manager.cpp:196-199`); `saveStateCheckpoint` similarly writes
    and renames without checking write errors (`agent_session.cpp:617-622`). A full
    disk/crash can replace a valid file with truncated JSON.
  - `AsyncUiTimelineWriter::write_` does load → modify → save on a separate
    `SessionManager` (`src/session/controller.hpp:221-250`) while `Agent::saveSession`
    does its own load/merge/save (`agent_session.cpp:346-447`). `ioMutex` only locks
    individual load/save calls, not the read-modify-write transaction; a timeline flush
    can overwrite newly appended records/metadata with its stale loaded snapshot
    (lost-update race). A timeline write for a missing session can also create a
    zero-record session file.
- Trigger/repro: timed concurrent `saveSession` + UI timeline flush; or inspect saved
  session after a turn that compacted at exit; or simulate full disk during save.
- Impact: lost chat history/metadata; checkpoint/history divergence; corrupt JSON after
  crash/full disk; repeated stale harness notes in prompts.
- Root cause: non-transactional read-modify-write; ignoring I/O status; economy applied
  after persistence; note lifecycle not one-shot.
- Minimal fix: apply economy before save (or save again after); check all stream/rename
  results and use a single locked read-modify-write helper in `SessionManager` (with
  `.tmp` cleanup); never create session files from the timeline writer for unknown
  ids; clear `lastCompactNote_` after it has been emitted once (or scope to the
  iteration/turn where compaction ran).
- Test to add: crash-simulation tests for truncated tmp/rename failure; concurrent
  save + timeline merge test asserting no lost records; persistence test asserting
  post-compaction history equals disk after `prompt()`; prompt test asserting a
  compaction note appears only in the affected turn.

#### P1-11 — Tools never validate parameters against declared schemas; malformed inputs reach implementations
- Evidence: `tools::Tool::validateParams()` is defined at `src/tools/tool.hpp:168-178`
  but grep shows no call sites; `Agent::dispatchTool` only checks sandbox, manifest
  membership, and ad-hoc hollow checks in the parser. Tool schemas are exposed to the
  model but not enforced at execution.
- Trigger/repro: send `fs_write` with `content: 123`, `exec` with `timeout: "x"`,
  `grep` missing pattern, or an unknown/extra type. Many implementations dereference
  `p["..."].asString()`/`.asInt()` directly (e.g. `fs_write.cpp:...`,
  `exec.cpp:70-85`), relying on jsoncpp conversions or throwing into the generic tool
  catch; scripts receive arbitrary shapes.
- Impact: inconsistent error surfaces (`success:true` with weird output vs thrown tool
  error), model gets cryptic failures, script tools may crash or misbehave; schema
  drift between manifest and execution.
- Root cause: validation method exists but dispatch never invokes it.
- Minimal fix: call `validateParams` (and a JSON-schema type checker for declared
  fields) before `execute`; return a structured `success:false` JSON validation error
  with the missing/invalid field; run script tools with the same validation.
- Test to add: dispatch tests with missing/invalid required params for each built-in
  and a script tool; assert structured error and no execution.

#### P1-12 — Session/checkpoint JSON assumes field types and can throw/silently truncate
- Evidence: `loadStateCheckpointJson` calls `.asString()` on `env`, `history`,
  `context_feeds`, `executed_actions` values without checking type
  (`src/core/agent_session.cpp:510-573`); `SessionManager::load` calls
  `rv.get("role", ...).asString()` / `content.asString()` (`manager.cpp:100-140`);
  malformed/corrupt or hand-edited JSON with a number/null where a string is expected
  can throw `Json::LogicError`. `loadStateCheckpoint` catches all (silently ignoring
  corruption), but `loadSession` path in `prompt()` is not wrapped; errors can escape
  into `prompt()`/UI. Checkpoint save also does not validate writes (see P1-10).
- Trigger/repro: edit a session/state file to put `"content": 123` or `"env": {"x": null}`,
  then resume.
- Impact: resume crash or silent fallback to empty history; unreadable sessions.
- Root cause: unchecked JSON type assumptions; fail-soft catch hides real corruption.
- Minimal fix: type-check every field before extraction (`isString()`/fallback +
  warning); wrap `loadSession` in error reporting/backup; validate checkpoint/session
  load in tests.
- Test to add: corrupted-type session/checkpoint fixtures; assert load survives with
  preserved valid records or a clear error, never throws.

### P2

#### P2-1 — Attribute/tag parsing edge cases
- Evidence: `processBuffer` finds the opening-tag end with `buffer_.find('>', readPos_)`
  (`src/protocol/parser.cpp:192`) ignoring quoted attribute values; an attribute value
  containing `>` truncates the tag. `parseAttrs` only accepts double-quoted values
  (`:538-563`); single-quoted `name='tool'` yields no attrs (missing name protocol
  error). Outside response/thought, a literal `<` in plain text starts unknown-tag
  handling and consumes text up to the next `>` (`:198-240`). `identifyTag` only knows
  six names; unknown open tags are dropped silently.
- Trigger/repro: `<action type="tool" name="exec" id="x" label="a>b">...</action>`;
  `<action name='exec' ...>`; bare `"2 < 3 and 5 > 4"` between tags.
- Impact: corrupted action dispatch/ID, dropped text, confusing protocol errors.
- Fix: quote-aware scanning for `>`, accept single quotes and basic XML entities,
  treat `<` not followed by a known tag name (and not a close tag) as text in text mode,
  surface unknown protocol-looking tags as diagnostics rather than silently eating.
- Test: add token-split parser tests for all three cases.

#### P2-2 — Duplicate/divergent script-tool execution paths
- Evidence: `src/tools/tool.hpp:230-345` (`Tool::executeScript`, shell string with
  hardcoded 30s `runShell`, no stdin contract, `2>/dev/null` swallowing errors) vs
  `src/core/agent_tool_dispatch.cpp:380-493` (`executeScriptTool`, argv + stdin JSON +
  per-tool timeout + build check). The latter is used by `Agent::dispatchTool` for
  script tools in `tools_`, while registry/legacy callers use `Tool::executeScript`;
  behavior, timeout, error text, and sandbox checks differ.
- Impact: same manifest tool behaves differently depending on caller; hidden errors;
  inconsistent timeouts; duplicated maintenance.
- Fix: make `Tool::executeScript` delegate to one shared implementation (with stdin
  contract, bounded timeout, and explicit error reporting) or remove the legacy path.
- Test: test script tool via both registry and agent dispatch asserting identical
  stdin/argv/error semantics and timeout.

#### P2-3 — Dead/legacy protocol branches and magic defaults
- Evidence: `handleResponse()` (`parser.cpp:640-660`) is unreachable for normal
  streamed responses; `cleanJson()`/`completeJson()` are retained test/legacy helpers
  (`parser.cpp:1450+`); `parseType`/`parseMode` silently default unknown values to
  `TOOL`/`SYNC` (`parser.cpp:1566-1587`) instead of protocol errors; `g_running` /
  `RunControl` TLS is absent in newly spawned async learner threads so
  `runIsActive()` returns true there (`src/core/run_control.hpp:76-82`).
- Impact: confusing contract drift, typos in `type=`/`mode=` silently degrade to sync
  tool calls, cancel doesn't apply to worker threads.
- Fix: remove or route dead handlers; reject/flag unknown type/mode; propagate a
  per-run cancellation token to action worker threads explicitly.
- Test: parser tests for unknown type/mode diagnostics and async cancel propagation.

#### P2-4 — History window/compaction can split action/result pairs; sticky compaction note
- Evidence: `buildSystemPrompt` computes `histStart` as line-count tail
  (`resolveHistoryWindowStart`, `compaction.hpp:980-1008`) after compaction; it does
  not align to user/action-result boundaries. `lastCompactNote_` re-emitted every
  prompt (`agent_prompts.cpp:293-294`).
- Trigger: long session with `historyCap` cutting between an `<action>` line and its
  `<result>` line; later iteration prompt sees only one half. Sticky note appears in
  every subsequent prompt.
- Fix: align window start to a user/turn boundary or keep paired correlation IDs when
  slicing; emit the economy harness once (turn/iteration scope).
- Test: window function test with an action immediately before start; prompt test
  asserting one-shot note.

#### P2-5 — Server/API semantics incomplete vs docs; OpenAI-compat loses conversation and misreports usage
- Evidence: `/v1/chat/completions` loops all `messages` but keeps only the last `user`
  content (`server.cpp:227-232`), ignores system/assistant history; non-stream usage
  sets `prompt_tokens: 0` and `completion_tokens = session` cumulative tokens
  (`server.cpp:298-303`). REST session API lacks `/steer`, `/events` SSE, and queue
  semantics promised by `docs/SERVER_MODE.md`; `doPrompt` returns 429 immediately on
  busy while WS queues. `server_main.cpp` default host/auth mismatch (see P0-5).
- Impact: OpenAI clients lose context; usage/billing display wrong; clients built to
  the documented S1 contract fail.
- Fix: build a proper transcript from all roles for OpenAI-compat (or document
  single-turn), compute per-request usage from stats, implement/remove documented REST
  routes, unify busy/queue behavior across transports.
- Test: HTTP contract tests for multi-turn messages, usage fields, REST queue/steer/
  events, and default bind/auth refusal.

#### P2-6 — No server/process/async/runtime tests in the regression set; performance gates not wired
- Evidence: `Makefile:801` `all-tests` omits `test-compaction`, `test-completion-policy`,
  `test-generation-cut`, `test-iteration-cap`, `test-run-epoch`,
  `test-session-roundtrip`, `test-live-resume-parity`, `test-session-controller`,
  `test-delegate`, `test-sandbox-context`, `test-protocol-noise`, `test-manifest-catalog`.
  No tests under `src/testing` exercise `LeviathanServer`, `process::run`, WS frame
  handling, async action execution, retry-after-action, cost caps, or session
  read-modify-write races (grep confirms only `perf_test`/`session_controller_test`
  mention `AsyncUiTimelineWriter`). `docs/LEVIATHAN_PERFORMANCE.md` gates rely on
  `make test-perf`, which is not part of `all-tests`, and the built tree lacks
  `perf-test`.
- Impact: the runtime/execution/parsing layer's most dangerous paths are unguarded by
  CI; doc claims drift from code.
- Fix: add a focused runtime test target (parser edge cases, process runner,
  sandbox aliases/escape, action dedup/runtime concurrency, retry isolation, server
  REST/WS contracts, persistence races), include it in `all-tests`, and make perf gates
  runnable/required or update docs.

---

## 3. Cross-cutting slop / design debt

1. **Duplicated state machines and parse logic**
   - Parser streaming paths duplicate close handling (`handleResponse` vs streaming
     response branch; `handleThought` vs streaming thought branch; closing-tag alias
     logic repeated in `findClosingTag` and `inStream`).
   - Two variable-resolution engines with different semantics: parser
     `resolveVars` (`parser.cpp:1400+`, default output field heuristic + JSON
     reparse) vs agent `expandValueRefs` (`agent_run_helpers.hpp:300+`, exact-match
     returns full object). Double expansion can change types or resubstitute `${…}`
     inside tool output.
   - Two script-tool executors (P2-2); duplicated XML escaping helpers
     (`agent_xml.hpp`, `shellEscape` copies in `agent_tool_dispatch.cpp`,
     `tools/builtins/common.hpp`, `tools/tool.hpp`).
   - Completion policy vocabulary documented in `types.hpp` comments (normal/autonomous
     → recover/promote) differs from `run_loop_state.hpp` resolution details; state
     flags (`bareTextReminded_`, `incompleteNoted`, `lastSalvage`,
     `lastCompactNote_`, persistent `protocol_`) overlap in responsibility.

2. **God functions / implicit coupling**
   - `Parser::processBuffer()` (~350 lines) mixes streaming modes, tag dispatch,
     provisional UI emission, policy enforcement, and execution; `handleAction` mixes
     dedup, replay, remap, emission, and dispatch.
   - `Agent::runLoop()` (~700 lines) owns setup, prompt build, retry orchestration,
     completion/recovery, history mutation, steering, persistence, and economy.
     `handleActionExecute()` owns expansion, dedup cache, dispatch, timing, protocol
     result emission, and formatting.
   - Agent has ~30 mutable members with no documented ownership/locking; `runControl_`
     is TLS-only, async workers have no token; `protocol_` is internally locked but
     `history_`, `actionResults_`, `executedActions_`, `rawLlOutput_`, `protocolResults_`
     are not.

3. **Unsafe casts/threads/lifetimes**
   - `std::async` futures moved out of parser (`waitForActions`) and destructed on
     non-ready paths (blocking); detached `std::thread` in workflow race captures stack
     `&rt`; server raw `Agent*`/map pointers across lock release.
   - `fork()` in a multithreaded process (`process.cpp:66-101`) then allocates C++
     containers (`buildEnv`, `argvPointers`) and calls `execvpe` after fork. In a
     multi-threaded agent (async actions present), malloc locks inherited in the child
     can deadlock before exec. Use `posix_spawn` or pre-build argv/env before fork and
     only async-signal-safe calls between fork/exec.
   - `Parser` constructs `std::function` event callbacks invoked from async tool
     threads; parser APIs are not documented thread-safe; `emit()` holds `mtx_` on
     some paths (deadlock risk if callback re-enters parser).
   - `parser.feed` calls synchronous tools inline inside the provider stream callback;
     a slow sync tool blocks stream parsing and prevents abort/continue decisions.

4. **Error handling / fail-open paths**
   - `Agent::dispatchTool` `parseToolJson` fallback marks non-JSON output
     `success:true` (`agent_tool_dispatch.cpp:300-310`), masking tool failures.
   - Tools never validate schema (P1-11); `resolveVars` best-effort leaves unresolved
     refs instead of failing action validation.
   - Server `checkAuth` string comparison is not constant-time despite SERVER_MODE doc;
     CORS wildcard enabled by default; default host 0.0.0.0 in `ServerConfig`.
   - Many `catch (...) {}` blocks erase evidence (session/checkpoint/dump/compaction
     paths) while the operator surface gets a generic success/stall.

5. **Stale docs / unbacked claims**
   - `docs/LEVIATHAN_PERFORMANCE.md:10-13` claims 128KiB action 12ms/1-byte chunks;
     current parser provisional path copies the whole body and rebuilds action on every
     feed, and the perf binary is not present/in `all-tests`.
   - `docs/SERVER_MODE.md` claims loopback-only default without token (constant-time
     token compare, REST `/steer`, `/events` SSE, queueing semantics);
     `server_main.cpp` defaults to `0.0.0.0` with no guard, REST has no steer/events
     routes, `doPrompt` rejects busy rather than enqueues, and auth compare is plain `==`.
   - README server bullet (`README.md:380-383`) lists idempotency/queue/steer/cancel
     broadly, but these apply only to WS paths and have TOCTOU/queue edge cases (see
     P2-5 and server reading). Also `README.md:240` etc. are runtime claims not covered
     by tests.

---

## 4. Phased remediation roadmap

No code edits now. Each phase has a gate that should be runnable without live APIs.

### Phase 0 — Stop the bleeding (P0, small diffs)
1. Ignore SIGPIPE in both entrypoints; handle `EPIPE` in `process::run`.
2. Set `finalResponseSeen_` in the streaming response close branch; add post-final
   enforcement test.
3. Fix sandbox name normalization + canonical path checks + argv/alias coverage.
4. Replace workflow `parallel_race` detached-stack-thread implementation with owned
   join/cancel workers; route workflow child agents through the same clamp/lock helper
   as `handleAgentDelegate`.
5. Finish or revert the in-progress server `shared_ptr` refactor so the target builds;
   add per-session prompt mutex/claim shared by REST/WS/OpenAI-compat; move loopback/auth
   guard into `ServerConfig`/`LeviathanServer`.

Verification gates:
- `make test-parser test-protocol test-compaction test-sandbox-context` (add/build if
  missing).
- New compile gate for server target: `make -n …`/actual build in operator-approved
  step (this audit did not build per instruction).
- New unit tests listed in P0 fixes; TSAN on a small server/action harness.

### Phase 1 — Execution/cancellation/concurrency correctness (P1)
1. Rework parser action futures: managed action executor with cancellation token,
   no blocking `std::future` destructor, real deadline/cancel propagation into
   `process::Spec` and child agents; waitForActions returns only after work is
   cancelled/joined or explicitly account for still-running work.
2. Serialize or lock all per-agent mutable action state (`actionResults_`,
   `executedActions_`, `rawLlOutput_`, `iterationRuntimeOutput`, `protocolResults_`,
   `history_`), and make `resolveVars` read results under the parser mutex without
   calling user callbacks under lock. Add TSAN tests.
3. Retry isolation: attempt-scoped parser/protocol state; keep used-action idempotency
   across attempts; stop retrying after an action has executed unless no action was
   dispatched; preserve previous session events on retry.
4. Fix dedup: read-only allowlist, per-generation scope, never persist; invalidate on
   mutating tools/exec.
5. Fix flush/EOF mode handling, no-throw action validation (`timeout`), duplicate
   replay `dispatchPending`.
6. Cap action-body/buffer memory and replace per-byte provisional snapshot with
   throttled/delta streaming.
7. Cost accounting: real pricing coverage, record usage on all paths/retries/summary,
   enforce cap before summary/extra generations.

Verification gates:
- Run `make test-parser test-protocol test-completion-policy test-generation-cut
  test-iteration-cap test-protocol-noise test-sandbox-context test-delegate` (build
  targets as needed).
- Add/run a scripted-provider integration test for retry-after-action, async batch
  concurrency under TSAN, blocking executor cancel, and budget cap.
- Re-run existing parser/protocol/compaction binaries to confirm no regressions.

### Phase 2 — Persistence, server, and API contracts (P1/P2)
1. Transactional session store: single locked load-modify-save, check all I/O/rename
   errors, fsync/backup policy, no timeline-writer orphan creation.
2. Apply economy before final save; clear/scope compaction notes; align history_cap to
   turn/pair boundaries.
3. Complete REST/WS session actor parity: REST queue/steer/events or tighten docs;
   per-session idempotency keyed `(session, request_id)` with atomic check-and-insert;
   attach replay under event-log lock + subscriber registration so no gap/order race;
   SSE response accumulation guarded; OpenAI-compat full message transcript and
   per-request usage.
4. Schema validation on every tool dispatch; unify script-tool execution path.
5. Corrupted JSON fixtures and resume hardening.

Verification gates:
- New server contract tests (REST/WS/OpenAI-compat with a fake provider, no network),
  concurrent prompt/delete/cancel tests, idempotency/queue tests, attach/replay race
  test.
- Persistence crash/concurrency tests (`kill -9`/write-failure simulation; concurrent
  save + timeline writer).
- `make all-tests` after adding the missing test targets and server/process/runtime
  suites.

### Phase 3 — Docs and performance gates alignment (P2)
1. Reconcile `docs/LEVIATHAN_PERFORMANCE.md` with actual parser implementation; make
   `test-perf` part of `all-tests` or mark it optional/current numbers.
2. Update `docs/SERVER_MODE.md` / README to separate implemented S1 behaviors from
   design-only claims; fix default host/auth and constant-time token comparison if
   claiming them.
3. Remove dead parser branches/helpers, consolidate variable resolution and script
   execution, add ownership/locking comments to Agent members.

Verification gates:
- `make test-perf` and full `make all-tests` (all targets build and pass).
- Documentation claim checklist mapped to tests or code references.

---

## 5. Files intentionally untouched

- No application source was edited, built, or committed. Only this audit document was
  created (`docs/audits/AGENT_RUNTIME_AUDIT.md`).
- Existing built test binaries were executed read-only in temporary isolated HOME
  directories; no operator sessions/config were modified.
