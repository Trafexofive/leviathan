## 2026-12-17 20:05 UTC — no-silent lab injection + multi-root management + XML params + autonomous continuation
- `manifestsSearchRoots`: removed automatic `manifests-lab` inclusion (env sibling, cwd walk-up, binary sibling); lab/overlays only via `--manifest-dir` (now accepts `:`/`;` list), `LEVIATHAN_MANIFEST_DIRS`, config `manifest_dirs`, Settings Extra Manifest Dirs. Coder/qa/etc no longer leak into global Manifests page.
- Protocol: action bodies accept `<parameter name="k">v</parameter>`, `<param ...>`, and generic `<command>`/`<cmd>`/`<cwd>`/`<path>` tags (shared `src/protocol/xml_params.hpp`); scalar coercion + entity decode. Plain-text action bodies map to tool text conventions (exec accepts input fallback); renderer formats XML params as YAML, never raw tags; provisional streaming tolerant.
- Autonomous mode (`runtime.mode: autonomous`; default manifest set autonomous): never stops on BARE_TEXT/thought-only/FINALIZE_ON_STALL or max_iterations checkpoint; injects `AUTO_CONTINUE` refiring original mission prompt with protocol reminder and keeps tools enabled; explicit `<response final=true>`, operator cancel, or money cap still end turn. Tests added (completion-policy 28/28; parser 29/29).
- `/session` command: show auto-copies id + `yank` line; `/session id` prints bare id; `/session copy|yank`; Sessions page `y` copies selected session id; completion/docs updated.
- Pending: protocol discussion on second (text-only) action type across relic/feed/tool/action; verify installed build via `-c` live test.
# LEVIATHAN — working notes, steers & open threads (living)

Started 2026-12-16. Keep this file current: every operator steer lands in the
ledger below; decisions and verified facts live here so context resets don't
lose them. **Harness name: LEVIATHAN** (drop the legacy proto names; release is
real). Active repo: `/home/mlamkadm/repos/active/leviathan` (moved out of substrate/projects/ on 2026-12-19)
(`Trafexofive/leviathan`); `agent-lib-cpp` is dead (operator 2026-12-17).
Installed binary: `~/.local/bin/leviathan` (`make install` from active repo).

> **LIVE STATUS 2026-12-17 07:40 UTC:** all TUI/test slices below landed and
> are deployed (see appended log entries at file bottom for per-slice evidence).
> Top table is the original intake snapshot; authoritative current state is the
> appended dated log. Open work: operator records video/X/form; roadmap =
> WebSocket actor server, field tearing/perf optimization, deeper manifest CRUD
> UI, branch-level session tree, harness/system prompt tuning with operator.
> **TODO (operator 2026-12-17 18:42):** custom **git graph view** — the agent
> uses git, display it in a digestible, dynamic way to the user; may reuse the
> Workflows view/canvas if it becomes good enough. Add to backlog/roadmap.

## Workstreams (priority order, operator steers can reorder anytime)

| # | Track | State |
|---|---|---|
| 1 | **Chat page finalization** — visual, feel, streaming, seamlessness, navigation, QOL, ergonomics | largely landed (full-bleed field, pi prompt box, block ops, slash/arg UX, streaming); further polish ongoing |
| 2 | **Shader / field lag + speed** — field restored/visible; tearing + main-page perf remain open | optimizer/backlog |
| 3 | **Manifest page cycling (Ctrl-J/K)** | fixed; full ring Chat→Workflows→Tools→Relics→Feeds verified |
| 4 | **Manifest pages** — shared chrome, tree default on/header, deterministic groups, empty states, export/import/archive, package CLI, filters/statefulness | v1 landed; animations/deeper CRUD evolve |
| 5 | **Prompt box + history/context tree** — per-CWD history, drafts, paste, slash/arg completion, fork/subagent tree nesting | v1 landed; pi branch switching open |
| 6 | **Harness/system prompt tuning** — operator heavily involved; compliance issues seen live | active collaboration |
| 7 | **Server mode** — multi-client/multi-node session runtime | S0 ✅ · S1 REST subset live (self/sessions/prompt/stream/cancel/auth); WS actor transport + queue/replay next |
| 8 | **Manifest module packages** — import/export, registry CRUD | CLI list/validate/import/export/fork/disable/enable/archive + hub e/i/d,d + docs/PACKAGE_MANAGEMENT.md; inline YAML CRUD next |
| 9 | **STT + TTS free-provider abstractions** | landed: src/voice/voice.hpp, CLI voice + /voice, docs/VOICE.md (HTTP verified via local mock; command/espeak offline) |
| 10 | **CLI parity** — sessions rename/describe/fork/tree/rm/export, manifest pkg mgr, voice, serve folded into main binary, help updated | active |
| 11 | **LEVIATHAN rename** — binary/namespace/files/env/paths/docs; legacy CORTEX env/path migration | mostly done; active docs scrubbed |
| 12 | **Code health** — clean, modularize, organize as we go; inkcell can get agents too | continuous |
| 13 | **Use the harness + free opencode-go sub-agents** — expose issues → TICKETS; improve/create manifests (QA, TUI-QA, …) | continuous |
| 14 | **Competition (SubQ Contextmaxxing)** — deadline 2026-12-18 23:59 PT / 2026-12-19 07:59 UTC | README/docs/evals/demo script+transcript complete; operator records video, posts X, submits form |
| 15 | **Conflicting-signal audit** — questions pending with operator | findings below |

## Operator steer ledger (2026-12-15 → 2026-12-16, don't drop any)

1. New project for SubQ Contextmaxxing Competition; scaffold, plan, git init,
   docs, GitHub via gh; develop mostly in `agent-lib-cpp` (leviathan best
   chance). Entry added under `substrate/projects/`.
2. Harness designed for big context windows + decision models (Savant 4M +
   Snap); upcoming days are agentic engineering + research; good GitHub/LinkedIn
   participation post.
3. Fork `agent-lib-cpp` as the entry; extremely minor cleanup only (true AI
   slop + conflicting signals).
4. Project name brainstorm → **LEVIATHAN** (full rebrand; "I was going to start
   mk4 soon anyways"). Repo renamed `Trafexofive/leviathan`, local
   `substrate/projects/leviathan`, docs rebranded, `leviathan` CLI alias.
5. Add entry in `substrate/projects/` (fill subfolder/category gaps as needed).
6. Server mode: start working on it; multi-client + multi-server, server-to-server
   as resources; zero-cost abstraction; no extra binaries needed; discuss first.
   Card answers: WebSocket transport; sessions identical client/server (every
   node = mini server; today mostly client↔client, design for S↔C and S↔S);
   all peer resources eventually; trust = single shared token now (future-proof
   hooks); S0 contract doc + S1 single-node session API first; fold `serve` back
   into the main binary; rename with MK4. → `docs/SERVER_MODE.md` written.
7. Package management = **manifest modules management**; import/export valuable.
8. Find conflicting signals/docs → ask questions until aligned (pending below).
9. **Chat page/view finalization is the top ask**: visually, feel, streaming,
   seamlessness, navigation, QOL, ERGONOMICS. "My superpower is my taste, I do
   not play with my TUIs."
10. Complete this session's goals in LEVIATHAN **today**; harness/system prompt
    redo+tuning needed, operator heavily involved.
11. Harness = **modularity & flexibility**: user configures/turns on/off any
    feature/runtime module (compaction, decision models, memory tool or a
    different backend e.g. graph db...). Steers never mean dropping backlog.
12. Taste guidance: look at operator's polished TUIs (tetris, calendar, weather
    TUI) for UI/UX/feel/animations/dynamic UI/layout/composition. Operator rates
    /10 with specific feedback.
13. Full agency given to redo footer/dashboard visual (chat page) — "show me
    your limits".
14. Infinite free opencode-go sub-agents available: use the harness, expose
    issues as TICKETS, improve/create manifest modules (QA, TUI-QA, …).
15. Always deploy to user bin (`make install` → `~/.local/bin/leviathan`,
    `leviathan` alias) — operator tests in parallel and must not test stale builds.
16. `SUBQ_API_KEY` added to `~/.config/zsh/secrets.zsh` (was `SUBQ_API`; renamed).
17. **Shader lag + speed immediately**; UI/animations/fps generally good; "now
    we just lost them fully, I still see it active in chat settings section".
18. **Chat page cycling (other manifest pages) broken** — Ctrl-J/K overlapping
    keybind stops cycling; manifest pages need much more UI/UX/QOL/animations.
19. **Prompt box + history/context tree** → model fully after pi agent heuristics.
20. Code architecture/code health: cleanup, modularize, organize as we go;
    dispatch agents to inkcell if needed (inkcell is even messier).
21. Hook up **free STT + TTS providers** + abstractions.
22. **CLI is as important as TUI**, currently lacking severely; should do/access
    most of what the harness can.
23. **Drop proto name leviathan** — this harness is going to actually get
    released. Take notes/docs, keep tab of what operator says.
24. Deployed leviathan build expected in zsh env (`~/.local/bin/leviathan`).

## Verified facts & live state (2026-12-16)

- **SubQ API works** from box (`~/.config/zsh/secrets.zsh` → `SUBQ_API_KEY`):
  Savant `subq-savant-1.4` tiny chat 200 OK; Snap `subq-snap-1.3` noul
  probability 0.998. Base `https://api.subq.ai/v1`. `/v1/models` lists savant
  1.4/latest + snap 1.1/1.2/1.3.
- **Savant streaming** works with `stream:true` + `stream_options:
  {include_usage:true}`: SSE `choices[0].delta.content`, final chunk has
  `choices:[]` + `usage` (prompt_tokens, completion_tokens,
  prompt_tokens_details.cached_tokens, completion_tokens_details.reasoning_tokens),
  ends `data: [DONE]`. Docs also mention `choices[0].delta.reasoning` (separate
  field from `reasoning_content`).
- **Free opencode-go model ids live now** (`leviathan list --provider
  opencode-go`): `iceman-contributor-free` (262K), `subq-savant-1.4-free`
  (4M ctx, free — OpenCode counts for the contest), `beam-contributor` (1M).
  Dead: `muse-ember-1.1-free`, `deepseek-v4-flash-free` (opencode zen now has
  `deepseek-v4.1-flash-free`, `mimo-v2.6-flash-free` 200K).
- **Manifests fixed** to remove dead free ids: all `muse-ember-1.1-free` /
  `deepseek-v4-flash-free` under `manifests/agents/` → `subq-savant-1.4-free`
  (opencode provider rows switched to opencode-go where needed). QA script
  model updated too.
- **knownContextWindow** now knows `subq-savant-1.4-free`, `subq-savant-1.4`,
  `subq-savant-latest` = 4,000,000 (footer ctx meter + economy math correct).
- **Default agent runs** again with `-m default` (no `--model`): primary
  opencode-go/`subq-savant-1.4-free`, fallback `iceman-contributor-free`.
- Live default-agent turn with `subq-savant-1.4-free`: replies, but free lane
  emitted bare text first (`[BARE_TEXT] untagged kept as thought — loop
  continues`) then a final duplicate response — protocol compliance/prompt
  tuning to investigate with operator.
- `iceman-contributor-free` fails protocol hard (bare "OK" → FINALIZE_ON_STALL
  → STOP error, no salvage because thought <80 chars).
- Installed CLI: `~/.local/bin/leviathan` rebuilt 2026-12-16 (new dock) and
  `~/.local/bin/leviathan → leviathan` symlink created; `zsh -ic 'which
  leviathan'` resolves. Fork Makefile install also links leviathan.
- Default agent manifest has `trim.tail.cap: 1700` + `compaction.enabled:
  archive_first` trigger `context_tokens: 30k` (truthful dock tags show
  `tail 1700 · compact archive_first`). For contextmax work these will be
  disabled via mode, not by editing defaults.
- SubQ API snippets live in `substrate/projects/leviathan/docs/RESEARCH.md`.

## Decisions

- **ADR 0002** (entry repo): fork `agent-lib-cpp` for the competition; minor
  cleanup only (24MB test binary untracked, test-run outputs + `.artifacts`
  left out, stale model summary, COMPACTION_PLAN status, harness prompt
  thought contradiction+typos, README legacy-tui conflict fixed in fork).
- **ADR 0003**: rebrand to LEVIATHAN (MK4 generation); staged code rename
  (binary alias now, identifiers later).
- **Server mode S0** (`docs/SERVER_MODE.md`): WebSocket session streams + REST
  stateless surfaces; session actors own turns; same API local/remote; single
  shared token now; S1 = actors + WS + session REST + fixed OpenAI-compat +
  `leviathan serve` folded into main binary; S2 = peers/resources.
- **Dock redesign (in progress)**: hairline dock rule; composer with colored
  `›` + steer hint while running; identity row (agent · provider/model, right
  state chip with spinner/elapsed/ready/failed); NOW row while live (detail +
  telemetry) / quiet summary idle; context instrument row (ctx label, used/win,
  solid bar warming cyan→amber→red, pct, truthful economy tags — no invented
  fallback arms); auto density 2 rows idle / 3 live (no dead rows);
  compact=2; expanded=5 with occupancy + place; panes restyled.

## Conflicting signals found (questions pending with operator)

1. `manifests/agents/generalist/` is a **verbatim duplicate of `coder`**
   (`name: coder`, same system/persona/agent.yml). What should generalist be —
   delete/retire, or rewrite as an actual generalist? (fork cleanup left it as
   is for now.)
2. `default` + `deepsearch` agents import
   `../../../playground/diagram-junky/manifests/tools/diagram-render/tool.yml`
   from `playground/` scratch. Promote the tool into `manifests/tools/` (and
   drop playground import) or remove the import?
3. README (upstream `agent-lib-cpp`) still says legacy `src/tui` is
   `--tui legacy` oracle; code removed legacy and errors out. Fork README fixed;
   fix upstream README too?
4. `docs/notes/AGENDA.md` / `docs/notes/TICKETS.md` are stale (dated Aug 19; reference
   `--tui legacy`, old ticket states) vs `TODO.md` as live backlog. Archive/
   banner them, or leave?
5. `docs/notes/CONTINUATION.md` still has old `--serve` T07 notes + deepseek-chat
   assumptions. Update or archive?
6. `CHAT_UI_IMPROVEMENT_PLAN.md` says "Status: for operator review/discussion"
   while most items shipped. Update status?
7. `manifests/harness/default.md` thought-count contradiction fixed in fork;
   synced upstream. Other prompt tuning pending operator session.
8. Old QA scripts & tests used `muse-ember-1.1-free` (dead) — updated to
   `subq-savant-1.4-free`.
9. `docs/audits/reports/README.md` has 2 broken relative links
   (`../../docs/...` should be `../../...`). Fix when docs pass happens.
10. `src/ui/model/workflow_runner.hpp` has hub-stub agent steps (success stubs)
    — documented in workflows comments; decide whether to surface as "stub"
    badge or wire real agents later.

## Open questions / next steps

- **Shader/field**: why laggy and why "lost" while chat settings shows active?
  Check `gfx::drawFieldBg`, `chat.field_bg`/hub field prefs wiring, cached
  bake sizes, `makeActiveFieldShader`, tick marking, paint cost per frame.
- **Ctrl-J/K cycling**: Ctrl-J is LF/Enter; find overlapping binds in
  `agent_scene` / timeline scroll and restore manifest-page cycling.
