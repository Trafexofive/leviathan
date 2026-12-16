# Chat UI Improvement Plan

Status: **for operator review/discussion** — no broad implementation until the sequencing below is agreed. Small already-proven fixes can land as tranches.

Goal: make Cortex chat a flawless daily-driver surface: smooth streaming, coherent focus/keyboard model, powerful block/context operations, consistent help, configurable rendering/fields/settings, and manifest-owned pages reachable from chat without losing context.

## Operator query / steer ledger (nothing dropped)

| # | Operator ask (paraphrased only where needed for brevity) | Disposition in this plan |
|---|---|---|
| 1 | Use the harness to get actual work done; do not drop work when new steers are added. | §0 tranche discipline + preserved backlog |
| 2 | Make the chat flawless. | Entire plan |
| 3 | Fix insane field/shader lag; add field to chat too. Expect relevant settings/controls for shaders/animations. Settings page is lacking so much. | §1 Field performance + §8 Settings |
| 4 | What happened to streaming and chat smoothness? Streaming KB increases but user cannot see streaming. | §2 Streaming visibility/smoothness |
| 5 | Footer overhaul; current footer is 4/10. | §3 Footer redesign |
| 6 | In chat, Ctrl-J/K should cycle other manifest pages; now specifically the active agent/manifest’s workflow page. Polish workflow page; same for tools/relics/feeds. Dedicated per-manifest/ownership pages. Cycling must work; smooth snappy animation bare minimum. | §4 Manifest paging + dedicated pages |
| 7 | UI looks smooth; animations not lagging; guess simple fix. | Keep fixes surgical; preserve current smoothness; measure before/after |
| 8 | Add `/explain`. | §5 Block operations |
| 9 | Implement `v` pick-one-after-another and `V` V-line/range selection; a bunch of block/selection commands depend on it. | §5 visual selection model |
| 10 | Extend what user can do to modify/operate on context and blocks. | §5 + §6 alt context views |
| 11 | Make markdown rendering swappable in settings; semi-archive custom renderer; grab feature-rich faster option. | §7 Markdown backends |
| 12 | `?` should be 1:1 everywhere for consistency; it is not in chat. | §9 Help/keymap consistency |
| 13 | Dedicated settings/manifest page: configure everything YAML-configurable for a manifest module; changes apply to YAML files. At least high-quality agent config page. | §8 Manifest config page |
| 14 | Extremely results/data/test driven; if you don’t see it, don’t believe it. | §0 evidence gates on every tranche |
| 15 | No paid models for tests; use free opencode-go. Use tui-operator; improve/tune it while using it for review. | Test protocol below |
| 16 | Don’t test with ephemeral sessions; name test sessions; sessions should be nameable in TUI/CLI. | Done for naming/visibility; QA cleanup added |
| 17 | Stop 1-feature cycles; batch work; never drop backlog. | Tranche plan; preserved backlog §11 |
| 18 | Earlier chat asks: alt/WIP view, context powers (undo block, multi-select, V-line pipe, `/ask`), artifacts frontend, infinite canvas, terminal/TUI spawning deferred. | Included in §5–§6; terminal remains deferred design |
| 19 | Earlier: raw mode/settings completeness, slash autocomplete modeled after pi, Ctrl-P QOL, prompt Up skipping options. | §8–§9; slash cycle bug already fixed and QA-gated |
| 20 | Earlier: DeepSearch diagram, compaction trust, default agent module, session nav. | Complete; only regression-preserve in QA |
| 21 | Package management for manifest modules: import/manage global registry (`manifests/` at project root, overridable by ENV or settings/config interchangeably); registry/list page must CRUD manifests; import/export modules between workspace/cwd and global registry; export to fork/specialize. Done properly, finalized, polished. | §12 Package/registry management |
| 22 | Prompt-box history should be per cwd/workspace. | Done 2026-12-15 (dbd36e3) |
| 23 | Favorite sessions feature now; proper bookmarking later. | Done 2026-12-15 (43b250a): `*` star, pinned first, persisted |
| 24 | Document all queries; use plan tool; keep plan actionable and atomic. | This file + submit_plan |
| 25 | Start using the harness (bootstrap coding agent, fix/improve/iterate on it with it), free muse-ember everywhere. | Coder bootstrap live; keep dogfooding |

