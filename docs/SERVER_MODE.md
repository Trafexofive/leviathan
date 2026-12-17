# Server mode — multi-client / multi-node session runtime (S0 contract)

- **Status (2026-12-17):** S1 partial live. Implemented and manually verified:
  `/ws/v1` (hello/welcome, ping/pong, attach+since replay from bounded ring,
  detach, async prompt worker streaming ack/turn_started/token/turn_finished,
  steer/cancel, bounded per-session queue cap 8, session-scoped request_id
  idempotency, multi-subscriber fan-out, WsSink disconnect-safe sends) and
  REST subset: `GET /health`, `GET /api/v1/self`, sessions CRUD,
  `POST /api/v1/sessions/:id/prompt|stream|cancel`, legacy agents aliases,
  OpenAI-compat `/v1/chat/completions`, auth token + non-loopback refusal.
  **Not yet implemented (design only):** REST `/steer`, `/events?since=`,
  async REST prompt `{accepted,turn_id,queued}`/`wait=true`, full snapshot
  events, queue/seq fields in session listing, peer federation S2/S3.
  Automated server/WS test suite still pending (manual fake-endpoint tests
  only). See §REST truth table below.
- **Scope:** `leviathan serve` (folded into the main binary), `src/server/`,
  `src/net/` (new), session runtime actor layer
- **Not this:** peer resource brokering (S2), registry/discovery (S3) — designed
  here so S1 does not paint us into a corner

Decisions from the operator (2026-12-16):

| Topic | Decision |
|---|---|
| Transport | **WebSocket** layer for bidirectional session streams/control (new dep/impl) + REST for stateless surfaces. OpenAI-compat `/v1/chat/completions` stays SSE for client compatibility. |
| Session ownership | **Node owns sessions as actors.** Embedded CLI/TUI = a local node (mini server); headless `serve` = the same runtime without a UI. Clients are attach/detach views. Same session API local or remote. |
| Topology today | Mostly client↔client (each node a mini server). Built with server↔client and server↔server in mind from day one. |
| Peer resources | All natural abilities, unlocked in S2+: remote corpus/feed/resource queries, remote tool/sandbox exec, remote provider lane proxy, remote sub-agent delegation, capability advertisement/handshake, spillover scheduling. |
| Trust (now) | One shared admin token (`--api-key` / `LEVIATHAN_SERVER_TOKEN`). Authz hooks (roles/scopes, per-peer ACL) are designed but not enforced yet — future-proof the shape, ship now. |
| Naming | `leviathan serve` runs the server from the main binary; `leviathan-server` remains an optional thin wrapper for now. LEVIATHAN rename lands with MK4. |
| Build order | S0 (this doc) → S1 single-node multi-client session API → S2 peers. Runs in parallel with the competition harness work. |

---

## 1. Core principle — one session runtime, many transports

A **node** is anything running the `leviathan` runtime with a session table:

- `leviathan` TUI/CLI = node with the inkcell UI attached (in-process client).
- `leviathan serve` = headless node; clients attach over WS/REST.
- A remote peer = another node addressable by URL + token.

A **session** is a first-class actor on its node: its own history, config,
event log, prompt queue, and turn worker. A **client** (UI, CLI, script,
another node) attaches to a session; it does not own the turn. Local UI and a
remote WS client use the *same* session contract — the embedded node implements
the local transport in-process with the same message types the WS carries.

```
┌──────────── node A (embedded: TUI + mini server) ───────────┐
│  SessionActor ─ events(seq) ─┬─ LocalClient (TUI, in-proc)  │
│  (agent, history, queue,      ├─ WsClient (another laptop)   │
│   turn worker)                └─ REST (scripts, curl)       │
└──────────────────────────┬──────────────────────────────────┘
                           │ WebSocket (events + control)
┌──────────────────────────┴──────────────────────────────────┐
│  node B (headless `serve`): SessionActors, /v1/*, peers      │
└──────────────────────────────────────────────────────────────┘
```

## 2. Session actor model (S1)

```
SessionActor
  id            stable session id (existing session store id / explicit name)
  name          optional human name ("friday-debug")
  config        AgentConfig snapshot (provider/model/tools/trim/contextmax/...)
  history       existing full-fidelity history_ (session store stays SoT)
  event_log     append-only, monotonic `seq` (starting 1), in-memory + optional dump
  subscribers   set of client sinks (WS sockets / SSE / in-process)
  queue         bounded FIFO of pending prompt submissions (default cap 8)
  turn          idle | running(turn_id, iteration, started_at)
  steer_buf     mid-turn operator guidance (folded into next generation)
  cancel_flag   cooperative cancel of the running turn
```

Rules:

1. **One running turn per session.** `prompt` while running enqueues (default,
   bounded queue → 429/`queue_full`) or rejects if `mode:"reject"`.
2. **Turns outlive clients.** Disconnecting a WS subscriber does not cancel or
   affect the turn; reconnect with `since=<seq>` and replay missing events.
