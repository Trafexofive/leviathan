# Chat Page Finalization + Polish Overhaul Plan

Status: plan written 2026-12-18 (operator screenshot nitpick); immediate cleanups
included in same slice. Goal: chat is the dedicated agent view and must feel as
deliberate/dynamic as the Home overhaul, not an info dump or ragged log.

## Screenshot diagnosis (operator: "actual SLOP")

Observed in live capture (`exec #e_web_fetch_tool sync` block):
1. **Duplicate metadata in header**: action header appended a truncated command
   preview (`· cd projects/leviathan/manifests/ag…`) while the body immediately
   below printed the full `command:` value again → long, cut-off header line +
   repeated content.
2. **Truncation footer ambiguity**: `… 21 more lines · 862B — za or /truncate`
   mixed cryptic key hints (`za` doesn't expand a truncated body; `/truncate`
   toggles globally) and repeated byte count already in header.
3. **Dense block walls**: action + result headers both repeat `#id` + ms/bytes;
   body indentation/rails (`▌`, `▎`, `│`) compete; result dumps raw long paths
   without grouping.
4. **Collapse hint drift**: `▸ collapsed · za to expand` used a non-existent
   `za` sequence (actual key is `z`).
5. **Selection/rail grammar** mixed across headers/body/continuations; active
   vs selected vs raw gutter not visually systematic.
6. **Info-dump defaults**: short cards cap bodies early while full mode dumps
   huge text with no summary/lead line; no quick way to inspect expanded body
   without leaving flow (reader exists but discoverability weak).

Immediate fixes in this slice: removed header command/path chips duplication;
fixed collapse hint to `z to expand`; truncation footer now says
`… N more lines · NB · /truncate toggles`; header keeps name + id + mode +
streaming/live/↳ only.

## Polish pillars

1. **One-line headers**: `rail glyph + ✓/✗ + tool/name + #id + mode + status
   chips`. Never embed body previews/commands/paths in header. Metadata ms/bytes
   belongs once, right-aligned or result-separator line, not repeated in body.
2. **Body hierarchy**: action args as clean YAML with aligned keys; result text
   with a short lead line/summary + indented detail; consistent 4-space body
   indentation; code/paths highlighted; long single-line URLs/paths wrap or
   middle-ellipsize; never raw JSON fragments.
3. **Density modes**: Default short cards (cap 10/14/40) with explicit expand
   affordance (`↵` reader, `z` collapse, `/truncate` toggle), but show a
   synthetic first-line summary so a truncated block still says what it did
   (e.g. `exec · cd … && ls -R web_fetch`). Reader/pager opens full body.
4. **Visual system**: one rail grammar (selected `▌`, live `▎`, body `│`/space,
   continuation `·`), subtle kind color wash per block family, animated
   selection/focus transition (shared 120ms ease), alternating separator
   spacing instead of dangling empty rows; hover/focus states in Alt inspector.
5. **Dynamic live states**: explicit streaming badges (`· streaming`, `· live`),
   spinner on active tool/agent rows, retry/failover chips in footer + block,
   thought collapse summary, elapsed timer only while live; no stale badges.
6. **Interactive details**: `z` collapse-all same kind (undoable), `x` delete
   nearest-down, `y`/`p`/`a` yank/pipe/ask, `V/v` visual pick/range with visible
   markers, `F` fork; block reader full-screen mode with V-line/visual/char
   selection, search, line numbers, wrap; help per view.
7. **Prompt/footer finalization**: pi-like prompt box (top/bottom rules, status
   embedded), footer row hierarchy (identity/state · NOW/elapsed · telemetry),
   stalled/frozen honest state, retry attempt/backoff visible, model/cost/token
   chips; no duplicated meta between prompt and footer.
8. **Agent debug page**: keep separate Ctrl-O page; scrollable, no line dumps
   (split sections into columns/short rows where possible), VCS/validation/
   decision trace panels, actions; never silently clip.
9. **Alt inspector**: turn into true selected-block inspector (summary, meta
   chips, copy/expand/read/pipe actions) rather than duplicate text column.
10. **Performance**: projection budget per frame, live tail incremental updates,
    stable row identity, no full transcript re-wrap on stream; keep field
    compositing at 0 `▀` spaces and clean copy/paste.

## Slice plan (each verified with tests + tmux capture)

- **C0 (done)**: header duplicate preview removal; hint wording fixes; plan doc.
- **C1**: Block header/meta grammar + result summary/lead line + aligned body
  indent/rails; tests for headers/hints; update view tests.
- **C2**: Truncation/expand UX: summary line on capped blocks, `z` vs `/truncate`
  clear, Enter reader; reader key hints.
- **C3**: Selection/visual/rail motion polish; Alt inspector actions; block ops
  feedback; undo/redo toast consistency.
- **C4**: Footer/prompt finalization: retry/failover state row, silent/frozen
  clarity, no info dump; footer tests.
- **C5**: Agent debug page layout v2 (sections, scroll, actions) + tests.
- **C6**: Live tmux before/after captures; performance budget check; final
  docs/TUI_KEYBINDS update.

## Verification
- `test-chat-scene`, `test-ui-view`, `test-ui-model`, `test-footer`.
- Isolated tmux capture of exec action/result with truncation ON/OFF; assert no
  command preview duplication, hint text present, no `▀` glyphs; screenshots
  for operator review.

## Round 2 (shipped)

- Thought rows: header `…  thinking · <agent> · <elapsed> · N words ▾/▸`; a shown thought never freezes when later text looks identifier-heavy (symbol-dump verdict now judged on a fixed 160-byte prefix).
- YAML arg display no longer double-escapes backslashes (`\033` stays `\033`); display only, the tool always got the right bytes.
- Failed exec cards lead with stderr (source: core/delegate/action.cpp dropped it).
- Footer/composer strip: run state + elapsed live in the composer rule while running; footer row 0 shows `i a/b · child · steer` then. Usage strip on the ctx row: `cache NN% · N tok · free|$cost` (`?` when unpriced). Idle chips omit turn count and default mode/think. Keybinds unchanged.
- Wrapped body lines hang under the text (line-number gutters, bullets, numbered lists, `key: value`).