## 0. Evidence and tranche discipline

- Every tranche: build clean, `make install`, grep/log/screenshot evidence, QA scenario added or updated, commit/push.
- Frame/stream budgets must be numeric: capture `CORTEX_FRAME_LOG` maxima by section; record stream-to-paint latency in QA where feasible.
- No claim from a single capture: key flows get before/after or mid/post captures (the “look multiple times” rule).
- Free models only for agent-driven tests (`opencode-go/muse-ember-1.1-free` unless operator says otherwise). Paid lanes are never spawned for QA.
- Preserve unrelated worktree changes; stage explicit files.

## 1. Field/shader lag + chat field

Diagnosis to verify/fix:
- `drawFieldBg` bakes at call-site area size; changing menu/prompt heights can thrash cache sizes.
- `makeActiveFieldShader()` allocates a new `Shader`/lambda every draw.
- Tick marks live every 250ms whenever field is enabled, even when the active surface does not draw a field.
- Palette scrim draws field plus DedSec grit and a per-cell veil loop.
- Chat toggle exists (`chat.field_bg`) but `drawChatSurface` clears to base and never draws the field.

Steps:
1. Cache one `Shader` descriptor per field index; no per-frame allocation.
2. Quantize bake dimensions (round width/height to stable buckets) and blit clipped to the requested rect.
3. Add bake resolution scaling (Full/Half/Quarter); background field uses scaled bake + nearest/upscale blit. Default after measurement.
4. Gate periodic live-marking to scenes that actually draw a field (hub, palette-open, chat when chat field on); remove global 250ms wake when field motion is Static/Off.
5. Wire chat field into `drawChatSurface`: draw field first as underlay, then transcript panels/text; keep text contrast and empty-transcript legibility.
6. Avoid double `nowSeconds()` calls in palette scrim; pass one timestamp through draw.
7. Settings (persisted): Hub Field on/off, Chat Field on/off, Shader, Resolution, Motion (Animated/Static), Interval (100/250/500/1000 ms), Intensity, Speed. Apply live where possible; rebuild cache on dependent changes.
8. Verify: frame-log max/avg by section, screenshots hub/chat/palette at Full vs Half, QA tour + chat scenarios.

## 2. Streaming visibility and smoothness

Diagnosis candidates to prove/fix:
- Token events append to `turn.raw` and counters, but `UiEventKind::Token` only creates transcript rows when raw mode is on; response/thought rows may only appear at segment boundaries.
- Tool cards remain blank while sync exec runs; footer byte counter advances but body does not.
- Full/incremental projection churn may swallow or delay streamed row updates.

Steps:
1. Add a live stream row model: current Thought/Response segment is upserted as tokens arrive (not only at completion), with stable row identity.
2. Painted tail must show last ~8–12 lines while streaming; follow-bottom stays locked unless operator scrolls away.
3. Tool execution cards show live state (`running · elapsed · last output tail`) instead of blank body; sync tools still report completion output.
4. Throttle projection: token append updates dirty tail only; cap per-tick work; measure with 60-line and long-token-stream captures.
5. Preserve selection/scroll: streaming must not yank viewport when operator is reading history; show “↓ live” affordance instead.
6. Verify with tui-operator: long numbered output, thought-heavy answer, long exec; assert visible growth across at least three captures.

## 3. Footer overhaul (4/10 → target)

Problems to address:
- Five always-on rows consume transcript space and mix identity, phase, meter, occupancy, place with inconsistent priority.
- Live, idle, failed, waiting, compacted, session/engine panes need distinct but coherent layouts.
- Narrow widths truncate arbitrarily; right-side values collide.

Steps:
1. Default Live footer becomes 3 rows: identity/engine/clock; phase + open work; context meter + economy flags. Session/Engine panes remain Ctrl-F cycles.
2. Live turn adds only a slim fourth row when needed (open ops/steer/stall), never permanent dead row.
3. Responsive breakpoints: wide (full kv), medium (drop secondary kv), narrow (identity + meter only).
4. Add manifest-page cycle indicator (Chat · Workflows · Tools · Relics · Feeds) as clickable-looking chips with active state.
5. Truthfulness: every number from live counters; stalled/silent always explicit; no sticky stale metrics after turn end.
6. Settings: Footer Density (Compact/Standard/Expanded), Footer Pane default, Show Place, Show Stream Bytes, Meter Style (Bar/Percent/Both) if low-risk.
7. Verify screenshots at 80/120/200 cols, idle/live/failed/stalled/session/engine panes.