3. **Every event has a monotonic `seq`** and a type (below). Late subscribers
   get a snapshot/backlog then live deltas. `since=0` → full replay from log.
4. **Steer** is applied to the next generation boundary of the running turn
   (existing `AgentContext` steer plumbing). **Cancel** is cooperative, same
   semantics as Ctrl-C abort.
5. **Prompt submission is idempotent per `request_id`** (client-supplied); a
   resend after reconnect returns the same `turn_id`/accepted result instead of
   double-running.
6. **Session persistence** reuses the existing JSON session store (full history
   on disk). Live session = loaded actor; idle sessions may be evicted from RAM
   with history intact on disk.
7. **Events are a view of the runtime, not new state**: token/action/result/
   status/harness/finish map to existing protocol events + TurnEmitter; nothing
   in the agent loop is duplicated for the server.

### Event envelope (WS frame + SSE `data:` payload + REST replay)

```json
{"v":1,"type":"event","session":"s-…","seq":42,"turn":"t-…","ts":1797437000000,
 "kind":"token","data":{"text":"…","chan":"content|thought"}}
```

Kinds (minimum S1): `snapshot`, `token`, `action`, `result`, `status`,
`harness`, `decision` (reserved for Snap), `steer`, `cancel`, `turn_started`,
`turn_finished` (with reason + final response + usage), `session_updated`,
`error`. Control (client→node): `hello` (token, client name/version, resume),
`attach` (`session`, `since`), `detach`, `prompt` (`request_id`, `text`,
`mode`), `steer` (`turn`, `text`), `cancel` (`turn`), `ping`. Server replies:
`welcome` (node info, capabilities, sessions), `attached` (snapshot cursor),
`ack` (request_id → turn_id/queued position), `error` (`code`, `message`).

## 3. Transport surface

### WebSocket (primary session stream; S1)

- `ws://<host>:<port>/ws/v1` — single multiplexed socket; every frame is a
  JSON envelope above with a top-level `type` (`hello|welcome|attach|attached|
  prompt|ack|event|steer|cancel|error|ping|pong`). One connection may attach to
  multiple sessions (per-session seq cursors). Auth: token in `hello` (not in
  URL query; avoid token logging). `hello` may also carry the shared token when
  no `Authorization` header is available from the client.
- Server → client: ordered per session by seq; slow-subscriber policy: bounded
  outbound queue per socket, drop deltas and resend `snapshot` on overrun
  (never block the turn worker).
- Client → server: `prompt/steer/cancel` controls; acks carry turn ids.

### REST (stateless + compatibility + tooling; S1)

| Method | Path | Purpose |
|---|---|---|
| GET | `/health` | **LIVE:** `{status, version}` only (no commit/uptime yet) |
| GET | `/api/v1/self` | **LIVE (partial):** `node, version, uptime_s, methods, providers, limits, auth`; `models/agents/tools` not yet exposed |
| GET | `/api/v1/sessions` | **LIVE (partial):** id/name/busy/provider/model; no turn/queue/seq fields yet |
| POST | `/api/v1/sessions` | **LIVE:** `{name?, provider?, model?, temperature?, max_tokens?}` → id |
| GET | `/api/v1/sessions/:id` | **LIVE:** id/name/busy/provider/model |
| DELETE | `/api/v1/sessions/:id` | **LIVE:** 200 deleted; 404 missing; 409 busy |
| POST | `/api/v1/sessions/:id/prompt` | **LIVE (sync):** `{prompt|text, session_id?}` → `{response}`; busy → 429 |
| POST | `/api/v1/sessions/:id/stream` | **LIVE:** SSE token/done |
| POST | `/api/v1/sessions/:id/cancel` | **LIVE:** requestStop → `{status:"cancelled"}` |
| POST | `/api/v1/sessions/:id/steer` | **PLANNED (WS only today)** |
| GET | `/api/v1/sessions/:id/events?since=` | **PLANNED (WS attach replay only today)** |
| GET | `/api/v1/agents` (compat) | **LIVE:** session aliases (create/list/delete); busy delete returns 404 on legacy alias |
| POST | `/v1/chat/completions` | OpenAI-compatible; `{model, messages, stream}` → stateless ephemeral session per request unless `X-Session-Id`/`session_name` given; provider chosen by factory (`model` → provider or explicit `X-Provider`); streaming SSE chunk shape; usage from real provider stats; no hardcoded `openai-default`/deepseek. |

Existing legacy `/api/v1/agents/:id/prompt|stream` stays until clients move; the
same session actors back both (no parallel agent map).

### Auth (S1)

- One shared token: `--api-key <tok>` (CLI) / `LEVIATHAN_SERVER_TOKEN` env. Empty =
  loopback-only default `127.0.0.1` (refuse non-loopback bind without token
  unless `--allow-insecure`). REST: `Authorization: Bearer <tok>` (or
  `X-Api-Key`); WS: `hello.token`; SSE: same header (query token accepted with
  warning). Constant-time compare.
