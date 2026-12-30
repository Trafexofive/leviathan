# Audit — pi harness vs leviathan (agent-lib-cpp)

Date: 2026-12-14 (audit read, both trees as found). Method: direct inventory of
`~/.pi/agent` and this repo; every claim below cites a path. No code in either
system was modified for this audit; this file is the only deliverable.

Scope exclusions: leviathan chat frontend/UX is noted where it exists but is
**excluded from the gap ranking** (§2) per operator steer — it is its own
later workstream (this repo `TODO.md` §2/§5).

## 0. Inventories (what each system actually is)

### System A — pi harness (`~/.pi/agent`)

- Extensions: 28 top-level files in `extensions/*.ts` (11,263 lines total with
  `bin/`), backed by `extensions/_lib/` (`store.ts`, `orchestrator-core.ts`,
  `agent-lifecycle.ts`, `autonomous-state.ts`, `capabilities.ts`,
  `ask-card/{schema,engine,cards,helpers}.ts`, `stores/artifacts.ts`).
- Tools registered (grep of `registerTool`/`name:`): ~120 tools — ask_cards
  dialog engine, 12 artifact tools, 8 memory-graph tools, 5 web tools,
  4 relic tools, subagent/fleet tools (`spawn_agent`, `spawn_and_collect`,
  `spawn_fleet`, `wait_for_agent`, `wait_fleet`, `cancel_fleet`,
  `check_agent_status`, `kill_agent`, `agent_status_log`), plan tools
  (`submit_plan`, `plan_todo`), mission tools (`auto_mission`, `checkpoint`,
  `yield`), 12 BiDi tools, ~30 computer-use/human tools, context tools
  (`context_pin/unpin/status/compact`), `squeezer`, `sudo`, `process`,
  `time_now`, `retry_with_backoff`, `rate_limit_status`.
- Skills: 27 dirs under `skills/*/SKILL.md`, registered by path in
  `settings.json:skills`; 2 disabled via `SKILL.md.disable`
  (`smelt-dev`, `test-driven`) per `CONFIG.md`.
- Binaries/scripts: `bin/art` + `bin/art.mjs` (1,302-line artifact TUI+CLI),
  `bin/pi-agent-blueprint.mjs` (+`bin/pi-agent-blueprint` wrapper),
  `bin/lint-prompts.sh`, `scripts/health.sh`, `scripts/check-config.sh`.
- Blueprints/templates: `agent-blueprints/{archetypes,templates,deepsearch,
  schema,modules}/` (9 `*.agent.json`), `agent-templates/{coder-deep,
  scout-free}.json`.
- State/runtime dirs (not config): `artifacts/`, `compaction-snapshots/`
  (pre-compact + summary JSON), `relics/relic-states.json`, `memory-graph.json`,
  `orchestrator/`, `sessions/`.

Stub/deferred honesty (`OVERHAUL_PLAN.md` checkboxes, unchecked as found):
§0 prompt-stack redo entirely unchecked (SESSION_DELTA rewrite, turn-ending
contract, data-driven subagent grounding, per-mode prompt profiles,
structured compaction checkpoint, prompt lint) — note `bin/lint-prompts.sh`
does exist and `scripts/health.sh` runs it, so the lint checkbox lags the
code; §1 ask-cards "colors, better layout, more flexible card types"
unchecked and "consistent error format" unchecked; §3 "artifact count:
click to open artifact browser" unchecked. (`TODO.md` §6 of leviathan claims
"Pi harness Phases 1–10 landed" with ask-cards layout as residual — the two
plans disagree on §0/§1 status; the checkboxes above are the pi-side truth.)
Everything in §2, §4–§10 is checked.

### System B — leviathan (`agent-lib-cpp`)

- Runtime: C++ `src/core/` (`agent.cpp`, `agent_tool_dispatch.cpp`,
  `agent_session.cpp`, `agent_subagents.cpp`, `loop/`, `delegate/{agent,
  workflow,action}.cpp`, `builtins/context_{pin,peek,unpin,manage}`),
  providers `src/providers/`, protocol `src/protocol/`, economy/compaction
  `src/economy/compaction.hpp`.