- **pi-agent prompt box + history/context tree heuristics**: read pi source for
  composer editing/history/search/tree behavior, then mirror the simple ones.
- **STT/TTS**: pick free providers (e.g. whisper.cpp / faster-whisper local,
  Piper/Kokoro TTS) and define provider abstraction + CLI/TUI surfaces.
- **CLI parity**: inventory TUI actions → CLI subcommands/flags (`leviathan`
  sessions, prompts, tools, workflows, manifests, settings, server attach…).
- **Rename**: Makefile target/binaries, version string, config/data dirs,
  C++ namespaces `leviathan` → Leviathan (staged, with compat symlinks/paths).
- **Competition (hard deadline)**: Savant provider row, contextmax mode, Snap
  decision layer, Demo 1–4 evals, README results, X post + entry form.

---

## 2026-12-16 evening addendum — ships, steers, open items

### Steers captured since the first ledger
25. **Help card mismatch:** hub Manifests help listed workflow-canvas keys
    ("Tab Canvas", "r Resume", ". Frame", "[ ] Node") on a manifest list that
    isn't previewing a workflow. → fixed in `section_help.hpp` (truthful per-view
    keys; Tools/Relics `/` claim removed; Workflows r, Relics p added).
26. **Sub-agent tree under parent + toggle — generalized:** "we lost the
    subagents under parent agent thing, which also had a toggle. This should be
    general: show the tree structure toggle (full view vs tree/structured) —
    agnostic to manifest; an agent could own a workflow that owns other agents
    and prompts and really any manifest type." → BACKLOG (design a generic
    manifest tree/full-view toggle; needs operator alignment).
27. **Shaders/fields:** "lost them fully, still see it active in chat settings"
    → root cause: `ui.json` held out-of-enum legacy values
    (`field_intensity_pct=0`, `field_interval_ms=16`, `field_speed_permille=100`)
    while Settings enum displayed them as nearest label ("50%"/"100ms"/"0.5x").
    Fixed: ui_prefs normalization on load (snap to enum domain; legacy minima →
    defaults 100/100/1000), setter clamps (intensity 50..200, interval 50..2000,
    speed 500..2000), default interval 100ms, field buckets 30 (same 3s visual
    cycle at 10fps vs old 12@250ms=4fps). Operator confirmed fields back online.
    STILL OPEN: tearing in chat + main shell looks slow/off; hyperoptimize
    inkcell side (precompute/cache/blit).
28. **Operator says inkcell is shit generally** — performance, utilities,
    especially ergonomics. Open invitation to dispatch agents to inkcell.
29. **Ctx bar limit zone:** draw the user-limited part of the context window in
    another color on the footer meter (compaction/trim threshold %, or other
    configured limit). No other bars until operator acks. → implemented:
    armed triggers (trim gate/compat threshold) derive limitFrac; cells past
    the limit paint in warm "beyond budget" tone; tags now show fractional
    thresholds (`compact archive_first 0.8%`) from context_tokens OR context_pct.
30. **Prompt box → model after pi agent (as a start):** horizontal rules above
    and below (no side borders/left rail), working status embedded in top rule
    (`── ⠋ thinking · 4.5s ────`), scroll counters (↑/↓ N more) in rules,
    autocomplete menu BELOW bottom rule (pi placement), padded text, cursor
    highlight. → implemented v1 in chat_view.hpp; operator will iterate.
31. **Bare text outside protocol → promote to non-final message, not THOUGHTS**
    (keep in mind; design properly later, no implementation yet).
32. **Still waiting on manifest pages** (Workflows/Tools/Relics/Feeds UI/UX/QOL/
    features/animations) → next workstream.
33. **Keep documenting as we go**, create (meta)prompts/skills, conserve gold
    context + solid heuristics so compaction keeps performance.
34. **Cost analysis / at least a dollar counter** (reference: pi-mono / pi
    agent provisioning). → to build.

### Ships this batch (deployed to ~/.local/bin/leviathan + leviathan symlink)
- LEVIATHAN rebrand begun: repo `Trafexofive/leviathan`, `leviathan` alias
  (`~/.local/bin/leviathan -> leviathan`), docs/ADR 0003.
- Chat dock redesign (footer/dashboard): identity/state row (spinner, phase,
  elapsed, ready/failed), NOW row (live detail+telemetry; idle summary),
  context instrument (solid bar, %, economy tags; truthful, no invented arms),
  auto density 2 rows idle / 3 live, compact 2, expanded 5 (occupancy + place),
  panes restyled, hairline rules. Tests: `make test-footer` passes.
- Context limit zone implemented (see 29).
- Field restore/perf basics (see 27).
- Manifest free-model ids fixed (`muse-ember-1.1-free` / `deepseek-v4-flash-free`
  → `subq-savant-1.4-free`; opencode provider rows → opencode-go);
  knownContextWindow knows 4M savant ids; default agent runs again.
- Contextual help keys corrected (see 25).
- Ring cycling verified live (chat→workflow→tools…; `ctrl-j/k` handlers exist
  in all page scenes). Operator's earlier perception may have been help/modal
  state; keep an eye out.

### Open bugs / tickets
- Field tearing in chat; main shell field slow/off (inkcell perf).
- Prompt box pi parity follow-ups: history draft/dedupe/cap semantics, paste
  markers, kill ring/undo, autocomplete max-visible/below-rule styling,
  padding setting.
- Manifest page tree/full-view toggle (generic across manifest kinds).
- Manifest pages unified chrome/ring indicator + Relay/Feed sample views etc.
- Server mode S1 (S0 doc done).
- Manifest module packages (plan §12) not started.
- STT/TTS free-provider abstractions; CLI parity; cost counter.
- Inkcell ergonomics/perf cleanup (can dispatch agents).
- Competition integration (Savant provider row, contextmax mode, Snap client,
  evals/demos, README numbers, submission) — deadline 2026-12-18 23:59 PT.

### Bugs/ideas (new, from live test)
- **Text over field is opaque:** empty-state text ("No conversation yet" / "Type a prompt…")
  and other overlays paint panel_bg cells over the animated field, showing black blocks.
  Wanted: opacity/transparency for text drawn over field (inkcell blend / alpha / preserve
  underlying field bg) — add to list. Applies to transcript/overlay text broadly.
- **Feed page ring direction bug FIXED:** feed_scene used Ctrl-J=+1 / Ctrl-K=-1
  while every other page/manifest uses Ctrl-J=prev(-1), Ctrl-K=next(+1) — it
  bounced Feed→Chat instead of continuing the ring. Unified to -1/+1.
- Manifest page chrome shipped: shared `components/page_chrome.hpp`
  (`LEVIATHAN · KIND · name ... ring i/n ctrl-j/k · status` + sub line) wired
  into Tool / Relic / Feed / Workflow; brand LEVIATHAN in hub app bar,
  manifest config bar, shell topbar, chat title. Feed page shows LAST SAMPLE
  from cached poll (no forced poll), Relic chrome carries health status +
  probe summary hint.


## 2026-12-16 night addendum — rename deployed + live findings
- **LEVIATHAN rename shipped:** binary `leviathan` (+`leviathan-server`),
  namespace `leviathan`, env `LEVIATHAN_*` with legacy `CORTEX_*` fallback
  (migrateLegacyEnv — offset fixed), config/data paths `~/.config/leviathan`,
  `~/.leviathan` / `$LEVIATHAN_HOME/.leviathan`; one-time migration of
  `~/.config/cortex-mk3`, `~/.cortex`, `$CORTEX_HOME/.cortex`, cwd `.cortex`,
  XDG dirs; `make install` symlinks `~/.local/share/leviathan/manifests` →
  repo manifests so `leviathan` launches from ANY cwd; old ~/.local/bin
  cortex-mk3* archived under ~/.local/bin/.attic; old repo binaries in
  /tmp/old_leviathan_bins.
- **CRITICAL BUG (operator live):** in TUI, creating a new session with `n`
  while another session was working stopped the other session, messed names /
  sessions / other state. Harness 101 primitive — must investigate & fix
  (unrelated to rename; sessions list shows duplicate default/armed entries).
