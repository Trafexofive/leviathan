# Workflows Surface — Overhaul Improvement Plan

> Built on 2027-01-02 with a new engine under it. The files named below are gone: the page is
> `src/ui/workflow/`, its keys `src/ui/scenes/workflow_scene.hpp`, the language `docs/WORKFLOWS.md`.

Status: plan only (no code changed). Scope: hub **Workflows** section, dedicated
`WorkflowScene` detail page, canvas/stage/rail/run components, workflow run
model/runner, and their state/persistence seams. Base revision: `618ba41`
(working tree clean); live captures used the existing `./leviathan` binary
(built 2026-12-17 16:53, after the UI sources at 16:53/14:27).

Method: static read of the named files + isolated live capture with
`XDG_CONFIG_HOME=/tmp/wfplan-config`, `LEVIATHAN_HOME=/tmp/wfplan-root`,
`HOME=/tmp/wfplan-home`, symlinked `manifests/` + `manifests-lab/`, unique tmux
socket, launched `LEVIATHAN_BOOT=hub leviathan` then `w` at 140x42, 100x30,
200x22, 80x24. No operator config/session/secret touched.

---

## 1. Current-state audit

The surface is two implementations sharing one stage painter:

- Hub page: `MainScene::drawWorkflows` (`src/ui/scenes/hub_draw.hpp:2547`)
  + hub key handler (`src/ui/scenes/hub_keys.hpp`).
- Dedicated page: `WorkflowScene` (`src/ui/scenes/workflow_scene.hpp`)
  wrapping `components::drawWorkflowDetail`
  (`src/ui/components/workflow_stage.hpp:21`).
- Shared internals: `workflow_canvas.hpp`, `workflow_rail.hpp`,
  `workflow_run.hpp`, `workflow_run_model.hpp`, `workflow_runner.hpp`,
  `workflow_engine.hpp`.

The comment claims both surfaces "must render identically"
(`workflow_stage.hpp:20`, `workflow_scene.hpp:4`), but the hub page has no
inputs panel, no reload, no page chrome, no breadcrumb, and a different key
map.

### 1.1 Concrete defects and slop

Each item is reproducible from source and, where noted, from live capture.