- TUI: inkcell scenes `src/ui/scenes/{main,agent,relic,tool,workflow}_scene.hpp`
  + `hub_{draw,keys,session_ops}.hpp`; chat `src/ui/chat/` (17 headers incl.
  `artifact_browser.hpp`, `ask_dialog_model.hpp`, `context_canvas.hpp`,
  `chat_view.hpp`); settings model `src/ui/model/settings_table.hpp`.
- Manifests: kinds Agent/Tool/Feed/Relic/Workflow (`src/manifest/
  {manifest_loader,manifest_autoload,agent_catalog}.hpp`); agents under
  `manifests/agents/{default,coder,deepsearch,tui-operator,qa,brainstormer,
  generalist,live-lab}` each with `agent.yml` (`cognitive_engine`, `import:
  {tools,feeds,agents,skills,files}`, `runtime:{trim,compaction}` blocks);
  built-in tools `manifests/built-in/tools/*` + C++ `src/tools/builtins/`
  (16: exec, fs_read/write, grep, list, tree, json, sleep, squeezer,
  web_fetch, ask_tool, artifact, net_policy…); harness/persona layers kept
  separate in `manifests/{harness,persona,system}/` per `docs/notes/CONTINUATION.md`.
- Sessions: `src/session/manager.{hpp,cpp}` + `src/cli/session.hpp`
  (named/persisted shells, `--continue`/resume pickers, per-session
  `<id>.state.json` checkpoints `src/session/manager.cpp:277`, session-scoped
  model persistence `TODO.md` §3).
- Evals/tests: `evals/cases.json` (4 live cases), `scripts/eval.sh`,
  `scripts/eval_compaction.sh`, ~40 `make test-*` targets (Makefile),
  `tests/harness-compliance*.py/sh`, `src/testing/compaction_test.cpp`.
- Terminal sharing: tmux `term` tool shipped —
  `manifests/agents/default/tools/term/{tool.yml,run.sh}` (create/send/
  capture/list/kill `leviathan-term-*` sessions), driven by
  `manifests/agents/tui-operator/agent.yml`. (`TODO.md` §6 and
  `docs/plans/TERMINAL.md` still describe this as deferred — stale; the tool and
  agent exist.)

Known-stale backlog notes: `docs/notes/CONTINUATION.md` "REMAINING" list
(T03–T28) is partially stale on spot-check — feed auto-refresh thread exists
(`src/feeds/feed_engine.hpp:132-135`, cf. T13) and workflow `${step.field}`
resolution exists (`src/workflows/workflow_engine.hpp:805`, cf. T09), while
workflow `depends_on` (T18) still has no match in `src/workflows/` or
`manifests/workflows/*.yml`. Treat that list as unverified, not gospel.

## 1. Capability matrix

Verdict key: parity / pi-ahead / leviathan-ahead / missing (in leviathan unless stated).

