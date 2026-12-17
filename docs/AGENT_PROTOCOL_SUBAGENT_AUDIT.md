# Agent / Sub-agent Protocol Abstraction — audit & design talk

Status: architecture audit + proposal (no implementation in this document).
Scope: XML action protocol, `type="agent"` operations, sub-agent lifecycle,
orchestration, visibility/control, permissions and persistence.
Primary code: `docs/protocol/CANON.md`, `src/protocol/parser.*`,
`src/core/agent_tool_dispatch.cpp`, `src/core/delegate/agent.cpp`,
`src/core/delegate/action.cpp`, `src/core/dispatch.hpp`, `src/core/agent.hpp`,
`src/core/loop/*`, `src/ui/model/shell_nav_session.hpp`,
`src/ui/scenes/agent_scene.hpp`.

---

## 1. Verdict

The single-agent containment protocol is solid: model emits typed actions,
runtime owns `<result>`, duplicate/forged results are rejected, sync/async/
fire-and-forget modes exist, `depends_on`/value-ref expansion exists, and basic
sub-agent prompt/inspect/list plus lineage labeling (`Parent(NAME)`, child
session ids, nested drill UI) are already implemented.

But the **agent-as-object abstraction is thin**: sub-agents are manifest-imported
child Agent objects with essentially one control verb (`prompt`) plus read-only
`inspect`/`list`. There is no first-class identity/handle, lifecycle state
machine, cancellation/steering, per-child budgets/permissions, structured event
stream or ad-hoc spawn/fleet surface. That is the main gap between "delegation
works" and "agents are programmable, observable, controllable resources".

---

## 2. What exists today (verified in source)

| Capability | Where | Notes / limits |
|---|---|---|
| Action envelope | `docs/protocol/CANON.md` §4, `src/protocol/parser.cpp` | `type` closed enum: tool/agent/relic/feed/workflow; `name`, `id`, `mode` sync/async/fire_and_forget, `depends_on` (sync only), `timeout`, arbitrary extra attrs → params. |
| Result envelope | CANON §5, `agent.cpp buildResultTag` | Runtime-owned `<result id status ms bytes>`; status/protocol errors; body is text, structured payloads flattened by renderer heuristics. |
| Value piping / dedup | `delegate/action.cpp` | `${id}` refs expanded in params/content; `executedActions_` dedup by name+params+content; `fs_write` invalidates cache; duplicate action id protocol error. |
| Action dispatch | `agent_tool_dispatch.cpp`, `delegate/action.cpp` | TOOL goes through `Agent::dispatchTool` (script/native/sandbox/stream); other types via `ActionDispatcher`. |
| Agent ops | `delegate/agent.cpp` | default/`op=prompt` (run/continue child), `op=inspect|context|history` (read-only, no LLM), `op=list` → `fleetStatus()`. `ephemeral`, `dump_context`, per-spawn `model`/`provider` (ephemeral clone only). |
| Child identity/lineage | `handleAgentDelegate`, session store | Child session id derived from parent+name; child history labels parent vs operator; nested drill rows in UI; fork/subagent tree nesting in Sessions/chat. |
| Concurrency | `subAgentRunMus_` | Shared child serialized by per-name mutex; per-spawn model/provider clone bypasses lock; parent token forwarding serialized by `delegateTokenMu_`. |
| Guardrails | `handleAgentDelegate` | Delegated child iteration cap clamped to 32, wall timeout floor 60s / ceiling 600s; compaction inherit/fold optional. |
| Fleet visibility | `fleetStatus()` | Per child: name, busy (try_lock heuristic), provider, model, history count. |
| Protocol tests | `test-parser`, `test-protocol*`, scripted-provider suites | Strong coverage of parser edge cases/sync flow; much thinner on multi-agent lifecycle/async cancellation/fleet concurrency. |

---

## 3. Gaps — freedom, flexibility, visibility, control

### 3.1 Control plane is missing
- No `status`/`wait`/`join`/`cancel`/`stop`/`steer`/`kill`/`fork` ops for a
  named child. Operator can cancel the *parent* run; child work is only
  indirectly affected. Parent cannot stop a runaway child without killing its
  own turn.
- `async`/`fire_and_forget` exist in the dispatcher contract but there is no
  handle/job id returned to the model, no per-job status or cancel, and no
  defined parent-turn-end policy for still-running children (wait/join vs
  detach ownership).
- Shared child uses a per-name mutex: a second call blocks; no queue position,
  busy reason, elapsed time or head-of-line visibility (`fleetStatus` guesses
  `busy` with `try_lock`).

### 3.2 Flexibility / ad-hoc agents
- Sub-agents must be imported in the parent manifest (`subAgents_` map loaded
  at boot; one live reload attempt). Cannot spawn an arbitrary manifest path,
  inline template, or fleet spec for one task.
- Per-spawn override supports only `model`/`provider`; cannot override tools,
  sandbox, system/persona prompt, iteration/token/money budget, or ask policy.
- No child-to-child / peer messaging/mailbox, no shared scratch/context handle
  contract, no branch/fork-from-checkpoint for children (session fork exists at
  hub/CLI level only).