| ID | Area | Finding / evidence | Files |
|---|---|---|---|
| WF-01 | Hub canvas keys | Canvas pan/zoom/node keys are gated to `DashboardSection::Manifests`, not `Workflows` (`hub_keys.hpp:330-357`; `Tab` toggle `238`; `.` `479`; `Z` `784`). On the Workflows hub page `hjkl` moves the workflow selection (`368-381`) while the stage status row advertises `hjkl pan · [] node · . frame · +/- zoom` (`workflow_stage.hpp:261-263`) and help lists them (`section_help.hpp:100-105`). Dead keys + lying legend. | `hub_keys.hpp:238,330-357,368-381,479,784`; `section_help.hpp:99-105`; `workflow_stage.hpp:260-264` |
| WF-02 | Run-key conflict | Hub Workflows `r` = run selected (`hub_keys.hpp:417-445`); detail `r` = reload manifest (`workflow_scene.hpp:199-205`); detail `Enter` = run (`198`) unless the inputs panel is open, where `Enter` starts field edit (`155-170`) and there is no run key left except the command palette. Detail help says `r` = Run and `Enter` = Run/edit (`section_help.hpp:160-167`). Detail `x` cancels unconditionally even when idle (`workflow_scene.hpp:207-211`). | `hub_keys.hpp:416-445`; `workflow_scene.hpp:155-170,198-211`; `section_help.hpp:153-167` |
| WF-03 | Help unreachable on detail | `?` is only handled in the `pageKindList` branch (`workflow_scene.hpp:110-122`). `WorkflowScene::draw` renders the help overlay if `helpVisible` (`341-345`), but no detail-page key can open it. Live capture: pressing `?` on detail does nothing. | `workflow_scene.hpp:110-122,341-345` |
| WF-04 | Inputs panel | String-only text entry; no left/right/home/end/delete/paste/cursor movement; Backspace only pops the end (`workflow_scene.hpp:128-147`); enums/number/bool are plain text; required is only `*`; no pre-run validation or per-field diagnostics. Panel height is fixed `min(max(4, p.h/3), rows)` and there is no scroll (`316-340`), so the cursor can leave the visible area. Backspace when the panel is open but not editing exits the page (`173-175`). `on_tick` silently closes the panel and discards editing when `pageKindList` becomes true (`47-51`). `buildInputFields` caches by path and sets `wfFieldsPath_` before validating (`358-361`), so `r` reload can leave stale fields. | `workflow_scene.hpp:47-51,128-175,316-392` |
| WF-05 | Hub has no inputs path | Hub `r` immediately queues the run with defaults (`hub_keys.hpp:417-445`), nobody opens the inputs panel; `workflow_runner` then merges schema defaults with `seedHubDefaults` and overwrites workflow-specific empty values (`workflow_runner.hpp:39-56,175-181`). `code-review` has no `input_schema`, so `target` can only come from the hardcoded `seedHubDefaults("target")` = `hub`. | `hub_keys.hpp:417-445`; `workflow_runner.hpp:39-56,175-181`; `manifests/workflows/code-review.yml` |
| WF-06 | Single global run, no history | `WorkflowRunHub` owns one `st_` replaced by `prepare` (`workflow_run_model.hpp:262-280`); events are memory-only capped at 48 (`446-451`); nothing survives restart or switching workflows. `lastOutputs` is stored (`357-359`) and never drawn. No run history, diff, elapsed ticker refresh while a long step is silent, or resume. | `workflow_run_model.hpp:262-280,357-359,446-451` |
| WF-07 | Nested-step statuses | Run model flattens only top-level steps (`workflow_run_model.hpp:180-196,274`); nested progress is event-only (`301-318`). Canvas tries suffix matching of ids (`workflow_canvas.hpp:224-243`), which is ambiguous when sibling branches reuse ids (e.g. `map-area`/`implement` inside multiple agent workflows). Nested nodes never light up reliably and run history/status rows omit them. | `workflow_run_model.hpp:180-196,274,301-318`; `workflow_canvas.hpp:224-243` |
| WF-08 | Errors/diagnostics dropped | `WorkflowResult::diagnostics` is populated by the engine (input schema, step params, tool failures: `workflow_engine.hpp:332-340,403,413-417`), but `finish()` copies only `result.error` to `lastError` (`workflow_run_model.hpp:368-381`). UI shows a single truncated line (`workflow_stage.hpp:266-269`; `workflow_scene.hpp:301-306`). Input validation failures only say `input validation failed (N errors)`. | `workflow_engine.hpp:330-340`; `workflow_run_model.hpp:346-385`; `workflow_stage.hpp:266-269` |
| WF-09 | Engine/runner honesty gaps | Agent steps are hub stubs that always succeed (`workflow_runner.hpp:88-103`), relic steps fail unbound (`155-159`), feeds return `{}` (`161-163`), HITL blocks the worker in `bridge->requestAsk` (`119-153`) and defaults to `"y"` (`167-169`), stop is only checked between steps (`workflow_engine.hpp:367-372`). `output_schema` is parsed (`259`) never validated; `auto_checkpoint` parsed (`265-266`) never used; step `timeout` parsed (`1093`) not enforced; `timeout_sec` passed to human (`507`) ignored by the runner. None of these limitations are surfaced in the UI (a stub green ✓ looks like a real success). | `workflow_runner.hpp`; `workflow_engine.hpp:259,265-266,507,1093` |
| WF-10 | Persistence is camera-only | Only camera (`path, zoomX100, x, y, focus`) is persisted, as a control-byte string inside `ui.json` (`ui_prefs.hpp:26-33,399-425,632-640`), capped at 16 entries (`178-183`), flushed on normal exit/atexit (`268-276`) or explicit prefs save. Inputs values, inputs-panel open/scroll, selection in Workflows, filters/grouping, open detail, last run, run history, and active workflow path are not persisted (`dashboard_model.hpp:876`; `ui_prefs.hpp:542-551` only captures Manifests selection). `activeWorkflowManifestPath` is in-memory only (`inkcell_app_model.hpp:221`). | `ui_prefs.hpp:26-33,167-183,268-276,399-425,542-551,632-640` |
| WF-11 | State leaking across pages | `wfFocusNode`/`wfCamX/Y/Zoom`/`wfCanvasFocus`/`wfAnim*` are global `DashboardState` fields (`dashboard_model.hpp:262-278`); camera is saved per path but `wfCanvasFocus` is forced true on scene enter (`workflow_scene.hpp:33`) and never restored on exit. `wfInputsOpen_`/`wfFields_` are scene members that can persist across routes but reset on `pageKindList`; edits are neither explicitly saved nor reset. | `dashboard_model.hpp:262-278`; `workflow_scene.hpp:31-55,148-153,352-357` |
| WF-12 | Hub/workflows layout is fixed | No responsive solver for Workflows: `listW = min(42, max(24, frame.w/3))` (`hub_draw.hpp:2579`), always side-by-side, no portrait/stacked/short tier, no min-size notice (only `WorkflowScene` calls `render_min_size_notice`, `workflow_scene.hpp:264`). `wfCanvasExpanded` is only wired to Manifests keys and ignored by `drawWorkflows`. `listH`/`vis = listH/2` means 2-line rows with no overflow hint. | `hub_draw.hpp:2547-2638` |
| WF-13 | List row bleed | Hub row right-side status (`n steps` / live) is placed at `frame.right() - 1 - rw` (`hub_draw.hpp:2614`), i.e. the **full frame** right edge, while the row fill is only `listW` (`2599`). Live capture at 140x42/100x30/200x22 shows `4 steps`, `12 steps`, `2 steps` etc. painted over the canvas. Ownership tag truncation uses byte `.size()` (`67-72` in stage, `2627-2630` in hub), not display width. | `hub_draw.hpp:2599-2637`; `workflow_stage.hpp:62-73` |
| WF-14 | Canvas unreadable at fit | Fixed world node `24x5`, gaps `6/2` (`workflow_canvas.hpp:107-111`); `cameraFitGraph` clamps zoom to `[0.4, 1.0]` (`24,564-583`). Nodes render via scaled box; label LOD requires `sw >= 12` and metadata `sh >= 4` (`462-486`). Live capture at 140x42 for `code-review` (4-node vertical chain) fit to 10x2 boxes with only `○` and **no node names**, ~20 blank rows of canvas. At 100x30 and 200x22 the stage canvas is ~6–9 rows high and same unlabeled boxes. | `workflow_canvas.hpp:24,107-111,199-209,462-486,564-583` |
| WF-15 | DAG layout semantics | `layoutSteps` places branch children in a right-hand column, stacked vertically under the parent, with no join/rejoin edge and no explicit branch labels (`workflow_canvas.hpp:159-209`). Condition/switch/try_catch `else`/catch branches connect from the parent but never route to the continuation; sequential continuation still hangs off the branch node (`last = id` then `y = below + gap`), so the drawn graph misrepresents control flow. Only `branchX = x + kNodeW + kGapX`; deeper nesting grows rightward, longer sequences grow unbounded vertically. | `workflow_canvas.hpp:140-209` |
| WF-16 | Canvas motion/feel | Animation duration hardcoded `0.45s` (`workflow_stage.hpp:209`) and ignores `routeAnimMs`/`overlayAnimMs`/field-motion prefs (`ui_prefs.hpp:58-69`). Manual pan during an in-flight animation mutates `wfCamX` but the `wfAnimActive` branch overwrites `cam` from `from/to` (`workflow_stage.hpp:177-196`). Autofollow rewrites `wfFocusNode` every draw while live (`92-110`), fighting manual `[`/`]`. Pulse is global time-based (`workflow_canvas.hpp:348-355,435-437`). | `workflow_stage.hpp:92-110,177-211` |
| WF-17 | Canvas performance | `buildCanvasGraph` re-lays out the world every frame (`workflow_stage.hpp:35`); `workflowRun.snapshot()` locks and copies all steps/events every draw (`stage:37`; `workflow_run_model.hpp:246-250`); `drawWorkflowDetail` saves camera (`stage:273`) every frame; hub list calls `engine.load(m.path)` per row per frame (`hub_draw.hpp:2602-2603`); canvas draws every edge/node with no effective culling (helper exists at `workflow_canvas.hpp:258-265` but is not used in `drawWorkflowCanvas`). | `workflow_stage.hpp:35-44,273`; `hub_draw.hpp:2602-2603`; `workflow_canvas.hpp:258-265,515-535` |
| WF-18 | Hub page missing workflow affordances | Workflows section has no `/` search (only Manifests/Sessions/Home: `hub_keys.hpp:487-499`), no ownership tree `v` (only Manifests/Tools/Relics: `373-390`), no export/archive `e`/`d` (`621-690`), no reload `R` per manifest (only global refresh all `805-807`), no grouping/filters. Ownership is an ad-hoc `↳ owner` tail; no breadcrumb to owner. | `hub_keys.hpp:373-390,487-499,621-690,805-807`; `hub_draw.hpp:2594-2633` |
| WF-19 | Loading/refresh/empty | `WorkflowEngine::load` caches forever by path (`workflow_engine.hpp:232-236`); a missing file silently returns an empty static `Workflow` (`240-244`). Reload exists only as detail `r` (`workflow_scene.hpp:202-205`); hub rows therefore show stale step counts after manifest edits. No loading state while parsing or starting; empty state is one line (`hub_draw.hpp:2564-2567`), detail empty is two lines (`workflow_scene.hpp:287-291`); load failure shows only `failed to load workflow` + path (`workflow_stage.hpp:25-31`). Runnable spec files are mixed into the list with no badge; `r`/Enter rejection is only a transient flash (`workflow_runner.hpp:191-197`). | `workflow_engine.hpp:232-244`; `workflow_stage.hpp:25-31`; `hub_draw.hpp:2564-2567`; `workflow_scene.hpp:287-291` |
| WF-20 | Chrome/visual hierarchy | Hub uses `sectionHead` (`hub_draw.hpp:2560-2562`); detail uses `PageChrome` (`workflow_scene.hpp:298-310`); stage then repeats a second header band with name/version/right meta (`workflow_stage.hpp:46-78`). Live capture shows two competing headers on detail and no clear column separation between list and stage on hub. Selected/running colors collide: selected overrides running border (`workflow_canvas.hpp:437-448`), running pulse uses cyan/amber; status row legend duplicates help overlay text (`stage:260-264`). | `hub_draw.hpp:2560-2562`; `workflow_scene.hpp:298-314`; `workflow_stage.hpp:46-78,260-264`; `workflow_canvas.hpp:437-462` |
| WF-21 | Breadcrumb/ownership | `workflowOwnerOf` returns a tail string used only as a right-aligned tag (`stage:62-73`; `hub_draw:2594-2633`); no parent path, no jump-to-owner, no breadcrumb on detail beyond `LEVIATHAN · WORKFLOW · name`. `detailFromKindList` back-stack only uses Backspace/Esc/m/a (`workflow_scene.hpp:117-121,173-195`); the hub `m` and `a` both route to Main/Manifests (`191-195`). | `workflow_stage.hpp:62-73`; `workflow_scene.hpp:117-121,173-195` |
| WF-22 | Help truthfulness | Help registry describes keys the hub Workflows page does not handle (`Z`, `.`, `[ ]`, `h/l/+/-` at `section_help.hpp:100-105`) and describes detail `r` as Run while it is reload (`160`). The inputs panel has no inline key hint and no help entry for `i`/edit keys. | `section_help.hpp:99-105,153-176`; `workflow_scene.hpp:128-170,199-205` |