| Capability | pi | leviathan | Verdict |
|---|---|---|---|
| Interactive dialogs | Full DAG engine: 19 card types, branches/goto/loop/chain, conditions, transforms, dynamic `optionsResolver`, MD bodies — `extensions/_lib/ask-card/{schema,engine,cards}.ts`, tool `ask_cards` in `extensions/ask-card.ts` | Subset: console fallback handles text/choice/confirm/type_confirm (`src/tools/builtins/ask_tool.cpp`), TUI model `src/ui/chat/ask_dialog_model.hpp` (379l) + `src/tools/ask_protocol.hpp` (72l); no branch/loop/chain/ranker/key_value/command_approval/dynamic-resolver evidence. Test: `make test-ask-cards` | **pi-ahead** |
| Artifact browser + diff | Store + typed viewers + search + **diff** (`diffLines`, `extensions/_lib/stores/artifacts.ts:312`) + export/link/graph tools (`extensions/artifact-manager.ts`, `_lib/artifact-tools.ts`); standalone TUI+CLI `bin/art.mjs` (1,302l), `extensions/art-tui.ts` | C++ builtin ops put/get/list/delete/search (`src/tools/builtins/artifact.cpp:353-362`); Ctrl-A browser overlay `src/ui/chat/artifact_browser.hpp` (`TODO.md` §2/§5). No diff/version/edit/link/graph/export ops | **pi-ahead** |
| Memory graph | Graph store + 8 tools (add_node/edge, query, remember, stats, export) `extensions/memory-graph.ts` (569l), `memory-graph.json`, `settings.json:memoryTools` | No graph. Nearest: per-session `context_pin/peek/unpin` (`src/core/builtins/context_*.cpp`, `manifests/built-in/tools/context_*`) and session journal relic (`src/relics/reliquary.hpp`) — session-scoped, not cross-session graph | **missing in leviathan** |
| Web search/fetch | Multi-transport `web_search` (Brave primary, SearXNG, DDG HTML, arXiv/PubMed academic) + Wayback fallback + `web_search_deep` iterative + cache tools — `extensions/web-search.ts` (901l) | Single-transport: `web_search`/`web_fetch` script tools under `manifests/agents/deepsearch/tools/` via Brave API, "loud HTTP errors" (`TODO.md` §3); built-in `web_fetch` only (`src/tools/builtins/web_fetch.cpp`). No academic kind, no deep-iterative tool, no Wayback | **pi-ahead** |
| Subagent spawning / fleets / blueprints | Lifecycle: spawn/collect/fleet/wait/kill/status-log, per-call model/budget/timeout/retry, live progress, templates + declarative blueprints rendered by `bin/pi-agent-blueprint.mjs` — `extensions/agent-manager.ts` (1,273l), `_lib/agent-lifecycle.ts`, `agent-blueprints/`, `agent-templates/` | Synchronous in-process delegate: registry is a 24-line map (`src/core/agent_subagents.cpp`), `handleAgentDelegate` with prompt/inspect ops + 32-iter seatbelt (`src/core/delegate/agent.cpp:133-140`), declared statically via `import.agents` in `agent.yml` (e.g. coder→coder-worker `manifests/agents/coder/agent.yml`). No fleet/parallel-collect/BLUEPRINT renderer evidence | **pi-ahead** |
| Compaction / trim | Trigger guard (triggerPercent/cooldown/aggressive) + pre-compact snapshots to `compaction-snapshots/` + auto-continue, but summarization is pi's built-in prose summarizer — `extensions/compaction-guard.ts` (195l), `settings.json:compaction` | Principled engine: per-tag keep/truncate policy, source-class protection, visible elision markers with `ctx://` archive addresses recoverable via `context_peek`, profiles (archive_first/balanced/aggressive), declarative per-agent `runtime.trim/compaction` in agent.yml — `src/economy/compaction.hpp`, `docs/plans/COMPACTION_PLAN.md`, live gate `make eval-compaction` (TODO §1 COMPLETE) | **leviathan-ahead** |
| Session persistence + resume | pi-native sessions + `extensions/session-prune.ts`, orchestrator persistence tests (`extensions/_tests/orchestrator-persistence.test.ts`) | Named/persisted/grouped sessions in hub scenes, `--continue` + resume pickers, lazy sessions, live-resume parity tests — `src/session/manager.*`, `src/cli/session.hpp`, `src/ui/scenes/hub_session_ops.hpp`, `make test-session*`/`test-live-resume-parity` | **parity** (leviathan stronger on named/grouped OS, pi stronger on prune/gc) |
| Skills system | 27 global skills, path-registered in `settings.json:skills`, disable-via-rename — `skills/*/SKILL.md` | Per-agent/per-package skills: `manifests/skills/{manifest-expert,-architect,-schemas}/SKILL.md` + `import.skills` by name in agent.yml (coder: evidence-first/architecture-first…); no global registry/disable mechanism found | **pi-ahead** (scope) / leviathan-ahead (portability packaging) |
| Plan tracking | `submit_plan` + `plan_todo` (list/next/mark/edit/add/remove/undo) re-injected every turn, plan-mode planner loop — `extensions/plan.ts` (913l) | None. Nearest: files (`TODO.md`/`docs/notes/TICKETS.md`) + workflow checkpoints (`src/workflows/workflow_engine.hpp:628`). No plan tool in `manifests/built-in/tools/` or `src/tools/builtins/` | **missing in leviathan** |
| Autonomous missions | Supervisor + ledger: `auto_mission(start --accept)`, `checkpoint`, `yield(done/waiting/blocked)` with acceptance verification and re-orientation — `extensions/autonomous.ts` (580l), `_lib/{autonomous-state,supervisor}.ts` | None. Workflows are the nearest primitive (`manifests/workflows/*.yml`, `src/workflows/workflow_engine.hpp`) but no unattended mission loop/acceptance gate | **missing in leviathan** |
| Browser automation | Operator-browser copilot (`extensions/browser-bridge.ts`, 485l, ~25 tools) + headless Firefox BiDi driver (`extensions/bidi-driver.ts`, 337l, 12 tools) | Design spike only: `docs/plans/BROWSER_USE_PROTO_TOOL.md` (raw-CDP python prototype, `state: beta` in the draft tool.yml). No shipped browser tool found under `manifests/` | **missing in leviathan** |
| Computer use | Desktop control: screenshot/click/type/keys/OCR/watchers/windows (`extensions/computer-use.ts`, 801l, ~30 tools) + `settings.json:computerUse` | None found in `src/` or `manifests/` | **missing in leviathan** |
| Relics | Registry tools + health/test/register + footer health + watch — `extensions/relic-registry.ts` (348l), state in `relics/relic-states.json` (currently 1 stopped redis) | Declarative relic manifests + Docker dispatcher + HTTP fallback + TUI relic scene/inspector with live probe — `src/relics/{relic,docker_relic,docker_dispatcher,reliquary}.hpp`, `manifests/relics/`, `src/ui/scenes/relic_scene.hpp`, `make test-relics` | **parity** (leviathan-ahead on packaging, pi-ahead on tool ergonomics) |
| Workflows | No workflow kind. Nearest: blueprints/fleets and `extensions/commands.ts` slash commands | Declarative Workflow kind: engine with step parsing, `${step.field}` resolution, emit/checkpoint steps, 5 shipped workflows — `src/workflows/workflow_engine.hpp`, `manifests/workflows/{code-review,smoke-test,production-deploy,content-create,workflow_spec}.yml`, hub workflow scene with in-place run (`TODO.md` §5) | **leviathan-ahead** |
| Evals / benchmarks | Harness health/load suites only: `extensions/_tests/*` (6 files), `scripts/health.sh` — no live-model eval cases | Live headless evals with assertions (`evals/cases.json`, `scripts/eval.sh`), compaction live eval (`scripts/eval_compaction.sh`), compliance harnesses (`tests/harness-compliance*.py`), ~40 unit `make test-*` targets | **leviathan-ahead** |
| Config validation / health gates | Single gate: `scripts/health.sh` = check-config + prompt-lint (`bin/lint-prompts.sh`) + tools-registry + store tests + extension-load; `PI_OFFLINE=1 pi --list-models` — `CONFIG.md` Gates | Many `make test-*` targets but no single health gate found chaining manifest/settings/model validation; manifest policy validation exists inside compaction loader (`docs/plans/COMPACTION_PLAN.md` P5) | **pi-ahead** (single-gate UX), leviathan-ahead (test breadth) |
| Terminal sharing | `process` tool for long-runners (named processes, log-match notify) + operator tmux by hand; no shared-terminal tool in extensions | `term` tmux tool (create/send/capture/list/kill, bounded) + `tui-operator` agent driving TUIs with pane evidence — `manifests/agents/default/tools/term/run.sh`, `manifests/agents/tui-operator/agent.yml`, design `docs/plans/TERMINAL.md` option A | **leviathan-ahead** (basic slice; in-app PTY panes = option B still deferred there) |
| Manifest/agent packaging | TS extensions + JSON blueprints/templates; agent = prompt+tools assembled in code (`extensions/system-prompt.ts`) | Kind-typed portable packages (Agent/Tool/Feed/Relic/Workflow YAML), harness/persona/tools layer separation, hot-reload, catalog scenes — `manifests/`, `src/manifest/`, `docs/notes/CONTINUATION.md` architecture | **leviathan-ahead** |
| Context powers (pins/peek/trim UI) | `context_pin/unpin/status/compact`, trim cutoff (`computeTrimCutoffId`), footer econ bar — `extensions/context-tools.ts`, `extensions/compaction-guard.ts`, `extensions/footer.ts` | Pins/peek/unpin builtins + Ctrl-O stream/compact/alt inspector + Ctrl-G 2D canvas + pop/multi-select/pipe-to-composer (`src/core/builtins/`, `src/ui/chat/{context_canvas,chat_body_views}.ts`, `TODO.md` §2/§5) | **parity** (leviathan-ahead on recoverable elision, pi-ahead on status tooling) |
| Settings surface incl. ENGINE tier | `settings.json` single source (compaction, retry, routing lanes, memory, computerUse, chime…) validated by `scripts/check-config.sh` | TUI SettingsPage (`src/ui/model/settings_page_model.hpp`): LOOK/CHAT/CHROME/SESSION/DEV **plus ENGINE** (Default Provider enum, Default Model, Manifest Dir, System Prompt) writing the real config tier `~/.config/leviathan/config` consumed by `resolveEngine` (`src/cli/engine_resolve.hpp`) — live-verified edit (model=test-model-x landed in config). Precedence still manifest>config by design. (Auditor correction 2026-12-13: initial draft wrongly claimed ENGINE unsettable, having read legacy `settings_table.hpp` only.) | **parity** (pi-ahead on routing-lane breadth, leviathan-ahead on no-restart apply) |
| Process/long-running mgmt | `process` start/list/stop/output/write + watches (`npm:@aliou/pi-processes` in `settings.json:packages`) | `exec` builtin (300s default, `TODO.md` §3) + `term` tmux sessions; no named-process registry/log-watch tool | **pi-ahead** |
| Safety gates (sudo/confirm) | `sudo` tool behind operator approval gate, destructive confirm cards — `extensions/sudo-gate.ts` (326l) | Sandbox policy header (`src/sandbox/policy.hpp`) + `net_policy` builtin (`src/tools/builtins/net_policy.cpp`); no operator-approval sudo equivalent found | **pi-ahead** |
| Feeds (ambient context) | Turn-cadenced bounded producers (git pulse, mission ledger) — `extensions/feeds.ts` | Feed kind manifests + engine with refresh thread — `manifests/built-in/feeds/*`, `src/feeds/feed_engine.hpp` | **parity** |