### 3.3 Visibility
- Parent result contains only text + optional rolled-up trace; no structured
  child event timeline, usage, cost, context meter, artifact list, or status
  codes in `<result>`.
- `fleetStatus` has no state machine (`idle|running|queued|cancelling|failed`),
  turn/iteration count, last activity, elapsed, tokens, context size, queue,
  pending steer, or config overrides.
- UI has historical nested drill-down, but no live fleet panel showing all
  children, their current action/tool, progress, cost/context, or cancel/steer
  affordances.
- Parent token forwarding only forwards opaque raw output slices for the
  spinner; child protocol actions/results are not surfaced structurally to the
  parent UI while running.

### 3.4 Protocol abstraction leaks
- `ActionType` is a closed enum and agent ops are stringly-typed (`op`,
  `inspect=true`, `last_n`, `ephemeral`, `dump_context`, `model`, `provider`)
  rather than a schema/capability table. The model has to know hidden strings
  from the prompt; there is no capability discovery (`type="runtime" op="list"
  / capabilities`).
- `<result>` body is plain text; structured fields are squashed through
  heuristics in `buildResultTag`/UI summaries. No standard fields for
  `state`, `usage`, `artifacts`, `child_id`, `events_ref`, `error_code`.
- XML attrs and JSON params are mixed; `mode` is reserved but async/DAG
  semantics are not first-class (only `depends_on` sync).
- Trust/authority is implicit (same process, full manifest tools); no
  `grant`/capability scopes per action/agent, no approval routing policy per
  child, no allowlist for provider/model override.
- No idempotency handle for agent actions beyond dedup key; reconnect/resume
  semantics for in-flight agent jobs do not exist.

### 3.5 Persistence / statefulness
- Child sessions persist, but ephemeral/clone children and in-flight jobs have
  no durable record/lineage; a parent crash can leave orphan state or lose
  fleet state (`subAgentRunMus_`, `subAgentTraces_`, async handles are RAM only).
- `subAgentTraces_` grows in memory for parent run; no cap/artifact spill.
- No persisted fleet/job ledger (`runs/` style) for inspect after restart.

### 3.6 Security / authorization
- A parent can spawn a child to any provider/model string (override) without
  allowlist/cost policy; child inherits broad tool surface unless manifest
  narrows it (most imported workers are full-surface).