### 1.2 Statefulness snapshot today

| Item | Where today | Survives page cycle | Survives restart | Notes |
|---|---|---|---|---|
| Camera (x/y/zoom) + focus index | `ui.json` `wf_cams` (`ui_prefs.hpp`) | yes | yes (normal exit/atexit only) | 16-entry LRU; no fsync; `wfCamRemember` every draw |
| Selected workflow on hub | `dash.manifestIndex` (`dashboard_model.hpp`) | yes in-process | no for Workflows (only Manifests path memo captured) | selection may reset on refresh |
| Active workflow detail/route | `ShellModel::activeWorkflowManifestPath` (`inkcell_app_model.hpp:221`) | yes scene member | no | not in `ui.json` |
| Inputs panel values | `WorkflowScene::wfFields_` (stack member) | partial/inconsistent | no | `on_tick` drops panel on kind-list; `reload` does not rebuild because path unchanged |
| Inputs panel open/scroll/editing | `WorkflowScene` members | no | no | not persisted |
| Run state/events/outputs | `WorkflowRunHub` single in-memory `st_` | only last run, matched by path/name | no | events capped 48; no history |
| Filters/tree/search | hub `DashboardState` (`manifestFilter`, `manifestTree`, `searchQuery`) | yes in-process | Manifests only | Workflows has no local filter/tree |