## 2. Leviathan daily-driver blockers (chat frontend/UX excluded)

Ranked by "stops leviathan being THE daily harness instead of pi today".
Chat frontend/UX items from `TODO.md` §2/§5 are deliberately absent here.

**P0 — blocks dogfooding leviathan development in leviathan**

1. **No fleet/parallel subagents.** ~~Delegation is one synchronous, mutex-
   serialised child call (`src/core/delegate/agent.cpp`, per-agent run mutex;
   registry `src/core/agent_subagents.cpp`). There is no spawn-and-collect,~~
   **Correction 2026-12-15 (verified in code):** the runtime already fans
   out — `Parser::executeAction` runs each `AGENT` action on its own thread
   (`src/protocol/parser.cpp`, `futures_` + `waitForActions`), and the mutex
   in `delegate/agent.cpp` serializes only *same-name* repeats. Emitting one
   `<action type="agent">` per independent subtask in a single generation
   runs different-named children in parallel, joined before the turn ends.
   What was genuinely missing and has now landed: **per-spawn engine
   override** (`model=`/`provider=` attrs → fresh ephemeral clone,
   `Agent::buildEphemeralChild`, shared child untouched) and **fleet
   visibility** (`op="list"` → name/busy/provider/model/history;
   `Agent::fleetStatus`), gated by `make test-delegate` (7 assertions).
   Remaining: no kill surface (unsafe to cancel a thread mid-LLM-call —
   Ctrl-C abort is the mechanism), no blueprint/template registry like pi
   `agent-blueprints/`. Coder is still a single design-owner→worker chain
   (`manifests/agents/coder/agent.yml`).
