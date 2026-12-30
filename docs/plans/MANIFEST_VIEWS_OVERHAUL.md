# Manifest Views Overhaul — Agents first, debug views inside the chat cycle

Status: design + v1 implemented for Agents (2026-12-18, operator request 05:40).
Scope: manifest pages (Workflows, Tools, Relics, Feeds) and their full-fledged
debug views. First-class rule: **every manifest gets a debug view inside the
active agent's page ring**, starting with the Agent debug page in the chat body
(Ctrl-O cycles stream → compact → alt → **agent debug**).

## Principles

- **Graphite dark, fluid, minimal.** No enum walls, no card grids as the only
  interface, no duplicate data panels. Each view has one primary job and a
  compact secondary inspector.
- **Shared chrome, truthful state.** Topbar/pills/help from one registry; every
  view's `?` help names only the keys that actually work there (per-scene help
  registry; no global key soup).
- **Debug is part of the manifest, not an afterthought.** A manifest debug
  view exposes: source path/validity, imports/capabilities, live runtime state,
  execution/decision trace, version/VCS, and safe actions (reload, validate,
  export, archive/restore, checkpoint/diff). Read-only by default.
- **No raw dumps as UI.** Long lists are windowed/scrollable with position,
  filters, and counts; no 200-row walls. Every line answers a question a
  maintainer/operator is actually asking.
- **One data contract.** `ManifestDebugModel` built once per frame (or on
  change) from live manifests/runtime, rendered by pure functions; testable in
  ui-model/ui-view tests; no side effects in draw.

## Agents — first debug page (v1 shipped in `Ctrl-O` cycle)

Where: chat page body (`chatBodyMode == 3`), cycleable with Ctrl-O; same page
ring Ctrl-J/K continues to traverse Agent/Workflows/Tools/Relics/Feeds.

v1 sections (built from live Agent/config/contextStatus/manifestPages):
- **IDENTITY**: name, scope/current child, provider/model, require_thought,
  thinking_level, temperature, max_tokens, action_timeout.
- **RUNTIME / AUTONOMY**: runtime mode, completion policy, running/idle,
  iteration live/last vs cap, stall timeout, max_cost_usd, session id, cost,
  total tokens.
- **PROVIDER FAILOVER RING**: primary + retries, alt, fallback, ring order
  (primary → alt → primary revisit → sticky alt → fallback).
- **CONTEXT / ECONOMY**: window, prompt estimate, used %, history/cap, tail cap,
  pins, peeks, protocol events, trim/compaction flags, profile, compact arm.
- **TOOLS / IMPORTS**: active tool names, subagents.
- **MANIFEST / PROMPTS**: manifest path, harness/system/persona paths, sandbox
  mode/image, cycleable page ring.
- **Footer hint**: Ctrl-O cycles views; overflow line reports remaining lines.

Next slices for Agents:
1. Scrolling/windowing inside debug page (j/k or PgUp/PgDn) + per-section
   collapse/filter; never clip important state silently.
2. Decision-model usage/route trace (which model/provider/decision calls fired
   this session, last decisions, token/cost attribution, retry/failover history
   timeline). Pull from Agent/provider stats and decision ledger, not prose.
3. Manifest/VCS panel: validation result, imports tree (ownership), git status
   for manifest module, manifest_vcs entries/snapshots, hot-reload history.
4. Actions: `r` reload/refresh snapshot, `v` VCS log/diff, `e` export/inspect,
   `L` load/manifest open, `?` per-view help; two-step confirm for mutating ops.
5. Empty/error states: no agent loaded, invalid manifest (show error + path),
   unreadable prompt; never blank.
6. Tests: snapshot lines from fixture agent; Ctrl-O 4-cycle; overflow; no `▀`
   field glyphs; read-only guarantee.

## Other manifest pages — slop diagnosis + overhaul plan

Current pain (operator: "that shit is slop and will never cut it"):
- Card-grid / stacked-panel walls with low information density; fields repeat
  between header/summary/detail; no clear primary action.
- Enums/flags surfaced as raw key walls; inconsistent chrome between sections.
- Selecting/drilling/navigating differs per page; help and keys drift from
  implementation.
- No live debug/validation/VCS/imports visibility; no scroll/filter at scale.
- Workflows/Tools/Relics/Feeds each evolved separately; shared fixes don't
  propagate; no reusable manifest-view component.

Target architecture:
- **`ManifestDebugModel`** (C++ structs in `src/ui/model/manifest_debug_model.hpp`):
  identity/kind/name/path, validation status + errors, module root, source
  files, imports/owned children, tool/capability list (for tools), workflow
  steps, relic endpoints/health, feed sources/status; VCS status/entries; live
  runtime state; actions available. Built by a shared builder from manifests +
  catalog + runtime.
- **Shared views** (`src/ui/chat/manifest_debug_view.hpp` or hub components):
  one debug renderer with kind-specific section providers; same layout, keys,
  scroll/filter/windowing, help registry. Pages own their primary content; debug
  is a cycleable view/tab inside the page ring or in-page Ctrl-O.
- **Consistent page chrome**: one header/topbar, one filter/facet control, one
  footer key strip; no duplicate enum lists. Each page's `?` is generated from
  its registered actions and includes accurate key hints.
- **Scale**: virtualized/windowed rows, search/filter (`/`), stable cursor by
  id, counts, empty/error/loading states, safe actions (reload, validate,
  export, archive/restore, checkpoint/diff) with two-step confirm.
- **Fluid motion**: shared route transition + selection rail animation only
  where it carries state; reduce-motion/zen aware; no gratuitous animation.

Slice plan (each verified + committed):
1. **A0 (done)**: Agents debug page v1 inside chat Ctrl-O cycle + docs/plan.
2. **A1**: shared `ManifestDebugModel` builder + renderer; migrate Agents
   debug lines onto it; scrolling/filtering.
3. **W1 Workflows**: rewrite Workflows page around a selected workflow's job →
   steps/canvas; toolbar actions; debug tab (steps, inputs, runs, errors,
   imports, VCS). Remove duplicated card wall.
4. **T1 Tools**: Tools page as dense sortable list + selected tool inspector
   (schema/input_schema, runtime/script, imports/ownership, last call/result,
   VCS, sandbox notes); debug tab.
5. **R1 Relics**: Relics page health-first list (endpoint probe status, last
   check, type) + inspector + debug tab.
6. **F1 Feeds**: Feeds page source/status/cadence list + inspector + debug tab.
7. **C1 Cross-page polish**: unified chrome/help/keymap registry; reduce stale
   duplicate views; add page tests/snapshots; update docs/TUI_KEYBINDS.md.

## Verification

- `make test-ui-model test-chat-scene test-ui-view test-completion-policy`
- Ctrl-O cycles 4 modes; agent debug snapshot lines match live agent config;
  no raw ▀ field glyphs in captured TUI; tmux capture clean spaces.
- Each page rewrite: snapshot + interaction tests for selection/filter/help;
  manifest validation/VCS/debug read-only verified.