### 1.3 Live-capture evidence (isolated TUI)

- 140x42 hub Workflows: list rows render full-frame step counts at the far
  right over the canvas (`4 steps`, `12 steps`, `2 steps`); stage header starts
  next to the list without a separator; `spec` row has no runnable badge.
- 140x42 detail `code-review`: `PageChrome` header + stage header; canvas shows
  four `╭────────╮ / ╰─○──────╯` boxes with no labels/details, huge blank area;
  status row advertises keys including `r reload`; `?` does not open help.
- 100x30 / 200x22: stage canvas shrinks to 6–9 rows, still label-less boxes;
  `spec`/row text truncates mid-word (`Localiz…`, `Discove…`) with overlapping
  right-side counts.
- 80x24: side-by-side split leaves ~50 columns for stage; list second lines
  truncate to tokens; no stacked/portrait mode; bottom legend truncates
  mid-key (`+/- zoom ·…`); inputs panel for `code-review` says `(no input
  schema fields)`.

---

## 2. Target UX / composition

### 2.1 Principles

1. **One Workflows surface, two densities.** Hub Workflows and `WorkflowScene`
   share one state model, one keymap, one renderer; the page is the hub page
   in full-viewport mode, not a separate behavior branch.
2. **Canvas is the hero, chrome is a frame.** List/rail are navigation, not
   competing prose. Every row fits inside its own column rect (clip all text
   to its region).
3. **State is explicit.** Everything the operator changes has a named home,
   a precedence rule, and an atomic write.
4. **Running is visually obvious and honest.** Live step, elapsed, cancel,
   stubs, errors/diagnostics, and HITL are all first-class; no green check for
   a stub without a marker.
5. **Motion serves orientation and respects `routeAnimMs` / reduced motion.**

### 2.2 Responsive solver

Add `workflowui::layoutWorkflows(Rect frame, WorkflowLayoutInputs)` (mirroring
`homeui::layoutHome` in `src/ui/home_layout.hpp`; pure function, unit-testable)
returning named rects:

```
header        // 1 row: page title / count / live status / ? key
breadcrumb    // optional 1 row: hub › owner › workflow (or hidden when tiny)
list          // workflow rows or compact selector
canvas        // graph viewport
inspector     // selected node / workflow meta (optional by tier)
inputs        // schema form / summary (optional by tier)
runlog        // events + errors (optional by tier)
status        // 1 row key legend / live error
```

Tier selection (checked in order; all branches fill `frame.bottom()`):
`Tiny` (w<72 or h<20: min-size notice or compact list-only),
`Short` (h<26: canvas + single bottom strip, list collapses to 1-line rows),
`Portrait` (w<96 and h>=26: list on top as 4–6 rows, canvas below,
inspector/inputs as tabbed bottom drawer),
`Medium` (w<128: list column 26–34 + canvas + toggleable inspector drawer),
`Wide` (w>=128 and h>=32: list ~30–38, canvas flexible, right inspector
28–36),
`XL` (w>=170 and h>=36: same + wider inspector, optional runlog strip).

Per-size target:

| Viewport | Composition |
|---|---|
| 80x24 | Portrait-ish: header 1, list 4 rows (1-line: glyph name owner), canvas rest, status 1; inspector/inputs as overlay drawer (`i`/`Tab`); no side-by-side |
| 100x30 | Medium: list 28–32 left, canvas right; inspector/inputs bottom drawer; event strip 2 rows when live |
| 140x42 | Wide: list 32–38, canvas, right inspector 30; header + breadcrumb; runlog 3–4 rows when live |
| 200x22 | Short: header 1, list 1-line rows left 28, canvas right (largest remaining vertical), status 1; inspector/inputs drawers; no stacked headers |
| <72x20 | Explicit min-size notice (same `layout::render_min_size_notice`) instead of collision |

Column rules:
- Draw a 1-cell gutter or hairline between regions; fill each region's bg
  before painting (no list text can leak into canvas).
- All text truncation uses each region's right edge + `display_width`
  (fix byte-length checks).
- Header is one identity strip: `WORKFLOWS · <count> · <live status>` plus
  owner/workflow breadcrumb; remove the duplicated stage header band (fold
  version/summary into inspector or a single meta row).
- Selected row highlight fills only the list column; right-side live/time
  chips stay within the list column.

### 2.3 Canvas readability and graph rendering

Target properties:
- **World layout cache**, keyed by manifest path + mtime/size + parse hash;
  rebuild only on change/reload, not per frame.
- **Orientation-aware layout**: choose layered left-to-right or top-to-bottom
  based on canvas aspect ratio (w/h) and graph depth; compact long chains
  into columns with orthogonal routing; branch arms labeled (`then/else`,
  `case <value>`, `try/catch/finally`) and rejoin edges to the continuation
  node. Keep node sizes independent of screen zoom; zoom transforms only.