- **Slash-completion UX (operator):** current horizontal flat line is
  embarrassing. Need standard stacked dropdown (one per row), descriptions,
  type prefix/tag (skills / prompts / commands, prefix them),
  traversable with Ctrl-J/K + arrows, Enter commits; `/models` deserves a
  polished popup at minimum standard list. `/cmd` under-box removed (good).
  **TODO: also autocomplete command ARGS and show command history in the
  dropdown** (great QOL; pi doesn't have it either).
- **STREAMING EVERYWHERE:** all blocks should stream/paint live, not just
  text; actual XML protocol args can wait (tolerated for now, but should
  stream too eventually).
- **Field in chat:** shader/field should show on the sides & background
  generally; currently transparent gaps/overlays look blocky. Text over field
  remains opaque (add transparency/blend).
- **Settings:** keybinds section wanted + much more chat customization.
- **Cost:** dollars in footer + money cap configured in manifest (and from
  dedicated agent settings bound to YAML, most manifest pages will get
  menu/settings binding YAML both ways) + CLI arg.
- **Structured nested view:** still requested, on by default, must be in `?`
  help; "we already had it implemented before, not a big UI change" (show
  owners/what owns what). Tools/Relics hub pages should look like Manifests
  page (consistency).
- Keep tab on what LEVIATHAN is doing (activity/cost log) so loops/runaways
  are visible.

## Status check 2026-12-16 23:46 UTC (~32h to competition deadline)
- LEVIATHAN rename committed `54a732c`; binary built/deployed
  `~/.local/bin/leviathan` (build 19:26:41). Legacy bins archived in
  `~/.local/bin/.attic`. Migration verified: repo `.cortex` → `.leviathan`
  (229 sessions), `~/.cortex` → `~/.leviathan`; env fallback `CORTEX_HOME` →
  `LEVIATHAN_HOME` works when run from project cwd (sessions listing is
  per-project unless `global_sessions` ui pref; from /tmp `sessions` shows
  none by design). Manifests install symlink
  `~/.local/share/leviathan/manifests` → repo manifests (any-cwd launch).
- **Still unverified/known broken:** TUI new-session (`n`) while another
  session runs → stops the other session + name/session corruption (harness
  101 bug, must fix). Slash menu still flat single-line (needs stacked list,
  descriptions, kinds/prefixes, Ctrl-J/K, `/models` popup, arg autocomplete +
  history). Tree/nested manifest view toggle not implemented yet (on by
  default, must appear in `?`). Tools/Relics hub pages still distinct from
  Manifests page style. Field in chat side/background + text transparency
  pending. Keybinds settings + chat customization pending. Streaming all
  blocks pending. Cost footer + money cap pending. Server S1 pending.
  Manifest module packages pending. STT/TTS pending. CLI parity pending.
- **Competition: no code integration yet** (Savant provider row, contextmax
  mode, Snap client, demos/evals, README numbers, X post, entry form).
  Deadline 2026-12-18 23:59 PT = 2026-12-19 07:59 UTC. This is the hard
  external deadline; 32h left.

## 2026-12-17 03:00 UTC — autonomous push checkpoint
- **Shipped since 54a732c (commit pending):**
  - Cost/money: provider usage parsing (stream include_usage + nonstream),
    core/cost.hpp hybrid pricing (deepseek v4 pro/flash metered; flat/free
    $0+tokens), Agent session spend/tokens, money cap via manifest
    `runtime.max_cost_usd` / `--max-cost` / config `max_cost` (BUDGET_CAP
    harness stop), footer money tag with cap coloring.
  - Manifests hub: ownership tree on by default + `v` toggle + help entries;
    Tools/Relics reuse Manifests browser.
  - Slash completion: stacked rows with descriptions/[cmd|skill|prompt|history|arg]
    kinds, Ctrl-J/K traversal, Tab = LCP only (no cycling), args completion
    (history + /model /theme /debug suggestions), `/models`; commands cleaned:
    removed aliases (/cont /art /dp /exit /cancel /rerun /restart /commands),
    `/debug <export-chat|export-dump|prompts|dump-prompt|copy-raw>` holds all
    dev cmds, `/help` updated.
  - Sessions page: static legends + `/` search header removed; sectionHead
    drops legends (right `? keys` affordance); `r` rename, `i` describe
    (metadata.description persisted + shown in detail), double-`d` delete
    confirm, delete live session kills+deletes (or discards armed).
  - Chat `?` overlay: animated (helpOpenedAtMs elapsed now passed), select
    mode shows block-scoped ops with per-kind Enter default; insert/no-block
    shows clean keybind registry (no slash dump in `?`; slash list is `/help`).
  - `!cmd` output drops viewport to bottom without losing selectedBlock; nav
    focus snaps back to highlighted block.
  - Per-kind chat pages: Ctrl-J/K ring is now Chat + ONE page per manifest
    KIND (Workflows/Tools/Relics/Feeds) with owned-instance lists (Enter opens
    instance, Backspace returns to kind list); no per-instance pages.
  - Subagent fleet: Settings overhaul (~50 wired rows across 9 sections,
    theme switcher restored, ui_prefs help/overlay prefs), Home dashboard
    redesign (live hero/meters/registry/recent/workflow rail/animations),
    field overlay transparency (inkcell Surface compositing + field veil with
    fieldOverlayAlphaPct default 80, chat wraps draw in scoped compositing).
  - Zen: app bar now retracts with pill (sticky notices no longer pin header).
  - Harness resolver cwd return bug fixed; createSession refuses while live
    turn running (no clobber); tests ui-model/chat-scene/footer all pass.
- **Operator decisions (commands):** almost ALL proposed commands approved
  (both lists) — implement/documented even where rough, add popups where
  needed, and **commands must also become manifests** (kind command; builtins
  remain for runtime-bound ones). Settings/manifest YAML must sync logically
  both ways. Compile full list in docs.
- **Still queued high priority:** streaming ALL blocks (vibe killer), block
  operators delete/move/undo/redo + V/VLINE refs + per-block actions, pi-style
  ctx/session tree + fork, command manifests + approved slash batch + arg
  autocomplete, bidirectional ownership jumps in per-kind pages, Settings/
  Home polish after operator test, field tearing/perf, server S1, CLI parity,
  manifest modules, STT/TTS, competition Savant/Snap/evals/demos/submission.

## 2026-12-17 05:30 UTC — release repo switch + multi-root/lab + styles + plans
- **Active repo = `projects/leviathan` (`Trafexofive/leviathan`)** — synced all
  work from agent-lib-cpp (which operator declared dead); build/install now
  from release repo (`INKCELL_ROOT=../../../inkcell`), manifests symlink +
  CORTEX_HOME zsh env switched to release repo.
- Streaming: action body partial streaming (provisional ACTION_START updates)
  + tool output partial RESULT streaming (pushPartialToolResult, callback from
  Tool::execute for native/registry tools); same-slot growth coalesced 33ms.
- SubQ provider preset added (`subq` / subq-savant-1.4 / SUBQ_API_KEY /
  api.subq.ai/v1, temp forced 1.0, top_k off, reasoning_effort != none);
  default agent primary+fallback now subq/subq-savant-1.4.
- Approved slash commands implemented (see commands manifest + chat_commands):
  context/cost/budget/compact/trim/pin/unpin/peek/refs/rename/describe/fork/
  session/tree/cwd/attach/ask/summarize/provider/thinking/max-tokens/
  temperature/tools/agents/workflows/relics/feeds/settings/keys/field/zen/
  copy/search/reload/export/debug. Command manifests discovered from
  `manifests{,-lab}/commands/**/command.yml` (sample plan/review/commit-msg).
- Statefulness: Manifests filter/tag/selected-path memo across section switch
  + persisted in ui.json (manifest_filter/tag_filter/selected_path); manifest
  tree ownership stays within same manifests root; origin field in detail.
- Chat: field now drawn full-bleed (surface.bounds incl sides/top); bare `/`
  opens completion from timeline focus; Ctrl-U clears composer.
- Settings: new STYLE section — Settings Layout (Auto/Sidebar/Stacked/Compact/
  Arcade HUD), Toggle Style, Cycle Glyphs, Row Highlight, Show YAML/Defaults/
  Inspector (applied via SettingsPage::style_mut every draw, persisted);
  KEYBINDS section redesigned into curated context groups (no giant dump);
  Extra Manifest Dirs path row wired to env LEVIATHAN_MANIFEST_DIRS + config
  manifest_dirs + cache invalidation.
- Manifests-lab policy: `manifests/` = PROD only. Main agents now only
  default, brainstormer, deepsearch; coder/generalist/inkcell-builder/
  live-lab/qa/tui-operator + stage/morpheus moved to `manifests-lab/`.
  Discovery tool moved to `manifests-lab/tools/context_discover/` (tool.yml +
  subq_discover.py + subq_snap.py + tests + README/examples sibling);
  removed from main manifests & default import; `LEVIATHAN_MANIFEST_DIRS` +
  auto `manifests-lab` roots discovered (origin labeled lab); command manifest
  kind shows in hub Manifests (facet 9/command, CMD tag).
- Chat page ring now always 5 pages Chat→Workflows→Tools→Relics→Feeds (empty
  kinds included; per-kind owned-instance lists; Enter instance, Backspace
  back to list).
- Plans: artifacts `leviathan-idle-screen-plan` (design only, NOT built) and
  `leviathan-home-overhaul-plan` (dynamic layout solver at any aspect, ≥8/10
  bar). Home currently rated 4/10 — overhaul pending.
- TUI test summary captured docs/notes/LEVIATHAN_ISSUES.md (slash bare `/` fixed,
  ring relics fixed, Ctrl-U fixed; composer state/backspace-edge/artifact Esc
  check remains).
- Open high priority: Home overhaul per plan; block operators (delete/move/
  undo/redo + V/VLINE refs combine) ; pi-style ctx/session tree fork branch
  navigation; settings view live verify; multiple manifest folders remaining
  polish; server S1; CLI parity; manifest module import/export; STT/TTS;
  competition Savant/Snap evals/demos/README/X post/entry (deadline
  2026-12-19 07:59 UTC); streaming remaining (workflow/subagent rails,
  action args done); field tearing/perf.

## 2026-12-17 05:10 UTC — block ops, CLI parity, package mgmt, forks
- **Repo:** active = projects/leviathan (origin Trafexofive/leviathan); agent-lib-cpp
  dead per operator. All work continues here.
- **Block operators (chat timeline):** `x` delete selected block(s), `J/K` move
  down/up, `u/U` undo/redo, `Y` yank block references (stable block/action/
  ctx:// refs; `y` still full body), Space selection notice updated; `/ask
  --refs <question>` combines V/VLINE selection as references; `/refs` includes
  selected refs. Snapshot undo restores rows+selection+Agent history; best-effort
  history sync for User / Result(System action id) / Response/Final(Agent line);
  ops refuse while turn live; persists ui_timeline.
- **Fork/session tree:** SessionInfo.forkedFrom + isFork(); Sessions grouping
  nests forks under parent (like subagents); `/tree` slash + CLI list tree
  relationships; CLI sessions new subcommands: rename, describe, fork, tree;
  show prints description.
- **CLI package management:** `leviathan manifest list|validate <path|name>|
  import <path> [--to root] [--force]|export|fork <name> <dest>|disable|enable|
  archive` (archive moves to <root>/.trash never deletes; import provenance
  package.yml; validate agent/tool basic). docs/PACKAGE_MANAGEMENT.md + help.
- **Manifest discovery:** isManifestsRootName accepts manifests* roots
  (manifests-lab/staging-manifests) fixing auto lab discovery; content dirs
  broadened; cwd walk-up stops at nearest .git boundary (no bleed from enclosing
  substrate workspace); underscore dirs skipped (_runtime fixtures). Command
  manifests and manifests-lab agents/tools now show in hub/CLI.
- **Competition package:** README rewritten grounded (Savant 4M + Snap
  context_discover, verified binary/commit, estimates labelled), docs/
  SAVANT_USAGE.md, SUBMISSION_CHECKLIST.md, X_POST.md, evals/context_smoke.py,
  snap_smoke.py, contextmax_efficiency.py, contextmax-agent profile; offline
  evals pass (Snap smoke 13 ok; reduction table ~95% est; context smoke pass).
  Old CORTEX MK3/MK3 naming dropped from README/checklist.
- **Plans saved:** docs/plans/IDLE_SCREEN_PLAN.md (not built), docs/plans/HOME_OVERHAUL_PLAN.md
  (dynamic solver any aspect ≥8/10 target; Home overhaul agent in progress).
- **Agent/TUI regression:** second fleet aborted ~8m34s (spawn_fleet default
  timeout); rerun via spawn_agent timeout 1800/1200. Competition partial work
  recovered from abort and committed.
- **Pending:** Home overhaul finish/verify; Settings live verify; TUI regression
  tickets; manifest-page CRUD UI; server S1; STT/TTS; remaining streaming rails
  (workflow/subagent); field tearing/perf; competition video/X/form/live demo;
  fork nesting draw indent in Sessions; command manifests docs alignment.

## 2026-12-17 06:00 UTC — autonomous sprint slice 1
- Home empty stage: fills blank NOW area with READY AGENTS (default/deepsearch/
  brainstormer prod) + recent prompts + try hints; ctx meter uses same
  provider-known window as chat footer (Savant shows 4.0M not 128k).
- Block operators unit test (range selection, delete/undo/redo, move/undo,
  selectedBlocksRefs) added; test-ui-model passes.
- Chat slash args: rich provider/model/theme/debug/compact/trim/thinking/field/
  settings/session/copy/export/summarize/ask + manifest-name suggestions with
  descriptions; arg rows display value only (no repeated /cmd).
- Manifest page package actions: `e` export selected module to
  ./exported-manifests/<name> (collision suffix), `d`+`d` archive to
  <manifestsRoot>/.trash (recoverable; refusal outside writable root; fixed
  dangling selection after refresh); help updated. Tested export live;
  archive crash fixed.
- Verified Relics empty state tailored; tree header shows `tree on/flat`.

## 2026-12-17 06:15 UTC — autonomous slice 2: voice abstraction
- Added `src/voice/voice.hpp`: STT/TTS provider abstraction + implementations
  (OpenAI-compatible HTTP via curl — Groq free tier / self-hosted endpoints;
  command template providers for whisper.cpp/piper; espeak-ng fallback).
- CLI `leviathan voice [status|transcribe <file>|speak <text>]` with local
  `--out/--provider/--model/--voice` parsing (bypasses global getopt so local
  flags work); chat `/voice status|transcribe|speak` wired to same layer.
- docs/VOICE.md. Verified offline command-provider transcribe/speak + status/
  help/missing-key errors; cloud path not live-probed (no quota probes).

## 2026-12-17 06:30 UTC — autonomous slice 3: server REST S1 subset
- Server routes hardened: bearer or X-Api-Key auth on /v1/chat/completions,
  /api/v1/providers, /api/v1/self, sessions CRUD; CORS DELETE + headers; no
  hardcoded deepseek/openai-default (factory provider/model, ephemeral
  completions or X-Session-Id attach, max_tokens typo fixed, usage tokens).
- Added /api/v1/self capability manifest (methods/providers/limits/auth/uptime)
  and /api/v1/sessions REST surface (GET list/detail, POST create, DELETE,
  POST prompt/stream/cancel) sharing agents with legacy endpoints; legacy
  agent prompt/stream refactored through doPrompt with busy exception guard.
- `leviathan serve` resets SIGINT/SIGTERM to default so listener stops cleanly;
  verified health/401 self/200 self/create/list/providers/delete/completions
  401 + clean kill on 127.0.0.1:1808x. No LLM inference called (no quota).
- Remaining server S1: WebSocket actor transport, per-session event seq/log,
  queues/idempotency, reconnect since cursor, steer buffers.

## 2026-12-17 06:50 UTC — autonomous slice 4: manifest import UI + tests/docs
- Manifest pages `i` opens inline path modal (header subline preview): imports
  a module dir/file into primary manifests root by detected kind, collision
  suffix `-imported`, invalidates cache, flash notice; verified live in isolated
  root (tool module copied to temp root/manifests/tools, no repo pollution).
- `a` on Manifests/Tools/Relics now clears kind/tag/search/memo and shows all
  manifests (was leaving facet filters); verified header `109 manifests · all`.
- Fixed test-ui-timeline aggregate initializers; findHarnessPath now walks
  ancestor dirs from exe so test-session finds repo harness in temp cwd
  (was aborting); full offline test batch passes.
- Added demo/VIDEO_SCRIPT.md + demo/TRANSCRIPT.md real capture commands,
  README/checklist current-state updates; CLI --help lists sessions/manifest/
  voice; docs/VOICE.md; voice abstraction verified offline.

## 2026-12-17 07:05 UTC — TUI tester tickets triage
- REG-001: provider picker includes subq first + dynamic available list; default
  agent resolves before picker (bare no-config launch -> subq/subq-savant-1.4
  chat, verified no picker).
- REG-002: Tab completion single command now refreshLiveCompletion -> arg menu
  appears immediately (/debug , /model ).
- REG-004: ? on empty composer opens help; with text inserts ?.
- REG-005: !cmd clears composer immediately; runtime tick keeps live during
  shell worker; added bridge.wakeNow wake hook called by worker -> output Log
  row lands without another key (verified !echo hi renders $ echo hi/hi).
- REG-003 cp-all confirmed present in /help list.
- Tests: test-chat-scene/test-ui-model pass.

## 2026-12-17 07:20 UTC — final autonomous verification sweep
- TUI fixes live-verified: no-config bare launch boots default `subq/subq-savant-1.4`
  chat (no picker); `?` empty composer opens animated help; `!echo hi` clears
  composer at submit and output Log row lands without extra key via
  bridge wake hook; `/debug` Tab arg menu refresh.
- TUI_KEYBINDS.md rewritten for current LEVIATHAN hub/chat/select/settings/CLI
  (old MK3/cortex binds doc replaced).
- Tests green: test-ui-model, test-chat-scene, test-footer, test-parser,
  test-protocol, test-compaction, test-context, test-cli-precedence,
  test-prompt-history, test-manifest-catalog (updated PROD/lab split),
  test-session (harness lookup ancestor walk fix), test-ui-timeline.
- Offline competition evals pass (snap_smoke/context_smoke/efficiency);
  voice HTTP path verified against local mock STT/TTS endpoint (no cloud quota).
- Installed binary deployed via make install at latest slice. Working tree clean
  after commit. Remaining operator-gated work: video recording/screenshots,
  X post + entry form; roadmap: WebSocket actor server, manifest UI deeper CRUD,
  field tearing/perf.

## 2026-12-17 07:35 UTC — verify pass + hub boot regression fix
- Multi-size tmux sweep (80x24, 100x30, 200x22, 60x40 min notice): found
  LEVIATHAN_BOOT=hub regression caused by early default-agent resolution
  filling manifestPath before bareLaunchIntent was captured -> captured flag
  before default resolution; Home boot restored at all sizes, chat/bare still
  default subq/subq-savant-1.4. Committed.

## 2026-12-17 07:55 UTC — server S1 minimal WebSocket endpoint
- Added httplib WebSocket route `/ws/v1` (cpp-httplib 0.56 ws support already in
  dep): hello/welcome (token auth in frame or header; ping allowed pre-auth),
  ping/pong, attach with `since` replay from per-session bounded 256-event ring
  (`{v,type:event,session,seq,turn,ts,kind,data}`), detach, blocking prompt with
  ack + turn_started/token/turn_finished while streaming; steer/cancel over WS
  return `not_supported_yet` (use REST cancel).
- Verified with Python websockets client against local serve: preauth ping,
  hello/welcome, ping/pong, REST create, attach/attached, missing-session error,
  steer not_supported_yet, detach/ack, DELETE cleanup, clean kill. Prompt
  streaming path not exercised live (no inference/quota probe).
- docs/SERVER_MODE.md + README server status updated; remaining actor queue,
  idempotency, multi-subscriber fan-out, non-blocking steer/cancel.

## 2026-12-17 08:15 UTC — field frame prefetch (stutter/tearing mitigation)
- Empirical frame log (180x50 Home, 4s, LEVIATHAN_FRAME_LOG): baseline avg
  5.5ms/frame with draw spikes up to 13ms (frame 26ms) at 100ms bucket bake
  rollovers.
- Implemented shared_ptr FieldFrameCache + one-bucket lookahead prefetch in
  src/ui/gfx/field_raster.hpp (deduped pending, FIFO cap 72, safe against
  reference invalidation; old global LRU still used by dedsec shaders).
  Same run: draw_ms peaks 13 -> 6ms (frame peaks 26 -> 21ms); avg ~5.7ms.
- test-ui-model/test-chat-scene pass; installed. No visual tearing claim — this
  removes render-thread bake hitches; terminal visual tearing investigation
  remains separately open.

## 2026-12-17 08:35 UTC — WS async actor-lite (steer/cancel/idempotency)
- WS prompt now runs on worker thread while read loop stays responsive:
  concurrent `steer` -> Agent::queueSteer ack, `cancel` -> Agent::requestStop
  ack; request_id cached ack replay (idempotent resend, bounded 512); worker
  streams seq events; handler joins workers before close; removeAgent refuses
  busy sessions (pointer safety).
- Verified locally: hello/welcome, steer ack, cancel ack, attach zero replay,
  delete idle session, clean kill. Prompt streaming path still not live-probed
  (no inference/quota call). Remaining: queue when busy, multi-subscriber
  fan-out, snapshots; docs updated.

## 2026-12-17 08:50 UTC — WS multi-subscriber live fan-out
- Added LeviathanServer wsSubs_ registry (attach registers callback, detach/
  close removes); worker emit broadcasts seq-framed event to other attached
  sockets while origin gets direct frame (no duplicates); callbacks copied
  under lock and invoked outside; handler joins workers before removing subs.
- Build/install clean; local handshake/attach/detach/steer/cancel tests still
  pass (fan-out live events not exercised with real inference). Remaining:
  busy prompt queue, snapshot events, peer federation.

## 2026-12-17 09:10 UTC — WS bounded prompt queue + verified stream/fanout
- WS prompt queue cap 8 per session; busy WS turns queue and ack `{queued:true,
  position}`, worker drains queue sequentially emitting per-turn seq events;
  non-WS busy session returns session_busy; queue_full error at cap.
- Verified end-to-end against local fake OpenAI endpoint (ollama provider at
  127.0.0.1:11434, no API quota): WS prompt streamed turn_started/token/
  turn_finished; second prompt queued and drained (2 starts/2 fins); second
  attached client received all 6 fan-out events; idempotent request_id resend
  returned same turn_id without rerun; detach + delete clean.
- Remaining server: snapshot events, REST prompt queue parity, peer federation.

## 2026-12-17 09:50 UTC — operator "reread prompts" follow-up: padding/history scope/naming/plans
- Chat customization: added CHAT settings Horizontal Padding (None/Tight/Cozy/
  Roomy/Wide = 0..4 cells) + Vertical Padding (0..3); applied via
  chat::chatContentFrame around transcript/prompt/footer/menu while field stays
  full-bleed; persisted ui.json chat_pad_x/y. Verified isolated padded chat.
- Prompt history configurable: Settings CHAT → Prompt History Per-CWD/Global;
  prompt_history.hpp scope flag + global.txt path; persisted
  prompt_history_scope; default per-CWD unchanged; recursive documented only in
  docs/PROMPT_HISTORY.md.
- Money cap: documented runtime.max_cost_usd in agent schema + added explicit
  runtime.max_cost_usd: 0 to default agent (loader/config/Settings/CLI already
  bound; verified dry-run).
- Old naming cleanup: moved stale mk3_tui_app.hpp/cortex_theme.hpp/
  include/cortex/cortex-mk3.h to docs/archive/legacy_naming; scrubbed
  cortex-mk3/CORTEX MK3 from active docs (excluded archive/decisions/notes);
  only legacy_migration.hpp keeps compat refs.
- Plans restored as docs: IDLE_SCREEN_PLAN.md (plan only per operator),
  HOME_OVERHAUL_PLAN.md; docs/PROMPT_HISTORY.md added.
- test-ui-model/test-chat-scene/test-footer pass; binary installed.

## 2026-12-17 10:15 UTC — prompt reread: modules in Settings + manifest cleanup
- Settings volume/modularity: CONTEXT now exposes live Trim Enabled / Trim Filter /
  Trim Tail Cap / Compaction Enabled / Compaction Profile toggles (Agent setters);
  MODEL exposes live Thinking Level / Max Output Tokens / Temperature. Persistence
  remains agent.yml/config; rows note live semantics.
- Manifest hygiene: fixed duplicate `generalist` manifest (was name: coder /
  coder description); default summary updated to SubQ Savant primary; stale
  agent-lib-cpp paths scrubbed from manifests/skills + context_discover example.
- Legacy env hardening: migrateLegacyEnv ignores stale CORTEX_HOME values
  pointing at dead agent-lib-cpp repo; clean/stale env dry-runs resolve active
  project harness. All agent manifests dry-run clean.
- Installed; tests pass.

## 2026-12-17 11:05 UTC — commit catch-up for padding/history/naming/default-field
- Previous padding/prompt-history commit accidentally staged only the three
  legacy-name `git mv` renames (git add error on removed include/cortex path);
  committing the actual code/doc changes here.
- Chat field default is now ON for chat (full-bleed field matches Home and
  operator expectation); explicit `chat.field_bg` toggle still available.
- Trim policy alias (`trim.policy` documented alias for filter) no longer
  emits a bogus compaction legacy-key warning; lab manifests with stale
  `compaction.policy` renamed to `filter`; all agent manifests dry-run clean.

## 2026-12-17 11:25 UTC — manifest config editor + Settings VOICE
- Manifest config page (agent.yml structured editor) now exposes fallback
  provider/model, runtime.max_cost_usd, trim trigger tokens/pct; Number
  validation allows >=0 (temperature still 0..2). Money cap can be edited from
  the dedicated agent manifest page as operator requested.
- Settings adds VOICE section (live STT/TTS provider/model/voice/key-state
  read-only status; env-driven; links CLI/docs).

## 2026-12-17 11:45 UTC — CLI parity list surface
- Added `leviathan list --manifests` (all manifest kinds with source/origin/rel
  path) matching package provenance surface; `list --providers` now includes
  subq (SubQ Savant 4M / Snap) in the provider legend.

## 2026-12-17 12:05 UTC — help accuracy per manifest scene
- Added manifestSceneHelpRegistry(kind, detail) + helpOpenElapsed in
  section_help.hpp: Feed/Relic/Tool/Workflow list+detail scenes now pass their
  own registry + animated elapsed to drawHelpOverlay (previously generic chat
  keys; Relic/Workflow detail had no visible help at all).
- Removed remaining static key legends in Relic detail/Workflow inputs panel;
  Workflows help lists r/. /Z/[ ] keys; Tool detail uses animated overlay.
- tests/install pass.

## 2026-12-17 12:25 UTC — proposed command batch (low-risk wrappers)
- Added slash commands: `/new [agent]` (arms fresh session, clears agent
  history/transcript, optional hot-swap launch), `/stats` (current session
  tokens/cost/history/rows + disk session/record totals), `/doctor`
  (provider/model/manifest/harness/roots/key-presence/cwd self-check),
  `/undo` + `/redo` (block op stack), `/expand [all|none|block]`.
- Catalog/descriptions/help lines + docs/TUI_KEYBINDS + PROPOSED_COMMANDS
  updated; verified `/doctor` and `/new` live in isolated chat; tests/install.

## 2026-12-17 18:40 UTC — PR #1 merged + higher-level protocol/subagent audit
- Reviewed and merged PR #1 (silver-giggle README rewrite) conflict-resolved:
  kept grounded context-first framing/What-it-provides/protocol example, preserved
  competition-required Savant/Snap sections + current feature list; pushed main
  (PR #1 state MERGED, merge commit 618ba41).
- Wrote docs/audits/AGENT_PROTOCOL_SUBAGENT_AUDIT.md (higher-level audit + proposal):
  current agent actions (prompt/inspect/list, modes, depends_on, lineage,
  budgets/guards) vs gaps in control/visibility/flexibility/persistence/
  permissions; proposed AgentJob/FleetManager handle model, ops
  status/spawn/wait/steer/cancel/kill/fork/events/configure, typed envelope,
  per-child grants/budgets, event stream/persistence/UI/server rollout, open
  operator questions. Delegated deeper runtime/parser audit + workflow overhaul
  plan + flash slop audit running in parallel.

## 2026-12-17 18:44 UTC — narrow/portrait Home + chat minimum size
- MainScene min-size gate now allows Home down to 44x12 (Home's Tiny/Portrait
  solver); other hub pages keep 80x18 until similarly adaptive. Agent chat
  min lowered to 44x12. Verified Home at 60x40, 50x60 portrait, 44x16; no min
  notice on Home.
- Operator TODO captured: custom dynamic git graph view (reuse Workflows
  view/canvas possible).

## 2026-12-17 19:05 UTC — cognitive_engine.alt + per-tier retry policy; audit fixes
- **Alt tier**: `cognitive_engine.primary/alt/fallback` now forms a 3-tier
  failover chain (primary → alt → fallback) with per-tier provider/model,
  temperature/max_tokens, thinking metadata, and retry overrides. Verified
  live with local fake ollama (primary 503 → alt success `ALT_OK:good-alt`).
- **Retry policy**: all 3 tiers accept `retry:` blocks; global `runtime.retry`
  defaults; harness retries (`empty_response_*`, finish-reason flags) and
  provider transport retries (`provider_max_retries`, `provider_initial_backoff_ms`,
  `provider_max_backoff_ms`, `provider_backoff_multiplier`; aliases
  `network_*`/`max_retries` etc) are overrideable per tier.
- **Audit fixes folded in**: WS idempotency keyed by (session, request_id);
  queued prompt origin auto-subscribed; WsSink shared lifetime prevents
  disconnect/subscriber UAF; queued events delivered to origin socket;
  AgentInstance shared_ptr lifetimes; DELETE busy returns 409; espeak default
  voice `en-us`, TTS `--fail` + stale output cleanup + honest status endpoints;
  clearTranscript clears undo/redo/selection/steer state (fixes /new+/undo
  cross-session resurrection); tests added.
- Audit doc landed: `docs/audits/LEVIATHAN_AUDIT_FLASH.md` (10 ranked findings);
  remaining top followups: `/settings <section>` arg wiring, per-field manifest
  validation, single-file export fix, Makefile build stamp provenance, docs
  (`SERVER_MODE.md`) honesty sync, server tests.

## 2026-12-17 19:15 UTC — agent-loop audit remediation (P0/P1 sweep)
- **P0-1 SIGPIPE/cancel**: SIGPIPE ignored in both entrypoints; process::Spec
  shouldStop kills child group on cancel; exec/runCmd pass runIsActive; action
  threads inherit Agent RunControl via TlsRunGuard; waitForActions re-queues
  unfinished futures instead of blocking in future destructors on cancel/timeout.
- **P0-2 protocol final**: streamed `<response final="true">` now sets
  finalResponseSeen_ before close; post-final actions blocked (test added).
- **P0-3 sandbox**: canonical tool aliases (read/cat/write/save/simple_fs_write/
  exec aliases...), canonical/weakly_canonical path checks (relative traversal
  + symlink escape rejected), exec argv0 whitelist + shell metachar rejection;
  tests added (7/7 sandbox pass).
- **P0-4 workflow parallel_race**: no detached stack-ref threads; all branches
  owned + joined; per-child mutex + iteration/timeout clamp; exception capture;
  trace push locked.
- **P0-5 server**: shared_ptr refactor completed earlier; OpenAI-compat
  X-Session-Id busy guard + RAII reset; non-loopback bind without token refused
  in both `serve` and `leviathan-server`.
- **P1s**: parser timeout attr safe parse; EOF flush mode-aware (truncated
  response emitted as RESPONSE, unterminated action protocol_error, state
  unlatched); retry isolation preserves protocol log via ProtocolLog::truncateTo
  + Parser::resetAttempt (usedActionIds/retainedResults kept), retries suppressed
  after an action executed in the attempt; action exec serialized under
  recursive mutex; parser resolveVars/fail counters locked; dedup restricted to
  read-only allowlist, cleared per generation, no longer persisted; waitForActions
  requeues unfinished futures.
- **Other**: /settings <section> wired; manifest validation by key bounds;
  single-file manifest export fixed; Makefile generated build_stamp.hpp so
  `leviathan version` commit matches HEAD (verified dc9df20); SERVER_MODE docs
  truth table separates LIVE vs PLANNED; audit docs committed.
- **Tests run**: test-parser 28/28; test-protocol 29/29; test-sandbox-context
  7/7; test-ui-model all passed; test-delegate 7/7; test-workflows 6/6;
  manifest-semantics alt/retry new test PASS (3 pre-existing unrelated fails);
  iteration-cap test pre-existing FAIL (history harness-limit assertion, not
  diagnosed yet).
- **TODO operator**: sessions page yank session reference (`y`) + session refs.

## 2026-12-17 21:00 UTC — schema regression checks + feeds/relics input_schema + autonomous policy/UI
- Added src/manifest/yaml_json.hpp; tool input_schema/output_schema now also
  accept aliases schema/params_schema/result_schema, copied onto ToolDef and
  serialized in Tool::toJson. Regression guard test covers tree input_schema
  (name: main, required:[path], properties).
- Feeds: loadFeedManifest parses feed-level + per-tool input_schema/output_schema;
  FeedEngine exposes feedInputSchema/outputSchema; prompt <feeds> renders
  input_schema/output_schema (and manifest tool schemas).
- Relics: DockerRelicDef parses input_schema/output_schema/endpoints; Relic base
  has virtual inputSchema/outputSchema; DockerManagedRelic implements; prompt
  <relics> renders schemas; toJson includes them. Tests 19/19 catalog.
- Sessions page: SESSION ID column + full id in detail/medium rows; y yanks id;
  /session auto-copies id + /session id/copy/yank; tests added.
- Chat footer: auto idle 3 rows; row1 engineers metadata (turn/iter/mode/think/
  sess), expanded rows mode/temp/top_p/maxtok/sess; row4 full session id.
- XML params generic renderer fixes, autonomous continuation always-on in
  autonomous mode; verified XML action end-to-end + refire with fake ollama.
- Default manifest mode: autonomous (operator provider edits preserved).

## 2026-12-17 21:30 UTC — evals page, support agent + context analyzer, protocol leniency/render fixes
- **Evals hub page** (`DashboardSection::Evals`, pill key `e` from non-export pages):
  scans evals/ (cases.json, scenarios/*, results/*, scripts/docs), list+preview pane, j/k select, y yank path, r refresh; model refreshEvals tested.
- **Support agent** (`manifests/agents/support/`): harness's harness — context/session/manifest/eval diagnostics; imports standard tools + context_analyze.
- **context_analyze tool** (`manifests/tools/context_analyze/`): offline stats + SubQ Snap typed decisions (sufficient/contradictory/quality/next_focus) + Savant structured audit (`mode: snap|llm|both|offline`), secret-safe. Added to default agent imports.
- **/context dump**: exports current agent raw context JSON (`/tmp/leviathan-context-<session>.json`) for context_analyze; `/context show` unchanged; completion updated.
- **Protocol leniency**: missing/empty action name/id auto-inferred/generated (command->exec; auto_action fallback) instead of protocol_error; self-closing action attrs supported; XML params render cleanly as YAML (fix formatActionBodyYaml gate); streaming partial tag strip.
- **Input text mode** added for feeds/relics/tools (`input_type: text`, `text_param`), feed/relic schemas surfaced in prompt; docs CANON/harness updated (prefer scalar attrs on `<action>`).
- Tests: parser 31/31; manifest-catalog 18/18; ui-model all pass (incl evals model tests); pill geometry pass.

## 2026-12-17 22:00 UTC — session substrate-1797536648089 analysis + autonomous provider-error no-stoppage
- Analyzed session `substrate-1797536648089` (markdown-buddy maintainer run):
  agent copied/built markdown-buddy; AUTO_CONTINUE fired at iters 21-24; then
  stream stall at iter 25 triggered terminal provider_error fake-final response
  and ended the run (operator cancelled at 26). History run1 result was elided
  10.1KB due 30k compaction trigger (model window ~1M).
- Fixed stream catch for `runtime.mode=autonomous`: TerminalFail now emits
  AUTO_CONTINUE + autonomous_retry harness, sleeps bounded backoff, preserves
  executed results, and returns to loop instead of emit.finish/fake final;
  explicit final/operator cancel/budget still stop. Added FailOnceProvider test
  (completion-policy 31/31). Full findings: docs/SESSION_1797536648089_ANALYSIS.md.

## 2026-12-17 22:30 UTC — builtin tool gap research + P0 tools
- Researched Claude Code / Codex CLI / OpenCode / Cline / Aider / Goose builtin tool surfaces vs LEVIATHAN; full table + gap plan saved in docs/audits/HARNESS_TOOLS_COMPARISON.md (artifact copy).
- Top gaps: plan/todo, permission approvals/hooks, background process sessions, multi-file apply_patch, subagent lifecycle tools, context introspection, rich read/vision, builtin web_search, code-mode, memory/MCP.
- Shipped P0 #1/#2 immediately: plan_todo builtin (tree paths, statuses, undo, <plan> prompt injection, checkpoint persistence) + context_status + context_compact builtins; manifests/imports/no-manifest fallback; tests 41/41. `/context analyze` async slash command + context_analyze tool landed (offline+Snap+LLM notice).

## 2026-12-17 23:00 UTC — background exec sessions (P0 tools gap #3)
- `exec` gains `background: true` → `{session_id,status}`; new builtins
  `exec_output` (tail_lines/pattern, done/exit/cancelled/bytes), `exec_kill`
  (stop + join + optional remove), `exec_sessions` (list); bounded 256KB
  buffers, stop propagation kills process group; process::Spec timeoutMs<=0
  now means no timeout. Manifests + default/support imports + fallback list.
- BackgroundExec tests pass (completion-policy 48/48).

## 2026-12-17 22:15 UTC — golden state after operator steers (pre-compaction)
- **Shipped this slice (uncommitted at time of writing, verify git):**
  apply_patch multi-file builtin (+ manifest, default/support imports, tests);
  context_yank builtin (`yank` alias; sources text/last_result/action/result/record/history/file/clipboard,
  pattern/head/tail/line range, named `${yank_<name>}` repaste via actionResults_,
  target file/clipboard; manifest + imports + tests 58/58);
  session_bundle tool + harness-analyst agent manifest (SubQ Savant 4M primary,
  trim/compaction disabled, imports session_bundle/context_analyze/context_yank);
  context_analyze fixes (default max_context_chars 4M, snap cap 1M, llm_max_tokens
  default 32768, reasoning-only handling/no binary fallback); context_status
  context_window fallback via providerKnownContextWindow; removed "RESULT" word
  from result headers (✓/✗ + color carry status; chat classification/semantic
  checks updated; ui-model test updated); harness prompt `manifests/harness/default.md`
  fully expanded (examples, tips/tricks, tools matrix, yank, background, patch,
  plan, session audit, subagents, steer, recovery, autonomous no-stoppage).
- **Verified:** completion-policy 58/58 (incl background/apply_patch/yank),
  ui-model all passed, parser earlier 31/31, manifest validate for new tools/agent,
  `make install` succeeded to ~/.local/bin/leviathan. Session analysis tested on
  `substrate-1797539193025`: session_bundle + Snap + Savant (see
  docs/SESSION_1797539193025_ANALYSIS.md). Snap said context_quality 2.25,
  next_focus compact (0.476). Savant audit returned root causes/priorities.
- **Operator directives pending:** evals page is 3/10 → polish next; chat
  rendering/UI/color issues resume ASAP; harness prompting expanded (done this slice,
  keep iterating); built-in yank implemented; use SubQ decision model to grab golden
  bits lost with compaction (session analysis + notes + Snap run).
- **Open P0/P1:** AUTO_CONTINUE escalation/backoff (no stoppage!), missing-name
  action quality, duplicate-id policy, unterminated_action tail diagnostics,
  session P0 new-session-stops-other-session/name corruption; session refs in
  prompt/context; evals live-run view; competition submission deadline
  2026-12-18 23:59 PT (operator-gated).
- **SubQ Snap golden-bits pass** (pre-compaction state file `/tmp/golden_bits_state.md`):
  context_sufficient 0.997, contradictory 0.023, quality 3.28/4, next_focus
  `continue` 0.867 (confidence 0.82) → continue shipping highest priority;
  golden bits preserved here + SESSION analysis doc.

## 2026-12-17 22:20 UTC — manifest ownership + thinking write-back + steer ledger
- Manifests tree now includes explicit agent imports even when outside active
  manifest roots (e.g. default's `../../../manifests-lab/tools/context_discover/tool.yml`
  appears under default as imported; tree/squeezer/context_analyze/web_search/
  web_fetch/diagram-render also nested under default; synthetic catalog entries
  for non-root imports; directory nesting preserved; first importer wins for
  shared imports). Tests added (ui-model all passed).
- Chat `/thinking`, `/max-tokens`, `/temperature` now persist to active agent.yml
  (`cognitive_engine.primary...`) via targeted comment-preserving scalar write
  with temp validation + backup + atomic rename; notice says live + manifest saved
  or live-only reason. shared helper src/ui/manifest_yaml_edit.hpp; test verifies
  reload + comment preservation.
- **Operator steer ledger (reread list):** evals page 3/10 polish pending;
  chat rendering/UI/color issues resume ASAP; harness prompting expanded (keep
  iterating); built-in yank done; context analysis/debug utilities + harness-analyst
  4M tested on substrate-1797539193025; Snap golden-bits pass done; default
  context_discover/imports tree fixed; thinking switch reflected in manifest;
  no stoppage autonomous; protocol revision; input_schema; session IDs; manifests-lab
  opt-in; competition deadline 2026-12-18 23:59 PT operator-gated.

## 2026-12-17 22:55 UTC — chat prefix cleanup + action final="true" semantics
- Chat rendering: removed uppercase type prefixes (TOOL/AGENT/FEED/RELIC/
  WORKFLOW/ACTION/THOUGHT/STATUS/RAW/ERROR/LEDGER/RESULT); headers start with
  action name or subtle glyph (… thought, ✓/✗ result, ⚠/⏱/⏹/↺/▣/⟹/· status,
  ~ raw, ≡ ledger) with color/rail carrying kind. Chat block classification /
  header wrap / line styles updated to token-based classification. Result body
  no longer duplicates timing/bytes meta line (header owns it).
- Action final="true" semantics: parser reserves `final` (ParsedAction.final),
  protocol modifiers/UI meta chip `final`; loop validates sync + success +
  non-empty output, rejects multiple/async/failure/empty with
  `final_action_rejected` harness and keeps turn live, finalizes with action
  output (tool/feed/relic/agent/workflow) and ends turn without another
  generation; replaces premature response. Harness prompt documents contract.
  Tests: completion-policy 64/64, ui-model all passed, install OK.
- Operator TODO added: built-in self-manifest CRUD tools (own module scope,
  safety/validation/backup/diff, built-in reload/hot-reload tool) and built-in
  manifest version control / disaster recovery (checkpoints, history/diff,
  restore, git integration).

## 2026-12-17 23:12 UTC — evals page polish (3/10 → stronger)
- Header: EVALS + visible/total + kind filter chips (all/case/scenario/result/
  script/doc) with root path; hairline divider.
- Filtered two-column list with colored kind badge, bright title, summary dim,
  selected accent rail + panel; visible/filtered count; scroll marker; footer keys.
- Detail pane: title hierarchy + kind/status/size + relPath + wrapped summary,
  hairline, scrollable PREVIEW (PgUp/PgDn/Home/End) with line/key tinting
  (id/why/prompt amber, bullets cyan, comments muted), position range + scrollbar.
- Keys: f cycles eval filter; PgUp/PgDn/Home/End scroll preview; Enter reloads
  preview; help registry updated. Tests: eval filter/count/move/scroll reset added;
  ui-model all passed; make install OK.
- TODO added: new streaming mode (args + tool IN/OUTPUT live streaming) while
  keeping current mode selectable.

## 2026-12-18 00:05 UTC — bench feedback fixes
- apply_patch raw body accepted (dispatch maps action.content → patch; impl reads `input` fallback); tool.yml documented; test added.
- duplicate-id replay no longer emits ERROR event (idempotent success path; parser_test updated 31/31).
- term tool: added `resize` action (w/h/cols/rows → tmux resize-window); fixed name guard; send Enter defaults true with text / false for keys-only; manifest schema/examples updated; verified create/resize/kill live via script.
- Prompt drift fixed: removed editor notes/contradictory Else from persona/default.md; system/default.md batching rule reconciled with harness.
- Tests: completion-policy 65/65, parser 31/31; build install next.

## 2026-12-18 00:35 UTC — progressive streaming mode v1 (classic retained)
- New setting `chat.streaming_mode` (ui.json `streaming_mode`, default 1
  Progressive; 0 Classic): Settings · CHAT → Streaming Mode.
- Progressive: partial JSON action args parse into clean YAML-ish key/value
  lines as tokens arrive (formatPartialJsonArgs tolerant scanner; no raw JSON
  fragments); partial XML already clean; partial action rows show `· streaming`,
  partial tool-output result rows show `· live`; headers/classic behavior
  preserved when Classic selected. Partial result/tool output updates use
  existing partial RESULT upsert + live tool output path; format flag threaded
  through projection/result formatter.
- Tests: ui-model all passed (progressive partial JSON, classic raw preserved,
  streaming/live headers). Install OK.

## 2026-12-18 01:05 UTC — self-manifest CRUD + reload/hot-reload + local VCS
- New builtins (Agent special tools):
  * `manifest_self`: list/read/write/create/update/delete(archive to .trash, refuses active agent.yml)/patch/validate scoped strictly to active module dir (relative paths, traversal/symlink escape rejected); YAML & active agent.yml validated before write (strict root checks); atomic tmp+rename; automatic `.manifest-vcs/entries/<id>` blob before mutation; patch rewrites paths to module-absolute, validates scope, backups touched files and rolls back on failure.
  * `manifest_vcs`: status/checkpoint/snapshot/log/history/restore/rollback over module-local `.manifest-vcs/` (full snapshots + entries); restore auto-checkpoints current state and moves extra files to `.trash/pre-restore-<id>/` (never hard delete); entry restore reinstates deleted/changed files or archives newly added ones.
  * `manifest_reload` (aliases hot_reload): validate-first hot reload; strict agent root validation; preserves runtime paths/env; reloads prompts (harness/system/persona/user), config (provider/model/temp/tokens/retries/thinking/runtime), tools from manifest, feeds/relics/subagents, invalidates catalog cache; provider swap attempt with warning; validation/reload failure keeps previous state intact; optional backup snapshot.
- Manifests added + default/support/harness-analyst imports + no-manifest fallback; harness prompt documents self-modify safety + tools table row; TODO items checked with followups (git integration, UI hooks).
- Tests: completion-policy 83/83 (module list/write/traversal rejection/invalid YAML untouched/checkpoint/restore/delete archive/entry restore/hot reload/invalid reload preserved), ui-model all passed; manifests validated; install OK.

## 2026-12-18 01:35 UTC — progressive streaming v2 + bench prompt pack
- Progressive streaming v2: action cards render args as YAML-ish from first
  streamed byte through close (no partial-YAML→full-JSON jump); partial JSON
  values use plain style when safe; multi-line strings (commands/patches/content)
  render as YAML block literals `|` instead of escaped `\n` soup; partial result
  rows bypass stored-meta stripping so live tool output lines aren't dropped.
  Classic mode still available (chat.streaming_mode / Settings · CHAT).
- Bench prompts added under `manifests/prompts/bench/`:
  `maintainer-redteam.md` (full phased maintainer red-team benchmark) and
  `cmus-reinvent.md` (clone cmus as clean-room reference, feature matrix,
  reinvent real music-player TUI on INKCELL, PTY stress/persistence/harness
  report), plus bench README + prompts index.
- Tests: ui-model all passed (partial/full YAML/block/multiline), install OK.

## 2026-12-18 02:05 UTC — AUTO_CONTINUE stall escalation (no stoppage)
- Autonomous stall continuation now tracks consecutive stall streak per turn
  (resets on any action results/final). Escalation: streak>=2 adds STRATEGY SHIFT
  (one concrete action, no repeated thought/plan) + bounded backoff (300ms..1.5s);
  streak>=4 adds ESCALATION scaffold; streak==3 switches engine tier to alt
  (saves primary + restores at turn end), streak==6 to fallback if configured.
  Harness XML includes stall_streak; AUTO_CONTINUE status includes streak.
- Empty upstream autonomous retry also feeds the same streak/escalation path.
- Tests: completion-policy 85/85 incl consecutive-stall escalation reaching final
  without stopping. Install OK.

## 2026-12-18 02:40 UTC — release test gate green
- Fixed stale semantic tests + runtime consistency:
  * duplicate-id replay now emits INFO TokenEvent (not ERROR) per bench feedback;
    protocol test 27 updated to INFO; protocol 29/29, parser 31/31.
  * iteration-cap test accepts current runtime harness format; PASS.
  * manifest semantics: full schema XML flags in test; coder path updated to
    manifests-lab; sub-agent slim-card contract asserted; 16/16 PASS.
  * drawEvals hairline UTF-8 rule fix (no char overflow warning).
- Gate: `make -j all-tests` green (ui-smoke chat-scene/ui-model/session-controller
  included), test-iteration-cap 1/1, manifest-semantics 16/16, completion-policy
  85/85; `make install` OK.
- Bench prompts committed 9770e71 (maintainer-redteam + cmus-reinvent).

## 2026-12-18 03:00 UTC — protocol nuisance fixes (unterminated tail + auto-name inference)
- Unterminated `<action>` at EOF error now includes offending tail (≤180 chars)
  and close-tag hint in result/error + metadata tail, so model can correct.
- Missing-name generated `__auto_action_N` dispatches infer from params
  (url→web_fetch, pattern→grep, path→list/fs_read or fs_write if content,
  command/cmd/argv→exec, content→fs_write) when inferred tool is imported.
- Parser tests 31/31, install OK.

## 2026-12-18 03:20 UTC — competition docs + sandbox audit TODO
- Competition package refreshed: README features/numbers (943 files, ~1.57M
  est tokens, manifests-lab opt-in wording, progressive streaming/action final/
  new tools), DEMOS evidence snapshot, SUBMISSION_CHECKLIST/COMPETITION statuses,
  offline evals verified (contextmax_efficiency, snap_smoke, context_smoke PASS;
  fixed context_smoke retry waitM check); release test matrix all green
  (all-tests, catalog 18/18, delegate 7/7, workflows 6/6, feeds 78/78,
  protocol-event-diff 13/13, session-roundtrip/ui-timeline/gen-cut/sandbox).
- TODO added: sandboxing audit across all modes + design full VM mode.


## 2026-12-18 04:00 UTC — sandbox audit + quick security fixes
- Wrote `docs/audits/SANDBOX_AUDIT.md`: mode matrix (process = advisory policy-only,
  docker = real but unhardened, chroot = accepted but NOT implemented, vm =
  proposed), per-tool enforcement map, 22 findings with severities/root causes,
  fix plan, full VM mode design (QEMU/KVM microVM recommendation, tool-executor
  vs whole-agent models, config shape, vsock RPC, virtiofs/9p workspace, network
  egress, secrets, snapshots, tests, open questions).
- Fixed this slice: `exec` whitelist prefix bug (`makeevil` no longer matches
  `make`); styled-JSON path extraction (`"path" : "/x"`) + compact probes in
  yank/patch (was a real sandbox bypass); context_yank dest/source validation +
  guest rewrite; apply_patch Move-to validation/rewrite; tree/squeezer path gate
  + rewrite; removed direct absolute symlink creation outside workspace in
  process-bind materialization (mirror under `.sandbox-binds` + policy rewrite).
- Tests: policy_test new cases (prefix/tree/squeezer/spaced JSON) pass;
  completion-policy 87/87; sandbox-context 7/7; manifest-semantics 16/16; install OK.

## 2026-12-18 04:40 UTC — server security hardening from whole-repo X-Ray
- CORS/Origin: no more wildcard; explicit `cfg.corsAllowOrigins` /
  `LEVIATHAN_CORS_ORIGINS` allowlist; requests with untrusted browser Origin
  rejected 403 (REST + preflight + WS handshake); allowed origin reflected with
  Vary; removed hardcoded `Access-Control-Allow-Origin: *` on chat completions.
- Auth: constant-time token compare (Bearer/X-Api-Key/WS header/hello token);
  `/health`, `/welcome`, `/api/v1/self` version updated to leviathan-3.1.0.
- Busy TOCTOU: WS claim now uses same `busy.exchange(true)` atomic as REST/OpenAI
  under wsMtx; no concurrent turn race.
- SSE/streaming: mutex-protected response body appends in legacy prompt/stream
  and OpenAI-compat streams (callback threads no longer race httplib Response).
- Body/frame caps: `svr_.set_payload_max_length(4MB)`; WS frame >512KB rejected.
- Legacy DELETE busy now returns 409 (not 404); inactive 404; other failure 409.
- OpenAI-compat route preserves full conversation transcript (all roles) and
  reports per-request usage delta from session prompt/completion counters
  instead of prompt_tokens=0/session total.
- WS idempotency key length-prefixed (session collision-safe) with timestamp
  TTL/LRU pruning (10 min, cap 512).
- New `tests/server_security_smoke.py`: PASS (loopback boot, version, auth,
  evil-origin 403 with token, allowed-origin ACAO, preflight, 5MB body 413).

## 2026-12-18 04:55 UTC — docker hardening + chroot honesty
- launchDocker: `--cap-drop=ALL --security-opt no-new-privileges:true --read-only`
  + tmpfs /tmp & /home/agent + `--pids-limit=512 --memory=4g --cpus=2`; passes
  SUBQ_API_KEY; cleans temp build context/dockerfile after build.
- chroot: CLI/dry-run now warn explicitly policy-only (no OS jail); docs updated.
- Server security smoke PASS; install OK.

## 2026-12-18 03:30 UTC — fork visible/actionable from chat help
- Added chat key `F` (timeline/block focus) to fork the active session (deep
  copy via session::forkSession, title "fork of <suffix>", notice with new id;
  refuses while turn live; active session unchanged — resume fork from Sessions).
- Added `F Fork` rows to both chat block/timeline help registries + TUI_KEYBINDS.
  Existing `/fork` slash and Sessions `f` remain. test-chat-scene all passed;
  install OK.

## 2026-12-18 04:45 UTC — chat interaction fixes (history/follow-up/thoughts/stall/V/V-line/Z/delete) + golden-bits Snap
- History: `historyPrevious`/`historyNext` no longer blocked while turn is
  running (ShellModel).
- Follow-up submit while live: renders a visible YOU row + `⟹ queued follow-up`
  status (root & nested) instead of status-only steer row; prevents swallowed
  follow-up perception.
- Live state: non-running Status events (RETRY/AUTO_CONTINUE/etc) no longer
  demote `turn.running` to idle; status/protocol activity updates lastTokenMs;
  footer silence fallback uses turnStartMs; footer stall honesty preserved.
- Thoughts: publishCleanThought no longer strips/drops/slurps an already
  published thought when later chunks trip noise heuristics; only pure-noise
  first chunks drop; raw thought text preserved.
- Block visual modes: timeline-focus `v` pick / `V` range were accidentally
  trapped inside block-reader branch -> moved to timeline focus; selectedBlocks
  now paint `▌ ` markers (classification/selection handling updated);
  `v/V` toggle notices. `Z` collapses/expands all blocks of selected kind (+help,
  remove stale selectedBlock=0 jumps).
- Delete block selection now nearest block down (prefer next; else last) instead
  of top; tests added.
- Tests: ui-model all passed (history while running, queued follow-up YOU row,
  RETRY status keeps running, Z collapse same kind, delete nearest down, V range +
  markers), chat-scene/footer/protocol-noise/parser/protocol all pass.
- SubQ Snap golden-bits pass (pre-compaction state file
  /tmp/golden_bits_20261218_0430.md): sufficient 0.998, contradictory 0.150,
  quality 3.27/4, next_focus continue 0.920 (confidence 0.89) -> continue shipping.
- New operator asks captured: follow-up swallowed (fixed above), V/V-line (fixed),
  thought slurp/frozen state (fixed heuristics; verify live), UI `▀` field-space
  slop open, sessions archiving TODO, ask_tool S0-S5 TODO, debug /continue on
  session substrate-1797560849269-0001.

## 2026-12-18 05:00 UTC — SubQ Savant stall override + operator prompt fixes committed
- GenericOpenAI: SubQ Savant transport stall timeout raised to >=300s (Savant can reason
  for minutes before first visible content chunk; encrypted reasoning not streamed).
  Prevents spurious 45s RETRY loops seen in session substrate-1797560849269-0001;
  UI footer still surfaces silence as stalled after its own threshold.
- Committed operator/session prompt fixes: ask_tool description result/channel contract;
  system/default context_discover intake + prose-question ban; harness prompt
  context_discover/ask_tool rows+tips; context_discover tool.yml WHEN/WHY/HOW/ANTI;
  web_search Brave failure fallthrough; artifact/json unknown-op hints; default
  agent manifest updates.
- Session substrate-1797560849269-0001 re-inspected: 115 records/state history 115,
  482 timeline rows; RETRY at history 112 was Savant 45s stream stall; context
  otherwise intact (pins 0/peeks 0). Pending: ask_tool S0-S5, /continue live check,
  field-space `▀` UI polish, sessions archive, VM pending.

## 2026-12-18 05:15 UTC — context_discover defaults/scoring fixes (operator review items 1,2,3,4,5,6)
- Default budget 30,000 tokens (`DEFAULT_BUDGET_TOKENS`); 0 still selects nothing;
  budget drops exposed. No more 80-file/~100k-token map by default.
- Co-location demoted to +0.12 tiebreak only when a real task-term match already
  exists; no threshold-crossing / MEDIUM pollution; pure siblings dropped.
- Default output/format is compact `list` pin order (agent); `tree` opt-in
  human view; manifest default `list`; JSON still carries structured fields.
- Added `min_priority` (default HIGH), `max_files`, and `exclude`/`pinned`/
  `exclude_paths` delta mode (path suffix/prefix tolerated for subdir roots);
  `excluded_files` reported. CLI + manifest schema + README updated.
- Tests: test_subq_discover 17/17 OK (added default budget/priority floor,
  max-files/exclusions/prefix/pinned alias, co-location no-pollution).
- Live narrow run on src/tools "ask_tool result contract and dispatch error paths"
  default HIGH: 6 HIGH files, ~5,727 tokens; delta excluding ask_tool.cpp +
  ask_protocol.hpp: 4 files, ~3,877 tokens.

## 2026-12-18 05:35 UTC — ask_tool S0-S3 remediation
- Schema truth (`manifests/built-in/tools/ask_tool/tool.yml`): `timeout_sec`
  default 120 documented; legacy aliases `timeout`, `question`, `prompt`,
  `default`, `options` declared; `title` optional default "Agent asks"
  (required removed); card `default` alias, `required`, `confirmWord`,
  number/select bounds declared; result/timeout/cancel semantics clarified.
- Protocol (`ask_protocol.hpp`): normalize fills/clamps `timeout_sec` (<=0/missing
  →120, timeout alias); canonical `askResult` terminal precedence + full shape;
  new `askFailure`.
- Dispatch (`agent_tool_dispatch.cpp`): handler exception, non-object handler
  result, headless non-TTY, stdin invalid JSON, missing handler all route through
  canonical `askResult/askFailure` (no missing `timed_out`, no duplicate success
  derivation); headless comment.
- Timeout UI: `AgentBridge::requestAsk` on timeout clears pending and publishes
  `AskDialogResult`; `DialogState.timed_out` added; ShellModel drops stale
  overlay, records error/timed_out, notices `ask timed-out`. `cardFromJson`
  accepts card-level `default`; parseDialogState timeout field.
- Tests: `test-ask-cards` 20/20 (normalize aliases/defaults/clamp, askResult
  shape/precedence, askFailure; stdin fallback); ui-model timeout overlay test
  passed (`timeout_sec=1`); chat-scene pass.

## 2026-12-18 05:50 UTC — operator steering: evals + failover ring + field spaces + manifest debug views
- Operator commands: start serious evals to expose issues/tickets, keep working
  proactively; switch to autonomous for 5h minimum (mission resumed, wall 1d8h
  left, turns 1500). Launched eval fleet (chat-live, protocol-harness,
  manifest-context, failover-reliability) non-blocking → /tmp/eval-*.md + tickets.
- Field compositing `▀` slop: inkcell Surface space overlay now writes a real
  `" "` cell with averaged/alpha-blended field-tinted bg instead of keeping ▀
  glyph; glyph overlays use same cell-bg model. Must rebuild/install and verify
  no `▀` in TUI spaces; commit inkcell.
- Failover ring implemented: `chooseNextEngineTier`/`canRotateEngineTier`
  (agent_run_helpers) + Agent fields primaryRevisitUsed_/altStickyPhase_;
  stream.cpp rotates primary→alt→primary revisit→alt sticky second phase→
  fallback; resets ring if fallback exhausted in autonomous; failover provider
  construction failure routes to autonomous continuation rather than stopping;
  primary revisit restores primary retry policy + temperature/maxTokens.
  completion-policy tests 97/97 (new test_failover_ring_rotation).
- Operator TODO added: full-fledged manifest debug views as cycleable pages in
  agent/chat view, starting with Agents (wrapper exposing all tools/decision
  model/imports/subagents/state/VCS/hot reload/introspection), plus overhaul
  plan for other manifest pages (current slop).
- Earlier in this window: context_discover 17/17 tests + live narrow/delta;
  ask_tool S0-S3 committed (4bfeb59), S4 harness example committed (91e54b7).

- Field compositing verification (05:55 UTC): first fix only converted overlay spaces over
  half-block cells; raw field still emitted ▀ across empty background (tmux capture 2808 ▀).
  Second fix: `field_raster.hpp` now emits real `" "` cells with averaged field color bg;
  inkcell Surface blends space/glyph overlays against flat-field space cells too. Rebuilt
  installed binary; isolated tmux capture: **0 occurrences of ▀** (clean spaces/copy).

## 2026-12-18 06:10 UTC — Agent debug page v1 + manifest views overhaul plan
- Added `docs/plans/MANIFEST_VIEWS_OVERHAUL.md`: shared ManifestDebugModel architecture,
  Agents-first debug view spec + next slices, slop diagnosis/target for
  Workflows/Tools/Relics/Feeds, slice plan A0/A1/W1/T1/R1/F1/C1, verification.
- Implemented A0: chat Ctrl-O now cycles 4 body views: stream → compact → alt
  inspector → **agent debug**. Agent debug page (built from live Agent/config/
  contextStatus/toolNames/subAgentNames/manifestPages) shows identity,
  runtime/autonomy, provider failover ring, context/economy, tools/imports,
  manifest/prompts/sandbox, cycle pages; footer tags; settings enum and help
  updated. Chat-scene test verifies 4-cycle + renders AGENT DEBUG (all pass).

## 2026-12-18 06:35 UTC — eval tickets triage + fixes
Resumed autonomous mission (wall 1d8h left). Launched 4 eval agents; 3 returned:
`/tmp/eval-failover.md`, `/tmp/eval-manifest-context.md`, `/tmp/eval-protocol.md`
(eval-chat-live still running). Triage + fixes:
- **EVAL-FAILOVER-001/002/005 fixed** in `stream.cpp` failover branch: unconstructable
  tier is skipped locally (`altBroken/fbBroken/primaryBroken`) until a usable ring
  tier is found; ring never wedges on dead config. Tier sampling is now tier-owned
  (captures freshly-created provider defaults; omitted tier temp/max_tokens no
  longer inherit primary via setProvider). Autonomous terminal-fail resets ring
  for any non-primary/dead-end tier with FAILOVER_RING_RESET harness event.
  EVAL-FAILOVER-003 comment clarifies decideTransportCatch `hasFallback` =
  "next-tier rotation available"; EVAL-FAILOVER-004 integration e2e still TODO.
- **EVAL-MANIFEST-001 / EVAL-PROTO-003 fixed**: ask_tool TTY stdin fallback now
  polls/reads with `timeout_sec` deadline (default 120s; buffered cin rdbuf
  compatible; Enter empty accepts default), returns canonical timed_out shape;
  no infinite getline block.
- **EVAL-MANIFEST-002 fixed (gate)**: ask_tool dispatch moved after sandbox
  validation + manifest opt-in gate (empty-tools embedded/scripted agents exempt).
- **EVAL-MANIFEST-003/004 fixed**: context_discover excludes directory prefixes
  (`path.startswith(ex+"/")`) + test; removed duplicate `path`/`format` keys in
  tool.yml delta example. Tests 17/17.
- **EVAL-PROTO-001 fixed**: duplicate action id with non-real prior result no
  longer auto-remaps/re-executes (side-effect safety). Preflight-rejected
  records (`preflight_rejected:true`: hollow body/empty agent/invalid JSON/
  depends_on mode) may be retried with same id (nothing executed); executed
  failures require a fresh id. Parser 31/31, completion-policy 97/97, ask 20/20.
  README ask_tool rewritten to current contract.
- Accepted by design: missing-name inference leniency (EVAL-PROTO-002 operator
  requested optional-metadata leniency; still note side-effect guess risk),
  autonomous no-stoppage runaway (EVAL-PROTO-004; budgets watchdog),
  post-exec final validation (EVAL-PROTO-005), no input_schema prevalidation
  (EVAL-PROTO-006), salvage heuristics (007), compaction policy (008).

## 2026-12-18 07:00 UTC — sessions archiving shipped
- SessionManager archive/restore/isArchived/listArchived: moves session JSON +
  state checkpoint into `<data>/archive/{sessions,state}` with `.bak-<epoch>`
  safety for pre-existing archive entries; restore refuses to overwrite an
  active copy; archived sessions loadable for export.
- Sessions page: `v` toggles active/archived view; `V` two-step confirms archive
  of selected session (restorable, not deleted); `V` in archived view restores;
  archived rows hidden from default active list; live running session refuses;
  active idle archive clears live state; armed session discard; help registry
  updated. test-session 5/5 (archive/restore roundtrip incl state).
- TODO stale yank session ref marked done (already implemented `y`).
- EVAL-CHAT-004 fixed: Z collapse-all now snapshots block op (u undoes); flash
  mentions undo; ui-model test passes. Eval ticket consolidation written
  `docs/notes/EVAL_TICKETS_20261218.md` (all 4 reports, statuses). Round-2 eval fleet
  launching for pages/debug, sessions/CLI, server/sandbox while continuing.

- Failover integration test added (`setFailoverProviderFactory` seam; FailingProvider +
  ScriptedProvider mapping): verifies ring order alt → primary revisit → sticky alt →
  fallback, fallback success, and broken alt tier skipped to fallback. Caught real bug:
  setProvider mutates config_.provider/model, so primary revisit was targeting the alt
  provider; fixed with saved fallbackSavedProviderName_/Model_. completion-policy 101/101.

## 2026-12-18 08:00 UTC — round-2 eval (streaming/render) triage
- EVAL2-STREAM-001 fixed: Classic streaming mode now truly snapshot-only for
  partial ACTION/RESULT rows (event_reducer checks TurnState.classicStream set
  from ShellModel.streamingMode in shell_events); progressive mode keeps live
  partial action/result. Added `test_classic_vs_progressive_streaming` (classic
  suppresses partial action/result until closed; progressive shows both live).
- EVAL2-STREAM-003 fixed: `sameProtocolEvent` no longer assumes same-size
  large thought/response/action/result payloads are equal — full compare on
  same-size rewrites; tests cover same-size action/thought mutation dirty.
- EVAL2-STREAM-002 partial badges already present in projection (`· streaming`,
  `· live`) per code; verified existing progressive tests. STREAM-004 stall
  code verified by footer tests; retry footer explicit state remains backlog.
- ask_tool stdin timeout regression test added via open pipe fd0 + timeout_sec=1;
  test-ask-cards now 22/22.

## 2026-12-18 08:40 UTC — round-2 pages/debug eval triage
- EVAL2-PAGES-001 P0 fixed: chat_view.hpp includes markdown_spans.hpp; `test-ui-view`
  compiles and passes.
- EVAL2-PAGES-002 fixed: Agent debug lines use explicit scalar formatting (jval)
  instead of Json::toStyledString() (no embedded newlines).
- EVAL2-PAGES-003 fixed: Agent debug page scroll state (ShellModel.agentDebugScroll/
  agentDebugMaxScroll), j/k/PgUp/PgDn/g/G when debug page focused; draw windows lines
  with [start–end/total] header + position/scroll hint; writeback clamps.
- EVAL2-PAGES-004/005 fixed: duplicate Ctrl-O `chat.view` help entry removed;
  stale app_assembly Ctrl-O truncate comment fixed; debug page self-hint removed.
- EVAL2-PAGES-011 fixed: chat_body_views handles TimelineKind::Ledger.
- EVAL2-PAGES-012 fixed: block_reader line-number buffer 8→16 (format warning).
- Ask chainTitle legacy alias fixed in normalizeAskParams (parseDialogState title
  fallback now works; ask overlay chain-title test passes).
- Updated stale ui_view tests to current prefix/block/header/help/prompt design;
  test-ui-view all pass (was 14 stale failures after compile unblocked). All current
  suites: ui-view/ui-model/chat-scene/ask-cards 22/22.
- Remaining from pages eval: Feeds dedicated hub page (currently manifest kind facet
  + FeedScene active route; F1 in overhaul plan), legend visibility/help polish
  (sectionHead intentionally suppresses static legends; keys live in ? help sheet,
  updated Sessions help with v/V archive), Workflows/Sessions richer chrome.
- Sessions page header now shows dim key hint row (j/k/Enter/n/r/i/f/V archive/v
  archived/d/y/search/? help) and ARCHIVED VIEW status; agent debug view test
  added (position header, scroll clamp writeback, window bottom).

## 2026-12-18 09:00 UTC — server CORS wildcard guard + sandbox audit truth refresh
- EVAL2-SERVER-001 fixed: CORS wildcard `*` ignored unless explicit
  `LEVIATHAN_CORS_ALLOW_WILDCARD=1/true/yes`; setup logs warning; originAllowed
  requires explicit origin otherwise. server_security_smoke env now includes `*`
  and evil origin still 403; smoke PASS, install OK.
- EVAL2-SERVER-002 checked: serve pre-check already returns 1 before banner for
  non-loopback without token; no change needed.
- docs/audits/SANDBOX_AUDIT.md status refreshed: docker row/S11/S19 updated to current
  hardened flags + temp cleanup + residuals; added post-round2 status refresh
  block listing open policy-jsoncpp/process-confinement/script-tools/TOCTOU/
  readonly/network/server streaming/WS cancel/OpenAI id/TLS items.

## 2026-12-18 09:30 UTC — round-2 sessions/CLI eval fixes
- EVAL2-SESSION-001 fixed: sortedSessions(fallbackAll) for -c/-r/picker uses all
  stored sessions (with notice) when project-scoped list empty.
- EVAL2-SESSION-002 fixed: --no-session + -c/-r/--session/--fork errors clearly.
- EVAL2-SESSION-004 fixed: explicit --session missing id errors instead of fresh.
- EVAL2-SESSION-003 fixed: SessionManager save/remove/rename/archive/restore take
  cross-process flock `<baseDir>/.lock` alongside recursive mutex.
- EVAL2-SESSION-006 fixed: export/import faithful metadata+records+feeds+
  rendered_history+ui_timeline (messages retained).
- EVAL2-SESSION-007 fixed: compactions `"address"` parser tolerates whitespace;
  fallback base `<dataRoot>/compact`.
- EVAL2-SESSION-008 fixed: CLI `sessions archive|restore|archived` subcommands.
- Verified isolated: -c from /tmp fallback notice+resume banner; missing session
  error; no-session conflict error; archive/list archived/restore roundtrip; export
  JSON includes metadata/ui_timeline/records/feeds. Installed.
- EVAL_TICKETS_20261218.md appended full round-2 ticket ledger.

## 2026-12-18 10:00 UTC — sandbox policy jsoncpp + generic script-tool gating
- policy.hpp: includes jsoncpp; parseJsonObject used for jsonStringField/
  jsonBoolField/extractArgvProgram/replaceJsonStringField; malformed params JSON
  fails closed in validate() when sandbox enabled.
- Generic gate for unknown/script/manifest tools validates path-like keys
  (path/file/source/src/dest/destination/target/root/cwd/dir/output) against
  allowed paths + URL-like keys against allowedHosts; non-string path rejects.
  Meta self-gated tools skipped; context_unpin exempt (unpin no disk).
- test-sandbox-context 8/8 (added jsoncpp styled JSON/malformed fail-closed/
  unknown-tool path/URL/non-string path); completion-policy 101/101; manifest
  semantics 16/16. Audit/tickets updated; install.

## 2026-12-18 10:20 UTC — context_discover made consumer-agnostic
- Operator nitpick: discovery tool isn't pin-only; keep reusable/agnostic.
- Tool summary/description/README/comments reframed as SubQ Snap / heuristic
  task→context discovery and budget-aware selection; pinning is one consumer.
- Output now includes generic `selected_set` + `selection` aliases alongside
  `files`/`ordered`; `pin_set`/`pin_tree` retained as legacy aliases. Renderers
  renamed CONTEXT MAP / SELECTION ORDER / Selection order/Total selection
  estimate; docs/README updated. Tests 17/17; live list works.

## 2026-12-18 10:45 UTC — chat page polish plan + C0 cleanups
- Operator screenshot nitpick: action header duplicated truncated command preview
  + body; truncation footer said cryptic `za or /truncate`; collapsed hint said
  `za to expand`; info-dump/slop. Wrote docs/plans/CHAT_PAGE_POLISH.md (diagnosis,
  pillars, slices C0-C6, verification). C0 applied: removed actionBodyMetaChips
  header preview duplication; `z to expand`; truncation hint `… N more lines ·
  NB · /truncate toggles`. ui-model + ui-view tests pass.
- TODO captures chat polish slices + context_discover agnostic done.

## 2026-12-18 11:05 UTC — operator new asks (palette customization + ambitious Alt view)
- Operator: command palette (Ctrl-P) visually good enough; overhaul = customization
  settings/options in Settings (density, rows, descriptions, fuzzy/prefix, recents,
  animation, favorites/pinning, etc.). Alt chat view (Ctrl-O bodyMode 2) needs an
  ambitious, impressive, fully finalized redesign. Added both to TODO and notes;
  work in progress alongside chat polish plan.

## 2026-12-18 11:45 UTC — Palette customization + Alt view Session Observatory shipped
- Command palette: new Settings·PALETTE section (11 persisted ui.json prefs):
  width/height pct, max visible rows, comfortable/compact density, fuzzy/prefix/
  substring match, group headers, key hints, descriptions, detail strip, history
  hint, open animation instant toggle. drawCmdPalette/refilter read uiPrefShadow
  live; includes input/key for standalone compile. ui-view test covers keys-off
  descriptions, group hide, Prefix rejects fuzzy subsequence / Fuzzy accepts.
- Alt chat view (Ctrl-O mode 2) redesigned as Session Observatory: wide 3-zone
  (BLOCKS timeline 2-line rows with kind rails/colors/snippets/live badges/
  scrollbar, INSPECTOR rich selected block, SESSION TELEMETRY with context
  gauge/live/iter/cost/count chips/tool activity bars), medium 2-zone compact
  telemetry, narrow stacked inspector. Inspector always shows tool INPUT (for
  selected Action OR Result linked by action id) + OUTPUT, metadata chips,
  pending/streaming, hints. ui-view tests pass (zones, linked INPUT/OUTPUT,
  telemetry, narrow). tmux capture opted 0 field ▀ (palette decorative accent
  intentionally uses top stripe).
- Built/installed; ui-view/ui-model/chat-scene all pass.

## 2026-12-18 12:10 UTC — palette extras + server OpenAI id + key docs
- Palette additions: Match Highlight toggle, Case Sensitive matching toggle, Backdrop
  enum (Plasma/Dark/Minimal); persisted ui.json; Settings·PALETTE rows; ui-view
  tests for case-sensitive Toggle/toggle (isolated items), Dark/Minimal backdrop.
  Caveat: test suite prints an include-chain note from cmd_palette.hpp:24
  (ui_prefs include) but compiles/passes.
- Server OpenAI-compat chatcmpl id now unique per request (`chatcmpl-lev-<ms>-<seq>`)
  instead of constant.
- docs/TUI_KEYBINDS updated with palette customization options + Alt Session
  Observatory behavior. Existing docs updated.

## 2026-12-18 12:35 UTC — Alt inspector scrollable + palette extras
- Alt view Inspector now builds scrollable content (INPUT/OUTPUT/detail) with
  PageUp/PageDown when composer unfocused (step 8), clamped max + writeback,
  header fixed, footer hint shows `PgUp/PgDn scroll [x/max]`; long outputs show
  deeper lines. ui-view + chat-scene tests pass.
- Palette added Match Highlight, Case Sensitive, Backdrop (Plasma/Dark/Minimal)
  settings persisted to ui.json; Settings·PALETTE rows; ui-view tests pass.
- Server OpenAI chatcmpl id unique; server_security_smoke PASS; docs/TUI_KEYBINDS
  updated. Build/install done.

## 2026-12-18 13:05 UTC — all-tests green + palette default category
- Full `make all-tests` suite PASS (ui-smoke, chat-scene, ui-model, session-controller,
  session, parser, protocol, context, policy, sandbox etc).
- Palette extra: Default Category filter (All/NAV/ACTION/CHAT/PROMPT/SLASH/SYSTEM)
  persisted ui.json + Settings·PALETTE; refilter scopes empty-query source through
  group; test verifies NAV shows only NAV command. Docs updated.

## 2026-12-18 13:35 UTC — ask_tool S5 tests + chat truncation hint
- ask_tool remediation complete S0-S5: added ui-model tests for multi_choice
  min/max, ranker ordering, key_value parsing, optional empty accepted + counted
  as answered key, required empty rejected, secret capture; all pass (22/22
  helper tests unchanged). TODO ask item marked DONE.
- Chat C2 hint clarified: truncated body footers now say `… N more lines ·
  NB · Enter reader / /truncate` (removes ambiguous shorthand); ui-model pass.

## 2026-12-18 14:05 UTC — overlooked page discoverability strips
- Manifests/Tools/Relics pages now render compact action strip on free row
  under title (select/open/export/import/archive/all/help; Relics adds live
  health counts `N up / N down` from relicHealth cache). Workflows page gets
  action strip + richer empty state (`Add manifests/workflows/... then R reload`).
  Help sheet remains authoritative; no static legend overlay. Build/install/tests.

## 2026-12-18 14:45 UTC — real-time SSE streaming (SERVER-005 fixed)
- server.cpp: SseStream queue (mutex/cv, 4MB queued cap, 8MB response cap,
  abort/finish) + installSseProvider using httplib chunked content provider;
  doPrompt SSE and /v1/chat/completions stream now run Agent.prompt on detached
  worker pushing tokens immediately, resource releaser aborts + requestStop on
  disconnect, busy reset by worker (ephemeral converted shared_ptr for stream;
  session shared_ptr captured). No whole-response res.body buffering.
- Verified with local mock OpenAI SSE on 11434 + leviathan-server 18201:
  POST /v1/chat/completions stream=true → HTTP chunked 200, 8 token events
  arriving ~0.35s apart over 2.14s, full response assembled, PASS. Installed.

## 2026-12-18 15:15 UTC — WS disconnect cancellation (SERVER-006 fixed) + e2e test
- Agent::requestStop now aborts active provider generation (`abortGeneration`) so
  operator stop / WS disconnect immediately cancels in-flight curl/SSE instead of
  waiting for upstream stream end.
- WebSocket /ws/v1: WsTurnTracker (active sid→Agent + disconnected flag) marks
  turns; on socket close handler sets disconnected, calls requestStop for active
  agents, clears queued prompts for socket-driven sessions; worker aborts before
  next prompt and resets busy/wsRunning. Worker no-agent early return also resets
  busy.
- Verified local mock OpenAI streaming (120 chunks/12s) + WebSocket client:
  received token event, closed WS, GET session busy=false in 0.0s → PASS.
  Mock SSE real-time test also PASS; full `make all-tests` PASS. Installed.

## 2026-12-18 16:00 UTC — dedicated Feeds hub page (overlooked manifest page)
- Added DashboardSection::Feeds (9-slot pill: Manifests·Tools·Relics·Feeds·Home·
  Sessions·Workflows·Evals·Settings; Home center slot 4). `f` jumps Feeds from
  non-context pages (Sessions=fork, Evals=filter, Manifests=facet retained);
  facet forces manifestFilter=feed; Enter opens FeedScene; export/import/archive/
  tree/all keys wired; drawFeeds reuses manifest browser with Feeds action strip
  + dedicated empty state; sectionName/help registry/palette nav entry/README
  hub list; ui-model tests updated to 9-slot order. Feeds kind now has a real
  dedicated hub page (was only kind facet + active-agent ring). Full all-tests PASS.

## 2026-12-18 17:10 UTC — Alt view block-kind filters + filtered navigation
- Alt Observatory: `f` cycles block filter (all/you/thought/action/result/reply/
  status); BLOCKS header shows `filter <kind> (n/m)`; j/k moves only within
  filtered blocks; inspector/timeline use filtered selection; empty filter
  falls back to all to avoid void. Tests ui-view filter action/result + INPUT;
  all pass. Build/install.

## 2026-12-18 18:00 UTC — footer retry/failover truth row
- Footer statusHint now treats RETRY/ALT/PRIMARY/FALLBACK/TIMEOUT/CANCEL/403 as
  live truth status: agent_scene keeps the status hint (doesn't hide behind stale
  result) and chat_footer displays it; retry attempt/backoff and failover ring
  transitions are visible in the footer strip. chat-scene/footer pass.

## 2026-12-18 11:55 UTC — Process-mode OS confinement via bubblewrap
- New `src/sandbox/bwrap.hpp`: `bwrapUsable()` probe (cached), `wrapExecParams()`
  for validated exec calls under `sandbox.mode: process` + `allowBwrap` policy.
- Namespace layout: ro-bind `/ /`, fresh `/dev` + private `/tmp` FIRST, rw (or
  ro when sandbox.readonly) workspace/allowed_paths/binds, `--unshare-pid`,
  `--die-with-parent`, `--unshare-net` when network=none. Command-string and
  argv forms both wrapped; validation/whitelist + path rewrite still run first.
  Falls back policy-only if bwrap/user namespaces unavailable (never breaks).
- `SandboxPolicy.allowBwrap` set for process mode in makePolicyFromConfig.
  Tests added to sandbox-context-test (9/9): workspace writes persist, outside
  root writes blocked (ro root), private /tmp writable, unshare-net flag, argv
  form; full `make all-tests` PASS. Installed.

## 2026-12-18 14:05 UTC — Shared Manifest Debug overlay (hub pages)
- New `src/ui/model/manifest_debug_model.hpp`: read-only ManifestDebugInfo built
  from ManifestEntry + YAML parse + module tree + ownership children + local
  .manifest-vcs counts; validation checks (file readable/nonempty/YAML/kind/name/
  input_schema/kind-specific fields) with errors/warnings; sections IDENTITY,
  VALIDATION, MODULE, DETAILS, OWNERSHIP/IMPORTS, LOCAL VCS, ACTIONS.
- Hub manifest pages (Manifests/Tools/Relics/Feeds/Workflows): uppercase `I`
  opens full-page debug overlay; j/k/PgUp/PgDn/g/G scroll, y copies full report,
  r rebuilds, Esc/q/I closes; footer position `[scroll/max]`; no side effects in
  draw; section help + action strips updated.
- Tests ui-model (7 debug model assertions) pass; test-chat-scene passes.

## 2026-12-18 15:10 UTC — Git graph overlay v1
- New `src/ui/model/git_graph_model.hpp` builds a bounded read-only repo report
  via local git CLI: working tree branch/changes, HEAD, local branches with
  upstream tracking, recent graph (--all --decorate -n 60), stashes, remotes.
- Hub overlay: `Ctrl-G` or palette "Git Graph" (`nav.git`); scroll
  j/k/PgUp/PgDn/g/G, r refresh, y copy report, Esc/q/Ctrl-G close; colored
  sections/status, position `[scroll/max]`. Tests in ui-model pass.

## 2026-12-18 15:45 UTC — Sub-agent control ops (status / steer / cancel / kill)
- `type="agent"` ops expanded: `status` (inspect + busy/state/provider/model/
  pending_steer), `steer` (queue text on child via queueSteer; injected next
  safe boundary), `cancel`/`stop` (cooperative child requestStop(Operator)),
  `kill` (cancel + drop pending steer; history retained). Control/inspect ops
  no longer take the per-child run mutex (previously inspect/cancel could block
  behind a running child). `fleetStatus()` rows add state/busy, pending_steer,
  and last protocol event (action/result/status/thought).
- harness/default.md documents ops; delegate tests 8/8 (status/steer/cancel
  without model call); full build OK.

## 2026-12-18 16:30 UTC — Claude (Anthropic OAuth/subscription) + Gemini AI Studio providers
- New provider presets in generic OpenAI layer + factory/CLI:
  - `anthropic` / aliases `claude`, `claude-code`: base https://api.anthropic.com,
    /v1/messages, Anthropic Messages request/stream parser (text_delta,
    thinking_delta with SOH prefix, message_start/delta usage, message_stop,
    stop_reason mapping, cache read/write usage). Credentials: ANTHROPIC_API_KEY
    or ANTHROPIC_AUTH_TOKEN env, else pi `~/.pi/agent/auth.json` anthropic.access
    (OAuth sk-ant-oat → Bearer + `anthropic-beta: claude-code-20250219,oauth-2025-04-20`;
    plain key → x-api-key), else secrets.zsh. Default model claude-sonnet-5-5.
    Live smoke: pi OAuth token returned HTTP 200 on claude-haiku-4-5 (verified).
  - `gemini` / aliases `google`, `google-gemini`: AI Studio OpenAI-compatible
    endpoint https://generativelanguage.googleapis.com/v1beta/openai/chat/completions
    using GEMINI_API_KEY (env → secrets.zsh fallback), reasoning_effort/top_k
    omitted for compat, default model gemini-3.5-flash, max_tokens 65536.
    Live check: current GEMINI_API_KEY project returns HTTP 403 "Consumer
    projects/443444087920 has been suspended" — provider code is ready, key/
    project must be replaced/unsuspended on AI Studio.
- `list --providers` updated; CLI provider-token recognition adds gemini/claude;
  light web searches should use `antigravity -p` (operator note).

## 2026-12-18 16:40 UTC — Server snapshot surface (REST + WS)
- REST `GET /api/v1/sessions/:id/snapshot` + WS `{"type":"snapshot","session":id}`
  return session state: busy/ws_running, queue_depth/queue_turns, ws seq/log tail,
  provider/model, name, tokens, cost_usd, history count. GET session now also
  includes ws_running/queue_depth/seq/tokens/cost_usd/history. Smoke test with
  live server PASS (REST + WS frames).

## 2026-12-18 17:00 UTC — CLI list kind filter
- `leviathan list --kind <kind>` (ScopeList flag, sets --manifests mode) filters
  the manifest table by kind (workflow/relic/feed/prompt/skill/...); discovery
  and origin/path output unchanged; empty filtered message names the kind.
  Live: `list --kind workflow` lists all workflow manifests; build/install OK.


## 2026-12-18 17:45 UTC — Demo 3 contradiction sweep (live Savant)
- Added clean-room corpus builder + live/mock runner under `evals/demo3/`:
  26 synthetic documents with 12 planted cross-document contradiction pairs and
  3 planted singleton claims, all sent in one SubQ Savant request.
- Live result: 12/12 pairs found with exact quotes + doc ids; recall 1.0,
  reported contradictions 12 (precision 1.0), singletons 3/3 planted, 50.8s.
  Artifacts `demo/DEMO3_CONTRADICTION.{md,json}`; docs/DEMOS updated.

## 2026-12-18 18:10 UTC — Demo 2 live forensic evidence + headless session persistence fix
- Fixed `src/ui/app/headless_turn.hpp`: headless/`--ephemeral` with a named
  session previously passed `ephemeral=true` to Agent::prompt, saving only
  session metadata (0 turns). Now only empty sessionId (--no-session) skips
  disk; named headless sessions persist turns (verified 10-turn session).
- Live Demo 2: `evals/contextmax-agent/agent.yml` (trim/compaction disabled,
  SubQ Savant 4M) executed fixture task (tree, 3 reads, write report.md, verify
  read) = 10 turns; forensic follow-up on same session recovered exact error
  line, retry strategy, pressure limit, config values, ordered actions, first
  report line — 5/5 PASS. Artifacts demo/DEMO2_UNCOMPACTED.md/.json; docs/DEMOS updated.


## 2026-12-18 18:45 UTC — Demo 4 live Snap decision capture
- Ran `context_discover --live` against `src/ui` for manifest-debug task:
  subq-snap-1.3 mode live, no fallback; selected 2 HIGH files with Snap
  probabilities .9716 (`model/manifest_debug_model.hpp`) and .9034
  (`scenes/main_scene.hpp`), ~8.8k tokens. Artifacts demo/DEMO4_SNAP.md/.json.
- Honest boundary documented: this proves the context_discover Snap decision
  layer; core-loop turn/loop gate hooks are still pending.

## 2026-12-18 19:00 UTC — Manifest detail inspector parity
- Selected manifest detail card now shows tags, owned-child count, and an explicit
  inspect/debug action line (`I debug · validation/module/VCS` + per-kind Enter
  target), aligning card actions with the debug overlay. Build/install OK.

## 2026-12-18 19:15 UTC — Manifest cards extra metadata
- Tool/Feed/Relic/Workflow detail cards now render catalog extraMeta rows and a
  first description line (deduped tool path so description appears once), in
  addition to tags/owned count/debug action parity. Build/install OK; chat-scene pass.

## 2026-12-18 19:30 UTC — Per-type manifest rows status
- Manifest rows now carry kind-specific inline status: tool runtime + selected
  `↵ open`; feed runtime/entrypoint + `↵ open`; relic health dot (●/✗/○) +
  endpoint count + `↵ open` (workflows retain page/live dot; agents launch).
  chat-scene tests pass; installed.

## 2026-12-18 19:45 UTC — /git slash command + chat palette Git Graph
- Chat `/git` opens the read-only Git Graph overlay (same data/scroll/yank as
  hub Ctrl-G); added to slash command catalog/autocomplete/help; palette
  "Git Graph" action routes from chat to hub overlay. Build/install OK;
  chat-scene pass.

## 2026-12-18 20:00 UTC — Agent debug page protocol trace
- Ctrl-O agent debug page now includes RECENT EVENTS: last 10 protocol
  events (action type/name/id, result ok/ERR/tool/id, thought/status/response)
  with omitted count; exposes runtime execution/parsing trace live. Build/
  install OK; chat-scene pass.

## 2026-12-18 20:15 UTC — Ask refs block operator
- `A` (uppercase) on chat timeline stages selected blocks as stable
  block/action/ctx references into `/ask` (mirrors `Y` yank refs; `a` stages
  block text). Help entries + selection notice updated. Build/install OK;
  chat-scene pass.
- Started cmus-reinvent benchmark process in background (`cmus-reinvent-bench`)
  using contextmax-eval manifest; log /tmp/cmus-reinvent-bench.log.

## 2026-12-18 20:30 UTC — CLI golden refresh + QA CLI PASS
- Re-blessed scripts/qa_cli_golden (help-general/help-list/version) after
  provider additions (anthropic/claude/gemini/google/subq in help) and CLI
  command additions; `scripts/qa_cli.sh` now PASS (goldens + provider drift +
  registry flag documentation all green).

## 2026-12-18 20:45 UTC — Manifest debug from dedicated pages
- New `src/ui/scenes/manifest_debug_action.hpp`: openManifestDebugForPath builds
  the shared ManifestDebugInfo for the active tool/relic/feed/workflow file and
  opens the hub debug overlay (`requestRoute(Main)`); synthetic entry fallback
  when not in cache.
- `I` on Tool/Relic/Feed/Workflow detail pages opens this debug view; per-scene
  help registries updated. Build/install OK; chat-scene pass.

## 2026-12-18 21:00 UTC — Ring backspace navigation (kind list → chat)
- On Tool/Relic/Feed/Workflow kind lists in the Ctrl-J/K page ring, Backspace
  now returns to the Chat page instead of the hub (Esc/m still go to hub).
  Combined with detail Backspace → kind list, the ring supports
  Chat → kind list → detail → Backspace → kind list → Backspace → Chat.
  Build/install OK; chat-scene pass.


## 2026-12-18 21:20 UTC — cmus-reinvent bench completed (149 turns)
- Background run (session leviathan-1797605546947, 149 turns, ~22m42s)
  completed exit 0. Product at tmp/cmus-inkcell: ~1,775 LOC C++17, warning-free
  build, 8 views, mpv IPC backend + fake backend, persistence round-trip,
  deterministic snapshot sha256 526d556e…, selftest 16/16 PASS.
- Found/fixed during maintainer pass: extension-less import crash (blocker),
  quit-state loss via engine-intercepted app.quit, mpv IPC blocking read in draw
  path. Notes copied to demo/BENCH_CMUS_NOTES.md, report demo/BENCH_CMUS.md;
  TODO updated. Eval4 audit subagent timed out; bench itself surfaced harness
  observations in notes.

## 2026-12-18 21:35 UTC — Bench-reported timeout leak fixed (process group SIGKILL)
- cmus bench reported a timed-out `make -j8` kept running minutes later.
  Root cause: process::run sent SIGTERM to `-pid`, waited 100ms, and only sent
  SIGKILL when the leader was still alive; if the shell exited on SIGTERM but
  grandchildren (make/g++) survived, the group was never SIGKILLed.
- Now always SIGKILLs the process group after the TERM grace window, then
  bounded-reaps the leader; new sandbox-context test spawns a grandchild
  (`sleep 30 & echo $! ...; wait`) with 250ms timeout and verifies the grandchild
  is dead (ESRCH). sandbox-context 10/10; installed.


## 2026-12-18 21:45 UTC — Bench follow-up: eval manifest background tools
- cmus bench harness critique: background exec note suggested exec_output but
  contextmax-eval manifest did not import it. Added exec_output/exec_kill/
  exec_sessions to evals/contextmax-agent/agent.yml imports so background builds
  can be polled/controlled in eval runs.

## 2026-12-18 22:00 UTC — Parser self-closing whitespace + hint
- Bench friction: attribute-only action reported unterminated. Parser now
  detects self-closing `/>` even with trailing whitespace before `>`
  (`<action ... / >`) and attributes the opening tag correctly; unterminated
  hint now says use `<action .../>` for attribute-only. Parser 32/32; installed.

## 2026-12-18 22:15 UTC — Sandbox read-only fail-closed mutators
- Read-only sandbox now blocks apply_patch/patch and all known fs mutators
  (append/delete/remove/mkdir/rmdir/move/copy/edit/write/create/rename/delete)
  plus manifest_self/reload/vcs mutating actions (list/read/validate/show/log/
  status/diff still allowed). fs_read/list/grep remain allowed. New
  sandbox-context test 11/11; installed; EVAL2-SANDBOX-002 updated.

## 2026-12-18 22:45 UTC — Sessions tree overlay (interactive lineage)
- New src/ui/model/session_tree_model.hpp builds fork/subagent lineage tree
  (forked_from + subagent parentId, sorted siblings, └─/├─ connectors, active ●).
- Hub Sessions page: `t` opens scrollable/selectable tree overlay; j/k select,
  g/G ends, Enter resumes selected session (if visible in list; flash otherwise),
  y yanks session id, r refresh, Esc/q/t close; footer position + flash.
  sessionTree* fields in ShellModel; drawSessionTree in hub_draw; section help
  updated (t replaced legacy retitle; rename remains r). chat-scene pass;
  build/install OK.

## 2026-12-18 23:00 UTC — Pre-compaction golden state (HEAD 8b38da6)
- Last merge PR #2 (`41ba9a0`) reviewed: docs-only (BRAINSTORM/HARNESS_AUDIT/
  CONTINUE_PROMPT, 510 lines, no code); TUI audit explicitly source-read only.
  Fixed audit-flagged stale TUI_KEYBINDS Ctrl-O wording (`8b38da6`).
- Shipped since prior notes: Sessions interactive lineage tree (`08fee80`, `t`),
  bwrap process confinement, readonly fail-closed mutators, parser self-closing
  whitespace, process-group SIGKILL timeout fix, subagent control ops
  (status/steer/cancel/kill), Anthropic live + Gemini ready providers, server
  snapshot REST+WS, manifest debug overlays/actions/rows, Feeds hub page, git
  graph + `/git`, palette, alt filters, Demo 2/3/4 live evidence, cmus bench
  (149 turns, selftest 16/16), QA CLI goldens PASS, headless named-session fix.
- Uncommitted operator WIP untouched: manifests/agents/default/agent.yml,
  manifests/tools/tree/tool.yml, manifests/agents/default/_session/, *.bak,
  .leviathan/, manifests/agents/default/tools/browser/, tmp/ (bench product).
- Pending: operator picks brainstorm/audit direction; competition video/X/form
  operator-gated; chat UI/color polish, branch/lineage deeper actions, remaining
  server/multi-node, plan-only idle screen, git graph optional canvas integration.