2. **No plan tracking.** No equivalent of pi `submit_plan`/`plan_todo`
   (`extensions/plan.ts`). Multi-step leviathan work must be tracked in files
   (`TODO.md`, `docs/notes/TICKETS.md`) and re-read after every compaction; there
   is no turn-re-injected plan widget and no edit/add/mark tool surface for
   the agent. This is the single biggest "agent forgets the battle map"
   gap for long leviathan sessions.
3. **No memory graph / cross-session knowledge.** Only per-session
   `context_pin` (`src/core/builtins/context_pin.cpp`) and the session
   journal (`src/relics/reliquary.hpp`). Operator facts (provider gotchas in
   `TODO.md` §4, `docs/notes/CONTINUATION.md`) must be re-discovered or hand-kept
   in docs per session. Pi equivalent: `extensions/memory-graph.ts`.
4. **No browser/computer/codemode surface.** `docs/plans/BROWSER_USE_PROTO_TOOL.md`
   is a design doc (raw CDP, one python file) with no shipped tool under
   `manifests/`; computer-use is absent entirely. Any leviathan task needing a
   live browser, desktop, or JS-batch tool calls falls back to pi.
5. **Artifact store is write/read-only.** Builtin ops are
   put/get/list/delete/search (`src/tools/builtins/artifact.cpp:353-362`) —
   no version history, diff, edit, link/graph, or export, unlike pi
   (`extensions/_lib/stores/artifacts.ts`, `bin/art.mjs`). Audit reports and
   eval dumps produced by a leviathan-driven session cannot be revised or
   compared in-store; this report itself had to be a plain repo file.