- **Semantic zoom LOD**: always keep node identity readable where possible:
  - zoom >= 0.75: full card (name, type·ref, status/time/flags).
  - 0.5–0.75: name + status glyph; type on selected.
  - < 0.5: compact box with 1-line truncated name or index + glyph; never a
    blank box. Raise label thresholds or render labels at screen scale
    (labels not scaled with box; anchored at node top-left).
- **Fit policy**: `cameraFitGraph` fit to content, allow down to a sane min
  (e.g. 0.25) only for overview, but guarantee selected node legibility;
  if graph cannot fit at readable zoom, show an overview minimap/edge spine
  and start focused on the first/selected node instead of shrinking labels
  away.
- **Node/edge chrome**: distinct status glyph + border + fill rank (selected
  > running > failed > ok > pending/skip), direction arrowheads at edge
  midpoints, branch edge labels, selected node detail in inspector; edge
  flow pulse only on edges adjacent to running/current node; no animation
  when motion disabled.
- **Color**: keep theme tokens, add a non-color status cue (glyph/shape/label)
  for every state; selected must not mask running/failed glyph; check all
  three theme variants (default/neon/graphite) contrast.
- **Empty/error canvas**: show manifest summary, owner, parse error
  diagnostics, and next action; for spec/non-runnable manifests show a clear
  `spec · not runnable` badge instead of a blank canvas.

### 2.4 Focus model and keyboard consistency

Single focus state machine (persisted per workflow, in-memory for live focus):

`TOPBAR <-> LIST <-> CANVAS <-> INSPECTOR <-> INPUTS <-> RUNLOG`

- `Tab` / `Shift-Tab` cycle panes; `Esc` unwinds one level (edit -> inputs ->
  inspector -> canvas -> list -> hub), never cancels a run unless the run is
  live and focus is status/runlog with explicit `x`; stop is always `x` with
  confirmation-free cancel only when live.
- List: `j/k` move selection, `Enter` open detail, `r` run, `i` edit inputs
  (works on both hub and detail), `/` filter, `v` ownership tree, `R` reload
  selected manifest, `g/G` top/bottom.
- Canvas (only when focus=CANVAS): `hjkl/arrows` pan, `+/-` zoom, `.` frame,
  `[`/`]` prev/next node, `Enter` run, `o` inspector (new), `i` inputs.
- Inputs: `j/k` fields, `Enter` edit, `Esc` leave edit, `Tab` commit+next,
  `Space` toggle bool/cycle enum, `h/l` move cursor, Backspace/Delete editing,
  text fields accept printable chars; `Ctrl-S`/`Enter` on non-edit row runs.
  Never repurpose `Enter` to run while an edit buffer is active.
- Detail menu: `r` = reload must move to a non-conflicting key (e.g. `R`) or
  be renamed; one key = one meaning across hub/detail. Print the *same*
  legend from the keymap registry instead of hardcoded strings.
- Help `?` works on every pane and is generated from the same registry as
  `section_help.hpp`; remove dead keys from help.

### 2.5 Command, run, and progress UX

- Run affordance is visible on both surfaces: `▶ run`, `■ stop`, inputs
  summary (`target=… topic=…` or `defaults`), and HITL prompt indicator.
- Run launch should validate inputs **before** enqueueing; show per-field
  errors in the inputs panel.
- Live state: header chip `● running · 00:03.4`; elapsed updates every tick
  without needing events; event log scrollable in RUNLOG with severity
  colors; selected step inspector shows status/elapsed/io/error.
- Honest provenance: mark hub-stubbed agent steps (`stub · not executed`),
  unbound relic/feed steps, human default answers; surface `diagnostics[]`
  and `lastError` in RUNLOG and inspector.
- Per-workflow run history (new capability, clearly labeled as new): retain
  last N runs with id, start/end wall time, status, elapsed, inputs digest,
  step statuses/timings, diagnostics, outputs summary; allow viewing last run
  overlay and diffing step status between last two runs. Do not display
  history before it exists.
- Refresh: manifest reload invalidates graph cache + input schema; keep
  selection and camera by path; show `reloaded` / parse error notice.
- Empty/many: list has filter/search and owner grouping; empty state has
  actionable hints (reload, check manifests path) rather than one line.

### 2.6 Inputs form target

- Render schema types: string (text), enum (cycle/selection), number/integer
  (numeric validation), boolean (toggle), array/object (JSON text with
  validation); show description and required marker; show current source
  (`default` vs `edited` vs `last saved`).
- Field editing uses a real text cursor/buffer abstraction (or inkcell text
  input primitive if reusable); horizontal scroll for long values; visible
  focus rail; validation errors inline; panel scrolls with cursor; panel
  overlays with a clear title (`INPUTS · workflow · Esc close`).
- Provide explicit `Run with these inputs` and `Reset to defaults`; run key
  works without entering edit mode.
- No hidden `seedHubDefaults` overwrite: defaults resolve from
  schema -> saved draft -> explicit user input, and only apply when the
  schema declares the property (or document the hub fallback explicitly in
  the UI if retained).

### 2.7 Ownership / breadcrumb

- Compute ownership once from catalog; display as a real breadcrumb:
  `Workflows › agents/default (owner) › deep-dive`, with `Enter`/`o` jumping
  to owner manifest/detail where available; show `standalone` consistently in
  list + inspector.
- Tree mode (`v`) on Workflows groups owned workflows under their owner
  (matching Manifests/Tools/Relics) and persists tree state.
- Detail page breadcrumb replaces the duplicate title band.

### 2.8 Motion/feel