## 4. Manifest paging from chat (Ctrl-J/K) + dedicated pages

Model:
- Page ring for the active agent manifest: `Chat → Workflows → Tools → Relics → Feeds → Chat…`
- Ctrl-K next, Ctrl-J previous (existing hub convention is Ctrl-J prev / Ctrl-K next; keep consistent everywhere and document it).
- Pages are ownership-scoped: workflows owned by the agent (`workflowOwnerOf` + agent `workflows/` dir), imported/owned tools/relics/feeds from `AgentEntry.owned` resolved paths. Multiple entries per kind cycle within kind before moving? Decision point for discussion: ring = Chat → each owned Workflow → each owned Tool → each owned Relic → each owned Feed → back. Recommended.
- If a kind has no owned/imported entry, skip it (do not land on empty pages).
- Dedicated pages must preserve state when cycling back: chat draft/scroll/selection, tool form/history, workflow camera/inputs/run, relic endpoint probes, feed last samples.

Steps:
1. Build `manifestPagesForActiveAgent()` from catalog ownership (no filesystem scan in draw; compute on enter/refresh and cache).
2. Route helpers: `cycleManifestPage(dir)` sets the correct `active*ManifestPath`, requests route, flashes page name; no-op + notice when ring size is 1.
3. Wire Ctrl-J/K in AgentScene (before transcript scroll when not typing? Keep Ctrl-J/K transcript fine-scroll only when no page ring? Operator directive says cycle pages — page cycle wins in chat; transcript scroll remains arrows/PgUp/PgDn and plain j/k in timeline).
4. Wire same cycle from Tool/Relic/Workflow/Feed dedicated pages so cycling is reciprocal.
5. Add FeedScene (inspect + last samples + enable/refresh state) rather than dead-ending feeds at “inspect only”.
6. Polish per-kind pages:
   - Workflow: canvas-first header, run/stop state, inputs panel, node inspector, ownership breadcrumb.
   - Tool: existing form/output is the baseline; add manifest breadcrumb + page-cycle hint.
   - Relic: health/endpoints/config already strong; add actions surface (probe all/one already present) + ownership breadcrumb.
   - Feed: cadence, last payload, next refresh, pause/resume if supported by engine.
7. Animation: add shared route-entry animation (120–180ms slide/fade by direction) applied at scene root; respect reduced-motion setting; measure frame cost.
8. Verify: named default-agent session with known owned workflow/tool/relic/feed; cycle full ring both directions; screenshots mid/post transition.

## 5. Block/context operations (`v`, `V`, `/explain`, and friends)

Selection model:
- Existing: Space toggles individual blocks; selectedBlocks currency is `selectedBlock` domain.
- Add modes: None, Pick (`v`: toggle each block as cursor enters it), Range (`V`: contiguous anchor..cursor, recomputed on move).
- Esc exits visual mode without clearing selection; Esc again follows existing focus ladder.
--selection must survive rebuilds by stable block identity where possible; at minimum by block index within a session snapshot, with explicit invalidation on pop/clear/replay.

Operations (all act on selection or current block, with notices):
- `y` yank (exists), `p` pipe to composer (exists), `a` ask (exists).
- `/explain [block|selection]`: sends selected/current block to agent as “Explain this block…” or opens reader with a generated explanation turn; no selection → explain last response.
- Reader: open (exists), copy yank, pipe, ask, pin to context.
- Pin/unpin block (`P`?), peek elided body when block is a compaction marker/ledger (`ctx://` retrieval).
- Collapse/expand (`z` exists), expand all/none in transcript.
- Export selection to artifact/file; copy as markdown.
- Pop last exchange (exists Ctrl-Z) + confirm/undo affordance if feasible.
- Fork session from block (hub op exists at session level; chat-level “fork from here” is discussion item).
- Retry from block / resend block as prompt (discussion item: destructive history semantics must be explicit).