- Shape for later (not enforced in S1): `role` claim ∈ `client|peer|admin` +
  `scope` list (`session:read`, `session:write`, `peer:delegate`,
  `lane:savant`, …). Reserved headers `X-Leviathan-Peer`, `X-Leviathan-From` for S2.

## 4. Fold `serve` into the main binary (S1)

- `leviathan serve [--host 0.0.0.0 --port 8080 --api-key … --threads N]` starts
  `LeviathanServer` from the main binary (the current `src/cli/serve.hpp` stub is
  replaced; it execs the runtime directly).
- `leviathan-server` remains a thin wrapper (calls the same `runServer()`) so
  existing scripts/units do not break.
- Shared `ServerConfig` + `runServer()` in `src/server/` used by both entrypoints.

## 5. Server-to-server as resources (S2 design — not built in S1)

Every node advertises `GET /api/v1/self` — its resource inventory:

```json
{"node":"node-a","proto":"leviathan-peer/v1","methods":["session","provider.proxy","tool.exec","agent.delegate","corpus.query"],
 "providers":{"subq":{"models":{"subq-savant-1.4":{"ctx":4000000}}}},
 "tools":["exec","fs_read","grep","web_fetch"], "agents":["default","coder"],
 "corpora":["…"], "limits":{"concurrent_turns":4,"tokens_min":5000000},"version":"3.1.0"}
```

`peers:` config / runtime table on a node: `{url, token, allow:[capabilities],
caps:{...}}` + periodic health probe (`/health`, `/api/v1/self`). Resource
kinds (unlocked over time, each an explicit capability check):

1. **Corpus/feed/resource query** — peer asks this node to run a feed or query
   a mounted corpus/relic; returns structured results.
2. **Tool/sandbox exec** — capability-tagged worker node runs a tool (`exec`,
   build, sandbox) on behalf of a peer; result returns into the caller's
   history.
3. **Provider lane proxy** — peers call this node's `/v1/chat/completions` for a
   lane they do not hold (e.g. Savant 4M) with their own token/quota; usage
   attributed to the caller.
4. **Sub-agent delegation** — `action type="agent" server="node-b"` creates a
   child session on node-b; parent joins/inspects/steers it via the same WS
   session events; result returns as `<result>` in the parent's history.
5. **Capability handshake / health** — `/api/v1/self` + probe; peer table shown
   in TUI.
6. **Spillover scheduling** — local scheduler may route a queued turn/agent to a
   peer when local slots are full or only the peer has the capability.

Peer transport is the same WS/REST session contract with a `peer` identity and
per-capability config; no new state model.

## 6. Implementation slices

**S1 (multi-client single node):**
1. SessionActor registry on `LeviathanServer`: actor owns `Agent` + event log
   (seq) + subscriber list + bounded prompt queue + steer/cancel; per-turn
   worker thread (pool-bounded); disconnect-safe; request_id idempotence.
2. WebSocket server transport (`src/net/ws*`) with the envelope above; auth via
   `hello`; snapshot + `since` replay; slow-subscriber snapshot fallback.
3. REST session routes + `/api/v1/self` + fixed `/v1/chat/completions` (factory
   provider mapping, real usage stats, ephemeral sessions); legacy `/api/v1/agents*`
   backed by actors.
4. Fold `serve` into main binary; `leviathan-server` thin wrapper.
5. `SessionTransport` client interface + WS client so the TUI/CLI can attach to
   a remote node (and optionally to its own local node headlessly).
6. Tests: actor unit tests (queue/steer/cancel/idempotence/disconnect), WS
   envelope codec + replay test, REST smoke via a test port, OpenAI-compat
   regression, `make` targets. Manual: two clients attach to one session, one
   prompt from each, both see one ordered stream.

**S2 (peers):** `peers:` config + `/api/v1/self` handshake + health; then the six
resource kinds in the order that demonstrably helps the daily driver:
provider lane proxy (Savant 4M lane) → sub-agent delegation → tool/sandbox
worker → corpus/feed → spillover.

**S3 (scale):** registry/discovery, session export/import/migration, multi-node
observability, scoped tokens/ACLs (replacing the single shared token).

## 7. Open questions / alignment

- **WebSocket implementation:** system `libwebsockets` is available on the box,
  boost/asio is present, or an in-tree minimal RFC6455 implementation (no new
  link dep). Decide before S1 WS code.
- **Session id identity:** keep existing session file ids as the canonical id
  and make `name` an alias, or let explicit names be primary ids? (Default:
  existing id canonical, name unique alias.)
- **Local TUI = WS client loopback from day one, or direct in-process calls with
  the same message types?** (Default: in-process transport first, WS client
  interface in parallel — no loopback indirection in S1 UI path.)
- **`--threads` meaning:** httplib listener threads vs turn workers (default:
  listener threads 8; turn worker pool 4, configurable `--turn-workers`).