- Add a workflow-motion policy: inherit `routeAnimMs`/`fieldMotion`; disable
  camera tween and pulses when reduced motion/off; configurable duration in
  ui prefs (default match `routeAnimMs`, not hardcoded 0.45s).
- Animations: camera pan/zoom/node focus tween (interruptible by manual pan /
  zoom / frame), list selection rail slide, run-step pulse, subtle edge flow.
  No animation storms: single camera tween per viewport; cancel/replace on
  new intent; snap on path change.
- Autofollow: follow live step only when operator has not manually moved the
  camera recently (e.g. sticky user-focus flag, cleared by `.` or explicit
  focus); show `following` chip and allow `f` to toggle.

---

## 3. Statefulness / persistence model

### 3.1 Storage split and rationale

| Data | Location | Why | Keys / bounds |
|---|---|---|---|
| View prefs: per-workflow camera (x/y/zoom/focus), panel/drawer open state, list selection path, filters/grouping/tree, motion override, layout tier override | `$XDG_CONFIG_HOME/leviathan/ui.json` (existing `ui_prefs.hpp`, schema v2 additive) | machine-local presentation state, already atomic-written; bounded | `wf_state` object keyed by manifest path (LRU 32; migrate existing `wf_cams` on load); `wf_selected_path`; `wf_filter`; `wf_tree=true`; `wf_motion=auto` |
| Inputs drafts (per workflow path, field values, optional schema version) | `$LEVIATHAN_HOME/.leviathan/workflows/inputs.json` (or `~/.leviathan/...` via existing `leviathanDataDir` logic) with `0600` | may contain local paths/args; should not pollute global UI prefs; bounded per workflow; can be reset | atomic tmp+rename, fsync, JSON object `{version, workflows:{<path-hash>:{schemaVersion, values, updatedAt}}}`; cap entries/size; never store fields marked secret (there is no secret schema marker today — document that secrets in inputs are unsupported) |
| Run history + last run | `$LEVIATHAN_HOME/.leviathan/workflows/runs.jsonl` (append-only, one JSON per run, bounded rotation) + `active.json` checkpoint while live | durable audit/debug, independent from UI config; survives restart; home-local by default | record: `runId, path, name, startedAt(epoch), endedAt, status, elapsedMs, inputsDigest, steps[{id,status,ms,summary}], diagnostics, error, outputsSummary, stubFlags`; keep last 50 runs / cap bytes; `active.json` updated on state transitions (atomic) and reconciled on boot (orphan -> `interrupted`) |
| Active session/route memory | `ShellModel` / dashboard in memory; optionally session-scoped where sessions already restore view | per-session focus/screen state; not global durable | restore `activeWorkflowManifestPath` only when a session explicitly carries it; otherwise start at hub/list |
| Manifest graph/cache | memory `WorkflowEngine` + graph cache keyed by path+mtime+size | derived data, never persisted | invalidate on reload/change |

Precedence for inputs (lowest -> highest):
1. Manifest `input_schema` property `default` (or `enum[0]` for string enums).
2. Saved draft from `.leviathan/workflows/inputs.json` for that path (only
   keys still present in the current schema; stale keys dropped with notice).
3. Explicit edits in the current panel/session (`wfFields_`).
4. Run-time explicit CLI/API inputs (`pendingRunInputsJson`), which also win
   over hub defaults.

`seedHubDefaults` must not override values that exist from schema/draft/user;
any hub fallback should be a documented last resort and surfaced as `seeded`.

Precedence for view state: manifest path identity > saved per-path entry >
last in-memory dashboard state > defaults (`fit graph` camera).

### 3.2 Schema sketch (additive, version bump)

`ui.json` (bump `ui_schema_version` to 2; keep reading v1 and migrate
`wf_cams`):
```json
{
  "ui_schema_version": 2,
  "wf_cams": "…legacy string kept for one release or migrated…",
  "wf_state": {
    "workflows": {
      "<manifest path>": {
        "camera": {"x": 0, "y": 0, "zoomX100": 100, "focus": 0},
        "inputsOpen": false, "inspectorOpen": true,
        "followLive": true, "updatedAt": 1760000000000
      }
    },
    "selectedPath": "…",
    "filter": "",
    "tree": true,
    "motion": "auto",
    "lastSchemaWrite": 1
  }
}
```
(Prefer real JSON object serialization using jsoncpp rather than new
control-byte strings; still preserve legacy `wf_cams` reader for migration.)

Run record (`.leviathan/workflows/runs.jsonl`):
```json
{"v":1,"runId":"code-review-123456","path":"…","name":"code-review",
 "startedAt":1760000000000,"endedAt":1760000004200,"status":"failed",
 "elapsedMs":4200,"inputsDigest":"sha256:…",
 "steps":[{"id":"measure","status":"ok","ms":12}],
 "diagnostics":["…"],"error":"…","stubFlags":["agent:ideate"],"outputs":{}}
```
Inputs draft:
```json
{"v":1,"workflows":{"<path>":{"schemaVersion":"…","values":{"topic":"…"},"updatedAt":1760000000000}}}
```

### 3.3 Crash safety / lifecycle

- All writes: tmp beside target + `fsync` file (and parent dir where cheap) +
  atomic rename; ignore/recover corrupt JSON by backing up `.corrupt` and
  starting empty; never lose `ui.json` if only a workflow field fails.
- Write cameras/view state on debounce (not every draw): e.g. dirty flag +
  2s/exit flush; keep atexit flush as backstop.
- Run model transitions append to in-memory ring and persist on `finish`/
  `fail`/`cancel`; `active.json` heartbeat on start/step change; boot
  reconciles stale live runs to `interrupted`.