**P1 — daily-driver friction**

6. **Ask-card fidelity.** Leviathan ask covers text/choice/confirm/type_confirm
   in the console path (`src/tools/builtins/ask_tool.cpp`) and a TUI model
   (`src/ui/chat/ask_dialog_model.hpp`), but pi's DAG features (branches,
   goto, loops, chained sub-chains, ranker, key_value, command_approval,
   dynamic optionsResolver — `extensions/_lib/ask-card/schema.ts`) have no
   leviathan counterpart. Approval gates during unattended leviathan runs are
   therefore weaker.
7. **Web search is one transport deep.** Brave-only via deepsearch script
   tools (`manifests/agents/deepsearch/tools/web_search/`, `TODO.md` §3);
   no academic routing, no iterative deep search, no Wayback fallback
   (pi: `extensions/web-search.ts`). Research tasks inside leviathan are
   noticeably poorer.
8. **No autonomous mission loop.** No checkpoint/yield/acceptance-gate
   equivalent of pi `extensions/autonomous.ts`; workflows
   (`src/workflows/workflow_engine.hpp`) run steps but do not supervise an
   unattended agent against an acceptance command. Overnight leviathan runs
   are not possible today.
9. **No single health gate.** Pi has one command (`scripts/health.sh` +
   `bin/lint-prompts.sh` + `PI_OFFLINE=1 pi --list-models`, `CONFIG.md`).
   Leviathan has ~40 `make test-*` targets and no equivalent one-shot
   config/manifest/model validation gate found; `make install` discipline
   (`TODO.md` header) is manual and repeatedly bit the operator.
10. **ENGINE tier is settable but config-tier only.** Settings ENGINE rows
    write `~/.config/leviathan/config` (provider/model/manifest_dir/
    system_prompt) — but per precedence manifest engine beats config, so
    switching you OUT of a manifest's pinned model still needs `/model` or
    relaunch flags. Pi's routing lanes (per-role model override) have no
    leviathan equivalent.

**P2 — polish / known backlog**

11. Workflow `depends_on` unimplemented (T18, `docs/notes/CONTINUATION.md`;
    still no match in `src/workflows/`), so workflow DAGs are sequential.
12. `term` covers the tmux slice (`manifests/agents/default/tools/term/`)
    but in-app PTY panes remain deferred (`docs/plans/TERMINAL.md` option B;
    `TODO.md` §6 stale text says terminal management deferred).
13. Skills have no global registry/disable toggle (pi:
    `settings.json:skills` + `SKILL.md.disable`); leviathan skills are
    per-package imports only.
14. Safety: no operator-approval sudo gate (pi `extensions/sudo-gate.ts`);
    leviathan has `src/sandbox/policy.hpp` + net_policy but exec is the
    operator's own shell trust.