- No per-child sandbox override, read-only role, or capability grant (e.g.
  reviewer cannot `fs_write`/`exec` even if that is parent's intent).
- Initiator labels exist in history text/source, but results are not tagged
  with trust/provenance fields; prompt injection from child output is expected
  by design and should be explicitly surfaced as untrusted data to the parent
  model/UI.

---

## 4. Proposed abstraction: agents as managed resources

### 4.1 One `AgentJob` / fleet handle model
Introduce a `FleetManager` (per parent run/session, optionally node-wide for
server mode) owning `AgentJob` objects:

```
AgentJob {
  handle/id, name, manifest_path, parent_id, lineage[]
  state: queued | running | waiting | cancelling | done | failed | cancelled
  turn_id, started_at, last_activity_ms, elapsed_ms
  config overrides {provider, model, tools, sandbox, system/persona, ask_policy}
  budgets {iterations, tokens, max_cost_usd, wall_timeout_s}
  usage {tokens, cached, cost_usd, iterations, tool_calls}
  event_seq, event_ring (bounded; optional spill to artifact)
  inbox/steer_queue, cancel_flag, result_summary, child_session_id
}
```

All agent interactions return a handle + state; synchronous `prompt` remains
the default compatibility path (handle is ephemeral/implicit for old manifests).

### 4.2 Agent action surface (`type="agent"`) — backward compatible
Keep existing default/prompt/inspect/list, add typed ops with schemas:

| op | Purpose |
|---|---|
| `list` | Fleet overview (state, busy/queued, usage, last activity, budget, lineage, current action/tool) |
| `status` | One handle/name: state machine, turn/iteration, elapsed, usage/cost/context, queue, last error, current action |
| `spawn` | Create an ad-hoc job from manifest path/name/template + overrides (provider/model/tools/sandbox/prompt/budget/context-inherit/ephemeral) → handle |
| `prompt` / `continue` | Send instruction to handle/name (queues/steers or rejects per mode); returns ack/result per mode |
| `wait` / `join` | Await completion with timeout/`until_state` (non-blocking? parent model turn still sync but explicit; `wait_all`/`gather` for fleets) |
| `steer` | Mid-turn guidance via `Agent::queueSteer` (visible ack + next-generation injection point) |
| `cancel` / `stop` | Cooperative cancel of current turn (`requestStop(Operator/Delegated)`) returning final state/no forged result |
| `kill` | Cancel + dispose job; `keep_session` flag for resumability |
| `fork` | Branch a child at its current checkpoint/session into a new handle |
| `events` | Bounded replay of structured child events since seq (for UI/parent) |
| `configure` | Runtime override for allowed knobs (budget/model/tools/sandbox) with validation and audit event |
| `message` / `inbox` | Child-to-child or parent↔child non-turn message/steer queue (later) |

Result envelope gains optional structured metadata in text/JSON (and UI parser):
`handle`, `state`, `usage`, `artifacts[]`, `child_session`, `events_ref`,
`error_code`, `cancelled_by`, `provenance: {initiator, trust}`.

### 4.3 Capability discovery & typed protocol envelope
- Add runtime capability action (`type="runtime" op="capabilities"`) or include
  in harness prompt capability cards: action types, ops, parameter schemas,
  limits, available sub-agents/fleet defaults. This replaces hidden string
  knowledge with model-discoverable contracts.
- Internally normalize all actions into a typed `ActionRequest` (type, op,
  target, params, mode, depends_on, timeout, budgets, idempotency_key) and
  `ActionResult` (status, error_code, usage, state_delta, artifacts, trust).
  XML remains the wire serialization; the state machine stops branching on
  stringly params.
- Separate **transcript protocol** (model-visible action/result) from
  **control/event stream** (runtime→clients: state changes/tokens/usage/logs).
  Parent model sees compact result + optional trace; UI/server subscribers see
  full event stream with seq for replay.

### 4.4 Orchestration semantics
- Async jobs return handles; modes:
  - `sync`: run now, result in next generation (existing).
  - `async`: return `accepted + handle`; model can `status/wait/cancel/steer`;
    parent-turn end waits by default for owned jobs unless `detach=true` or
    configured policy.
  - `fire_and_forget`: run owned in background, events visible, result lands
    in inbox/event stream (never silently dropped); explicit cleanup policy.
- DAG `depends_on` generalizes to job handles; parallel gather (`wait_all`)
  with per-child cancellation/budget; optional fan-out templates (`spawn`
  with list of inputs) later.
- Replace per-name mutex head-of-line blocking with per-child actor/queue
  (serialized per handle, concurrent across different handles; shared child
  queue bounded + visible).

### 4.5 Permissions, budgets, safety
- Per-child `grant`: tool allowlist, sandbox profile, ask/approval policy,
  max iterations/tokens/cost/wall time, allowed provider/model overrides.
  Defaults inherit parent but authorization checks in `dispatchTool`/delegate
  must validate per handle. Denied overrides return explicit error + audit event.
- Trust labels remain in child history (`Parent(NAME)` vs human) and are added
  as structured `provenance` on results; UI/result rendering marks child output
  as delegated/untrusted content for the parent model.
- Fleet cost/token budgets aggregate to parent max-cost; child overruns stop
  child with event/result, not just parent cap.

### 4.6 Persistence / observability
- Persist lightweight job ledger per session (handle, manifest, parent,
  budgets, state, usage, child_session, timestamps) and spill large traces to
  artifacts; crash recovery marks in-flight jobs interrupted (or resumable if
  server actor owns them).
- UI: fleet/tree panel or agent divider showing live handles, state, current
  action, elapsed, tokens/cost/context, budget bars, steer/cancel keys, and
  nested drill; Sessions tree already provides lineage, extend with live jobs.
- Server mode: same handle model exposed via REST/WS events (`agent.status`,
  `agent.events`, `agent.control`), making agents first-class remote resources.

### 4.7 Progressive rollout
1. **P0 (safety/control)**: real `status` in `fleetStatus` (state/usage/last
   activity/current op), `cancel`/`stop` child, per-child iteration/timeout
   already exists → add cost/token budget + structured result metadata + tests.
2. **P1 (visibility)**: structured child event ring + UI fleet panel/nested
   live timeline; `events` op; per-child usage in parent result; artifact spill
   for traces.
3. **P2 (fleet/ad-hoc)**: `spawn` from manifest path/template, handles+`wait`/
   `steer`, queue/actor scheduler, permissions overrides, capability discovery.
4. **P3 (distributed/peers)**: server returns handles/events over WS/REST;
   server-to-server delegation/resource leases; shared fleet across clients.

---

## 5. Open questions for operator

1. Should async agent jobs outlive the parent turn by default, or be
   owned/wait-on-turn-end unless `detach=true`?
2. Should ad-hoc spawned agents be allowed arbitrary manifest paths (with
   grants) or only catalog/template names?
3. Fleet visibility surface: dedicated Agents/Fleet page vs inline chat panel
   vs both (and tree ownership)?
4. Child permission model: inherit full parent by default (current) with
   opt-in narrowing, or default-deny surface until granted?
5. Protocol evolution: keep XML action attributes and add structured result
   metadata/ops, or introduce a typed JSON action envelope inside XML body
   while preserving old syntax?

---

## 6. Immediate non-invasive follow-ups (after operator review)

- Extend `fleetStatus` (no protocol break): state/busy reason, elapsed, current
  action/tool from `protocolEvents`, usage/tokens/cost, queue/steer presence.
- Add `op=cancel|stop` and `op=steer` to `handleAgentDelegate` using existing
  `Agent::requestStop`/`queueSteer`; return explicit ack/error.
- Add per-child max cost/tokens/iterations/timeout to spawn params and enforce
  in child loop; include usage/cost in result metadata.
- Add child event ring + `op=events since`; tests for concurrent children,
  cancel, timeout, queueing, and lineage.