- Cap sizes: camera table 32 recent paths; run history 50 records or 2 MB;
  inputs drafts 32 paths/64 KB; trim oldest-first.
- No secrets: do not persist input fields that look like tokens/keys unless a
  future manifest schema marks them; display a warning in that case.

---

## 4. Phased implementation plan

Each tranche is atomic (one commit), independently verifiable, and leaves the
app buildable. Order prioritizes correctness/readability quick wins first.

### Phase 0 — Guardrails and inventory (quick)
Files: `src/testing/workflow_engine_test.cpp`, new
`src/testing/workflow_ui_test.cpp` (pure layout/state tests) + Makefile test
target wiring; `docs/plans/WORKFLOWS_OVERHAUL_PLAN.md`.
- Add pure unit tests for: canvas layout determinism, camera fit/LOD policy,
  row rect clipping, input schema field generation, run state transitions,
  persistence round-trip/migration.
- Add a probe/benchmark target (`make test-ui-model`, `make test-workflows`)
  that measures graph build/draw model cost (no TUI requirement).
Verification: `make test-workflows test-ui-model`; `make -j2`.
Acceptance: tests compile with existing flags, no existing test regressions.

### Phase 1 — Quick correctness fixes (small, high impact)
Files: `hub_draw.hpp`, `workflow_stage.hpp`, `workflow_scene.hpp`,
`hub_keys.hpp`, `section_help.hpp`, `workflow_canvas.hpp`.
1. Clip all hub list text to its column; fix right-edge status to
   `frame.x + listW`, byte-length truncations -> display-width, add gutter /
   section fill.
2. Remove duplicate headers: hub uses shared `PageChrome` or stage omits
   duplicate name band; keep one summary/meta row.
3. Fix key truth: implement Workflows hub canvas focus (`Tab` toggle) and
   canvas keys, or remove claims; make `?` work in `WorkflowScene`; unify
   `r`/`R` semantics (detail reload -> `R`; `r` = run everywhere) and remove
   idle `x` cancel; fix `Backspace` when inputs open.
4. Add `/` filter, `v` ownership tree, `R` selected-reload on Workflows hub.
5. Wrap hub Workflows in `render_min_size_notice` and basic responsive tiers
   (portrait/short) — can be the solver scaffold from Phase 2.
6. Surface `spec · not runnable` badge and parse-error text (path + reason).
Verification: `make test-ui-model test-workflows`; live captures at
80x24/100x30/140x42/200x22.
Acceptance: no text crosses column rects at any tested size; every advertised
key is handled and tested; `?` opens help on detail; `r` means run everywhere.

### Phase 2 — Responsive layout solver + focus model
Files: new `src/ui/workflow_layout.hpp` (or `src/ui/layout/workflow_layout.hpp`),
`workflow_stage.hpp`, `hub_draw.hpp`, `workflow_scene.hpp`, `hub_keys.hpp`,
`src/testing/workflow_ui_test.cpp`.
- Implement Tier solver + named rects (`header,breadcrumb,list,canvas,
  inspector,inputs,runlog,status`) with pure unit tests over the QA matrix
  (sizes + workflow counts).
- Wire hub and detail to the same solver; add focus state machine
  (`WorkflowFocus` enum + transitions) replacing scattered `wfCanvasFocus`/
  `wfInputsOpen_`; move per-workflow view state into a `WorkflowViewState`
  struct keyed by path.
- Implement inspector drawer (selected node facts, owner, flags) and
  inputs/runlog drawers with scroll offsets and clipping.
Verification: layout tests; live capture matrix; resize without relayout
leak/overlap.
Acceptance: 80x24/100x30/140x42/200x22/60x40 all render cleanly; focus
transitions round-trip (`Tab`/`Esc`) with no lost state; hub/detail same
keymap.

### Phase 3 — Canvas readability, graph semantics, motion
Files: `workflow_canvas.hpp`, `workflow_stage.hpp`, `ui_prefs.hpp`,
new graph-cache unit tests in `src/testing/workflow_engine_test.cpp` /
`workflow_ui_test.cpp`.
- Cache graph by path + mtime + size + hash; rebuild on reload/change.
- Aspect-aware layout + branch labels + rejoin edges; stable ids for nested
  steps (no suffix matching); apply statuses by unique path id.
- Semantic zoom LOD (labels at screen scale; never blank box); fit policy
  with readable floor/overview behavior; direction arrows/branch labels.
- Motion: honor `routeAnimMs`/motion pref; interruptible camera tween; sticky
  user-focus vs autofollow; cancel/overwrite intents; snap path change.
- Performance: eliminate per-frame graph rebuild/snapshot copy (cache run
  snapshot per tick or reuse step statuses), call `nodeVisible`/edge culling,
  debounce `wfCamRemember` (dirty flag, write on 2s/exit).
Verification: unit tests for fit/LOD/status mapping/cache invalidation;
frame-time benchmark (target: steady-state draw model < 2 ms for 100 nodes,
graph rebuild < 2 ms only on change); live captures of large/wide DAG.
Acceptance: at fit zoom selected/current node label readable on 140x42;
branch semantics show rejoined path; manual pan interrupts animation; motion
off disables tween/pulse.

### Phase 4 — Inputs form + run/error/history correctness
Files: `workflow_scene.hpp`, new `src/ui/model/workflow_inputs_model.hpp`
(field model/validation/editing), `workflow_runner.hpp`,
`workflow_run_model.hpp`, `workflow_stage.hpp`, `workflow_engine.hpp` (only
needed diagnostics/provenance exposure).
- Typed schema fields (string/enum/number/bool/array/object), cursor editing,
  scrolling, inline validation, reset/defaults, `Run with inputs`; share
  inputs model with hub.