15. Wider eval suite still wanted: protocol-compliance/tool-fidelity live
    breadth beyond the 4 cases in `evals/cases.json` (`TODO.md` §3).

## 3. Bootstrapping assessment (develop leviathan with leviathan)

**Exists today**

- Specialist agents are real packages: `coder` (design-owner → coder-worker,
  read-only git pulse tools on the parent, writes on the worker —
  `manifests/agents/coder/agent.yml`), `default` with scout/worker
  sub-agents and full tool surface (`manifests/agents/default/agent.yml`),
  `deepsearch` 5-agent pipeline (scout/fetcher/synthesizer/critic/verifier
  under `manifests/agents/deepsearch/agents/`), `tui-operator` driving TUIs
  in tmux with pane evidence (`manifests/agents/tui-operator/agent.yml`), `qa` with `visual-qa` skill
  (`manifests/agents/qa/skills/visual-qa/SKILL.md`).
- Delegate inspect op gives parent visibility into a stuck/freezing child
  (context + protocol events summary, `src/core/delegate/agent.cpp`), and
  the 32-iteration child seatbelt prevents 400–1800-iteration runaway
  children (same file) — learned from live dumps (`docs/notes/TICKETS.md` T-*).
- Tool surface is adequate for repo work: exec/fs/grep/list/tree/squeezer/
  json/sleep/context_pin/peek/artifact/ask/web_fetch + script tools
  (term, git_status/diff, web_search) via `import.tools`.
- Context powers are leviathan's strongest dogfood asset: recoverable elision
  with `ctx://` addresses + `context_peek`, per-agent trim/compaction
  policy in YAML, live-verified by `make eval-compaction` (`TODO.md` §1).
  Long leviathan-on-leviathan sessions degrade truthfully instead of silently.
- Observability primitives exist: protocol log/events
  (`src/core/protocol_log.hpp`, `src/protocol/`), per-frame
  `LEVIATHAN_FRAME_LOG` (`docs/notes/CONTINUATION.md`), live evals and QA tickets
  board (`docs/notes/TICKETS.md`).

**Missing for a viable dogfood loop**

- Parallelism/fleets (§2-P0.1): runtime fan-out exists (corrected
  2026-12-15); per-spawn model override + op=list landed with
  `make test-delegate`. Still missing: kill surface, blueprint/template
  registry, per-spawn budget selection. Sub-agent quality also depends on
  free-tier models needing `completion_policy: promote` (`TODO.md` §4).
- Plan/mission layer (§2-P0.2/P1.8): no self-tracking plan, no unattended
  acceptance-gated runs. The loop still requires a human (or pi) holding
  the plan in context.
- Memory (§2-P0.3): session-to-session learning is manual docs editing.
- Browser/computer/process (§2-P0.4): whole task classes are pi-only.
- Artifact evolution (§2-P0.5): no diff/version/edit means agent-produced
  reports/plans cannot be iterated in-store.
- One-command health gate (§2-P1.9): a fresh leviathan-on-leviathan session
  cannot verify "the harness is whole" in one command; it must know the
  `make test-*` incantations and the `make install` trap (`TODO.md`).

Net: leviathan can already drive bounded, single-threaded coding tasks
(coder→worker, tui-operator, deepsearch pipeline) with excellent context
hygiene. It cannot yet run the multi-workstream, self-planning,
browser-touching sessions that pi runs daily — which is most of this repo's
actual development pattern (fleets, plans, audits like this one).

## 4. Migration notes (pi → leviathan)

**Port mechanically (format-compatible or single-file)**

- Skills: pi `skills/*/SKILL.md` (27) → `manifests/skills/<name>/SKILL.md`.
  Same frontmatter genre; leviathan already consumes this shape
  (`manifests/skills/manifest-expert/SKILL.md`). Copy + register via
  `import.skills`; add a disable convention if wanted.
- Prompt/persona files: pi `prompts/*.md`, `USER.md`, blueprint system texts
  → `manifests/prompts/` / `manifests/persona/` / agent `system.md`. Pure text.