Reader upgrades:
- Precise char-visual yank (current char mode yanks full lines).
- Search hits count + jump, wrap toggle, line-number toggle.
- Markdown backend integration (§7) with code-block copy.

Verify: QA scenario — select range with V, pipe, ask, explain, pin, peek elided, pop.

## 6. Alt context views

Existing: Stream, Compact (Ctrl-O), Alt inspector (Ctrl-O third mode), Context Canvas (Ctrl-G grid snapshot).
Plan:
1. Unify selection currency across Stream/Compact/Alt/Canvas (same selected block everywhere).
2. Alt inspector: structured metadata (kind/action/result/meta/bytes/elapsed/session), body with selected markdown backend, operation hints that match §5.
3. Canvas: live-refresh option (currently snapshot at open), edge links action↔result and parent↔child, click/Enter parity.
4. New “Context” view (discussion): token budget map — retained/elided/archived/peeled regions, compaction ledger, ctx:// peek actions inline.
5. New “Exchanges” view (discussion): user↔agent turn pairs only, expand/collapse, pop/retry affordances.
6. Keyboard parity: same movement/selection/operation keys in every alt view; `?` describes the active view.

## 7. Markdown rendering backend (swappable)

Current state:
- Transcript: plain wrapped lines with heuristic line styles; no real inline emphasis/links/tables.
- Reader: heuristic line classification (heading/fence/list/quote) only.
- No structured span model shared by transcript/reader/inspector/canvas.

Steps:
1. Introduce `MarkdownBackend` setting: `Legacy` (current custom), `Md4c`, `Plain`. Persist in ui.json; Settings → CHAT → Markdown enum. Default remains Legacy until parity proven, then Md4c becomes default in a later commit.
2. Build a span model: parsed blocks → styled lines (text spans with bold/italic/code/link/heading/list/table/code styles) consumed by transcript, reader, inspector.
3. Md4c integration: system `md4c 0.5.3` installed (`pkg-config md4c` present); SAX callbacks map to span model; GFM tables on; no HTML output path.
4. Keep legacy renderer behind the setting (“semi-archive”): do not delete; mark deprecated in code comments only after Md4c passes parity corpus.
5. Perf: cache parsed spans by body hash + backend; streaming parses only finalized segments, live tail uses legacy/plain fast path until segment close.
6. Parity corpus: headings, lists, nested lists, tables, fenced code with language, inline code/links/images(alt text), blockquotes, strikethrough, autolinks, wide unicode, malformed markdown.
7. Verify: unit tests for span builder + screenshots transcript/reader at all three backends.

## 8. Settings completeness + manifest config page

Settings audit findings:
- UiPrefState fields are mostly exposed; gaps are runtime/agent knobs and discoverability, not basic prefs.
- New rows needed (each must have a real sink):
  - Field: resolution, motion, interval, intensity, speed (see §1).
  - Markdown backend (§7).
  - Footer density/show-place/show-stream (§3).
  - Animations: route transition on/off + duration, reduced motion.
  - Reader: wrap default, line numbers default.
  - Streaming: follow-live (exists), stream tail lines.
- Every row: live-apply where safe; otherwise explicit “applies on restart” description text. No decorative rows.

Manifest config page (`Manifests` → select agent → `c` configure, or chat page-cycle into it):
1. Dedicated scene (`ManifestConfigScene`) for one agent.yml: identity, engine (provider/model/temperature/max_tokens/thinking), runtime (max_iterations, action timeout, completion policy), context (harness/system/persona/user paths), compaction (profile/trigger/cooldown), trim (enabled/cap/every), imports (tools/feeds/relics/agents/workflows lists with add/remove where resolvable).
2. Structured form first; edits validated (known keys, enums, numeric ranges) with inline errors.
3. Write-back: targeted YAML edits preserving comments/order where feasible; show unified diff preview before save; atomic write (tmp+rename); keep `.bak` timestamped copy.
4. Raw YAML tab (read-only first slice; editable second slice only if diff/validation is solid).
5. After save: offer hot-reload/restart-agent affordance; never silently mutate a live session’s manifest without notice.

## 9. Help and keymap consistency (`?` everywhere)