- Remove silent `seedHubDefaults` overwrite; precedence schema -> saved draft
  -> user -> explicit; surface `seeded` marker when fallback applies.
- Pre-run validation errors rendered per field; relay engine
  `diagnostics[]`, stub flags, relic/feed failures, HITL prompt/answer state.
- Run state: elapsed ticker, nested step status mapping (stable ids), event
  scroll, stop requested state, HITL cancel behavior, outputs/diagnostics
  viewer.
- Persist inputs drafts + run history/active checkpoint with atomic writes;
  boot reconciliation for interrupted runs.
Verification: new `workflow_ui_test` unit tests for form/validation/run
transitions/persistence migration; `make test-workflows test-ui-model`;
live run of `smoke-test`/`code-review`/`content-create`; restart persistence
check (`/tmp/wfplan-*`).
Acceptance: editing all schema types works with keyboard only; input
validation blocks launch with field-level errors; failed run shows
diagnostics; history survives restart; no stub marked as real success.

### Phase 5 — Ownership, breadcrumbs, polish and QA sweep
Files: `hub_draw.hpp`, `workflow_stage.hpp`, `workflow_scene.hpp`,
`hub_keys.hpp`, `section_help.hpp`, `ui_prefs.hpp`, docs.
- Ownership tree/grouping on Workflows, breadcrumbs with jump-to-owner,
  standalone consistency, selection restore by path, filter persistence.
- Unified help registry rendered for all panes; remove static legends.
- Theme/contrast pass (default/neon/graphite), color-independent status cues.
- Final QA matrix + perf budget signoff; update `WORKFLOW_DESIGN.md` status
  notes/engine honesty flags.
Verification: full `make test-workflows test-ui-model test-ui-view`; optional
`make chat-draw-bench`/perf benchmark; live QA matrix captures.
Acceptance: ownership tree/breadcrumb consistent; help matches keymap;
no regressions in existing tests; perf budgets met.

### QA matrix (run in every phase touching layout/keys/state)

Viewports: 60x40 (min notice), 80x24, 100x30, 120x30, 140x42, 200x22, plus
resize mid-run and mid-edit.

Data states: 0 workflows (empty manifests), 1 workflow, 13 mixed
owned/standalone, 100 synthetic workflows, long names/summaries, missing
manifest, invalid YAML, spec-only workflow, graph with 1/4/20/100 nodes,
deep nesting/branches, duplicate step ids.

Run states: idle, starting, running (single/multiple steps), HITL waiting,
succeeded, failed with diagnostics, cancelled, stub steps, restart mid-run
(interrupted recovery), run history present/empty.

Interaction checks: every advertised key on hub and detail; `?` help; focus
cycle; inputs edit all types; save/restart/precedence; `r`/`R`/`x`/Esc;
camera pan/zoom/frame/focus with motion on/off; narrow/many-workflow scroll.

Perf budgets (steady-state, 140x42, 100-node workflow):
- `buildCanvasGraph` cached: 0 calls per draw when unchanged; rebuild < 2 ms.
- `drawWorkflowDetail` model prep + canvas draw: < 2 ms/frame budget in
  model/bench test (TUI render additional, measured via existing bench).
- Run snapshot: no full event vector copy per frame if > 48 events; bounded
  work O(steps + visible nodes).
- Hub list row metadata: O(1) cached per manifest (no `engine.load` per row
  per frame).

### Verification command summary
```bash
make -j2
make test-workflows
make test-ui-model
make test-ui-view
# after Makefile test wiring from Phase 0:
./build/workflow-ui-test
# isolated live QA:
XDG_CONFIG_HOME=/tmp/wfplan-config LEVIATHAN_HOME=/tmp/wfplan-root \
HOME=/tmp/wfplan-home LEVIATHAN_BOOT=hub ./leviathan
```
(Do not run live quota/API smoke tests without operator approval.)

---

## 5. Risks / open questions for operator

1. **Surface unification scope**: Should hub Workflows keep a side list + stage
   at all, or become list-only with Enter opening the full page (less
   duplicated layout)? Recommendation: keep stage on wide tiers, collapse to
   list+preview on narrow; share one renderer.
2. **Key semantics decision**: confirm `r` = run globally and detail reload
   moves to `R`; confirm `x` stop only when live or explicit confirm; confirm
   `Enter` in inputs panel commits edit while a separate `Ctrl-R`/button runs,
   vs current ambiguous Enter.
3. **Run history persistence location**: `.leviathan/workflows/` vs alongside
   session store; confirm retention (50 runs / 2 MB) and whether history is
   per-project or global.
4. **Inputs drafts sensitivity**: should drafts ever persist for fields that
   may contain secrets? Recommendation: default to persisting only non-empty
   schema properties in 0600 file, add opt-out/clear; no secret marking exists
   in schema today.
5. **Engine honesty**: agent steps are stubs on hub; should the UI hard-label
   them `STUB` and optionally disable run, or wait for real agent binding?
   Also confirm whether to surface parse-only fields (`timeout`,
   `auto_checkpoint`, `triggers`, `output_schema`) as unsupported badges now.
6. **Runnable spec filtering**: hide `*_spec` workflows from the list by
   default (with filter toggle), or show them with a spec badge?
7. **Ownership jump**: breadcrumb jump-to-owner should open the owner agent's
   manifest detail/launch page — confirm scope (no new owner editing).