- Script tools: pi TS tool bodies that are really shell/python wrappers
  (web transports in `extensions/web-search.ts`, git pulses) → leviathan
  script-tool pattern already proven by `manifests/agents/deepsearch/tools/
  web_search/run.sh` and `.../default/tools/term/run.sh`. The Brave/SearXNG/
  DDG/arXiv logic ports as run.sh + tool.yml almost verbatim.
- Blueprint JSON → agent.yml: fields map cleanly (model→`cognitive_engine`,
  tools→`import.tools`, grounding→`system.md`/`persona.md`); the 9 files in
  `agent-blueprints/` are a translation job, not a rewrite. The
  `bin/pi-agent-blueprint.mjs` renderer logic (validation/gates) would need
  reimplementation, but its `schema/agent-blueprint.schema.json` maps onto
  manifest validation that partially exists (`src/manifest/`).

**Port with rework (runtime-model differences)**

- Ask-cards DAG: pi engine is TS in `extensions/_lib/ask-card/`; leviathan has
  a console fallback + TUI model already (`ask_tool.cpp`,
  `ask_dialog_model.hpp`). Porting branches/loops/chains/dynamic resolvers
  means extending both the protocol (`src/tools/ask_protocol.hpp`) and the
  TUI dialog — a feature build, not a copy. (And per `OVERHAUL_PLAN.md` §1,
  pi's own layout/types work is still unchecked.)
- Memory graph: pi store is a TS JSON graph (`extensions/memory-graph.ts`,
  `_lib/stores/`). Leviathan relic/tool model (`src/relics/reliquary.hpp`,
  `src/tools/builtins/`) can host it, but persistence, query, and tool
  schemas must be re-expressed as C++ builtin or script tool + JSON store.
  The data file (`memory-graph.json`) ports as-is.
- Fleets/blueprints runtime: pi spawning is process-per-agent with a
  lifecycle manager (`extensions/agent-manager.ts`,
  `_lib/agent-lifecycle.ts`); leviathan delegation is in-process objects with
  a mutex registry. Fleet semantics (parallel collect, kill, progress)
  require runtime changes in `src/core/delegate/agent.cpp`, not just
  manifests.
- Autonomous missions: pi supervisor/yield protocol
  (`extensions/autonomous.ts`) assumes a turn loop that can be re-oriented;
  leviathan would need equivalent hooks in `src/core/loop/run_loop.cpp`
  (checkpoint persistence exists per-session in `src/session/manager.cpp`;
  the yield/acceptance layer does not).
- Browser/BiDi/computer-use: pi tools wrap a Firefox extension bridge and
  ydotool/grim (`extensions/{browser-bridge,bidi-driver,computer-use}.ts`).
  Leviathan has no equivalent substrate; `docs/plans/BROWSER_USE_PROTO_TOOL.md`
  already chose a different path (raw CDP python). This is a build, not a
  port — budget accordingly.
- Artifact store: formats are close (pi: `<slug>/{meta.json,content.<ext>}`
  per `bin/art.mjs` header; leviathan artifact.cpp writes meta+data files), but
  diff/version/link/graph/export must be added to the C++ builtin
  (`src/tools/builtins/artifact.cpp`) — moderate, well-bounded work.

**Port in the other direction (leviathan → pi), worth noting**

- Compaction policy engine + recoverable elision
  (`src/economy/compaction.hpp`) has no pi equivalent; pi's guard
  (`extensions/compaction-guard.ts`) triggers pi's built-in summarizer.
  Pi §0's unchecked "structured compaction checkpoint" item is exactly
  this gap.
- Workflow kind + hub scenes (`src/workflows/`, `manifests/workflows/`)
  and the tmux `term` tool are leviathan-native patterns pi lacks.

## 5. Bottom line

Leviathan is ahead where it is principled (compaction trust, manifest
packaging, workflows, evals, terminal sharing) and behind where pi is
operational (fleets, plans, missions, memory graph, browser/computer,
artifact evolution, ask-cards DAG, single health gate). The P0s in §2 are
all "agent operating system" features, not intelligence features — they are
what make pi the daily driver, and they are all buildable in leviathan's
manifest/tool model without changing its architecture.