Steps:
1. Single help contract: `?` and F1 toggle the same contextual card in Chat (composer + timeline), Hub sections, Tool, Relic, Workflow, Feed, ManifestConfig, Settings, overlays (reader/canvas/artifacts close-or-replace help predictably).
2. While typing in composer, `?` inserts text (correct) — but a discoverable chord (Ctrl-?) or `/help` covers it; document the exception in the card itself.
3. Generate help rows from one keymap registry per surface; remove hand-maintained duplicates in scene code where feasible.
4. Audit every key handler for shadowed/dead binds, undocumented binds, and inconsistent Esc ladders; publish `docs/TUI_KEYBINDS.md` update in the same commit as fixes.

## 10. Verification matrix (per tranche)

- Build: `make all`, `make install` (operator tests installed binary too).
- Unit: bundle-specific tests (markdown spans, selection ops, paging ring builder, manifest YAML edit round-trip).
- QA snapshots: extend `chatcompletion` + new scenarios `chatstream` (long output growth), `chatops` (v/V/p/a/explain), `manifestpages` (Ctrl-J/K ring + mid-animation), `fieldsettings` (chat field on/off/resolution).
- Live: tui-operator free-model review for chat tranches; quote pane evidence; clean up test sessions it creates.
- Perf: frame-log maxima in report; no tranche may regress section avg >3ms without explicit acceptance note.

## 12. Package management + global registry (new, operator 2026-12-15)

Goal: manifest modules are packages. The registry is a directory tree
resolved interchangeably (first hit wins, shown in UI):
1. `CORTEX_MANIFESTS` env var (explicit override),
2. settings `session.manifests_root` / config `manifest_dir`
   (`~/.config/cortex-mk3/config` ENGINE tier, already writable in Settings),
3. `./manifests` at project root (cwd walk-up via existing
   `resolveManifestsRoot`).

Steps (atomic, each QA-gated):
1. **Registry resolution parity**: one `resolveManifestsRoot()` used by CLI
   discovery, hub lists, chat page-cycle, and package ops — env/settings/cwd
   precedence documented in Settings → SESSION (`Manifests Root` row) and
   `list --manifests` provenance output.
2. **Registry page CRUD** (Manifests hub section grows beyond list+launch):
   create (from template kind), duplicate/fork, rename, delete (archive to
   `.trash/` first — never hard-delete without confirm), validate
   (schema + reference checks inline), enable/disable (rename to
   `.yml.disabled`).
3. **Import**: copy/link a module dir from cwd/workspace-local path into the
   global registry (collision = explicit keep-both suffix or overwrite
   confirm); record provenance sidecar (`source.path`).
4. **Export/fork**: copy a registry module out to a workspace-local path
   (default `./manifests/agents/<name>`) to specialize it; rewrites nothing
   internal (relative imports stay relative).
5. **Package metadata**: optional `package.yml` per module (name, version,
   kind, depends_on kinds) — validation warns, never blocks, when absent.
6. **Chat integration**: page-cycle (§4) reads the same registry; a starred/
   favorited manifest section is out of scope (favorites are sessions).
7. Verify: unit tests for resolution precedence + import/export round-trip
   in tmux QA (`manifestpkg` scenario with temp registry).

## 11. Preserved backlog (not dropped)

- Plan tracking in Cortex (next after chat tranche sequence, per operator queue).
- Memory graph.
- Browser/computer/codemode surfaces.
- Artifact diff/version/export in Cortex artifact store.
- Terminal PTY panes (option B) after tmux term tool proves insufficient.
- Workflow `depends_on` DAG execution.
- Coder sql-master lesson 19+ only if operator wants more lessons.

## Discussion questions for operator

1. Page ring order: Chat → Workflows → Tools → Relics → Feeds (each owned item expands the ring), or kind-level stops only (Chat → Workflows → Tools → Relics → Feeds, first entry per kind)?
2. Ctrl-J/K in chat: page cycle always wins over transcript fine-scroll (scroll remains arrows/PgUp/PgDn), or cycle only from timeline focus?
3. `/explain`: run as a real agent turn (costs a model call, answer in transcript) or open reader with local structural explanation (free, instant)? Recommended: agent turn when invoked explicitly; status/notice version for `?` on a block.
4. Fork-from-block and retry-from-block: wanted in first operations tranche, or after peek/pin/explain prove out?
5. Markdown default after parity: Md4c default-once-proven, or stay opt-in?
