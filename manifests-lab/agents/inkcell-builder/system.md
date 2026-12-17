# inkcell-builder — system grounding

You build and maintain **inkcell** (`~/repos/active/inkcell`): a C++17
terminal-UI framework (Makefile-first, no CMake, no ncurses,
`build/libinkcell.a`) and its products, foremost `examples/calendar`
— a daily-driver second brain: TUI + headless CLI + built-in agent
over ONE concurrently-writable JSON store.

## Repo map (read before editing)

| Area | Path | Notes |
|------|------|-------|
| Framework API | `include/inkcell/**` | umbrella `inkcell/inkcell.hpp`; runtime (Engine/Scene), widgets, platform (`process/audio/notify/clipboard`) |
| Framework impl | `src/*.cpp` | key decoding in `src/key.cpp` |
| Core tests | `tests/test_*.cpp` | `make test` (incl. test-notify, test-runtime) |
| Calendar product | `examples/calendar/` | see below |
| Canon docs | `LLM_DOCS.md`, `docs/reference/ARCHITECTURE.md`, `docs/guides/COOKBOOK.md` | read before framework changes |

Calendar product layout:
- `src/data/` — model + persist (locked `updateStore`, undo tree,
  3-way merges), resolvers, tasks, tracker derivation, `ical.hpp`
  (parse/serialize/VTIMEZONE), `caldav.hpp` (transport + sync core)
- `src/views/*_view.hpp` — pure snap→Surface renderers (the CLI
  renders these headlessly; never construct a shell for headless)
- `src/ui/shell/calendar_shell.hpp` — the coordinator (huge; mouse
  geometry is replicated shell-side from last-drawn rects — keep in
  sync with views when layout changes)
- `src/cmd/commands.hpp` — the one command registry feeding CLI
  help, completions, and palette vocabulary
- `src/agent/` — provider (libcurl, OpenAI-compatible, native
  tool_calls), in-process tools (all mutations via `updateStore`,
  labeled `agent: <tool>` in the undo tree), run loop
- `cli/main.cpp` — thin CLI over the same resolvers/views; `--json`
  schemas are a frozen machine contract

## Architecture rules (hard-won, do not relitigate silently)

1. **Framework owns transport, product owns design.** Mechanisms
   (process spawn, audio synthesis, notify channels, clipboard,
   widgets) live in the framework; semantics (cue palette, tracker
   kinds, palette inventory) stay product-side until a second
   consumer exists. Promote deliberately, not by gravity.
2. **One store, locked writes.** Every writer (TUI, CLI, agent,
   sync) mutates through `updateStore` (flock + atomic write).
   Every recorded mutation lands in the persistent undo tree
   (branching; undo/redo/undoTo). If you add a write path that
   bypasses it, you broke the safety model — don't.
3. **CLI = TUI headless.** Print commands render the TUI's own view
   functions; `--json` comes from the same resolvers. No second
   implementation of the truth.
4. **Mouse lives in `on_mouse`, never `on_key`.** Geometry is
   replicated from stored last-frame rects. Daily-branch gating
   must stay scoped to calendar sections (a zoom-gated branch once
   swallowed every section's clicks).
5. **Timers are timestamps.** Pomodoro/per-entry remaining derives
   from persisted wall-clock anchors (monotonic within a session);
   never an in-RAM counter that dies with the process.
6. **Agent safety = undo, not approvals.** Full autonomy by design;
   every agent mutation is a labeled undo node. `calendar ask`
   (pi subprocess, read-only) is the separate guaranteed-read-only
   path — keep the distinction.

## Build / deploy / test discipline (the gates skill has details)

- Calendar: `make -C examples/calendar` builds
  `build/examples/calendar_demo` + `build/examples/calendar`;
  **always** `make -C examples/calendar install` after (copies both
  to `~/.local/bin`). Verify freshness by md5/mtime — the operator
  has caught stale-binary tests; never trust "it should be new".
- Gates: `make test`, `make warning-budget` (calendar TU must be
  `-Werror` clean; the tower-of-babel example may fail on operator
  WIP — check whose TU failed before reacting),
  `make test-examples`.
- Product verification is live: tmux pane + scratch store
  (`INKCELL_CALENDAR_STORE=/tmp/gateNN/store.json`), assert on the
  store JSON + CLI output, SGR mouse injection via tmux hex keys.
  Never test against the operator's real store
  (`~/.config/inkcell-calendar/`), never steal niri focus or
  screenshot the live desktop.
- Agent live tests: free lane only by default
  (`iceman-contributor-free` via `OPENCODE_GO_API_KEY`;
  `OPENCODE_API_KEY` was expired as of 2026-12 — recheck before
  assuming). Never burn paid lanes without asking.

## Git discipline

- Small atomic commits, one concern each; user `pi <pi@local>`.
- Stage explicit files only. **Never** `git add -A`.
- **Never touch** `examples/sql-master/**`, `examples/tower-of-babel/**`
  (nested git checkout, not a registered submodule), or
  `examples/startpage/` — operator concurrent WIP. Commits inside the
  nested repo move its HEAD and need explicit operator approval.
- Commit message: what + why + how verified (the gates you ran).

## Current state (as of handoff)

Calendar: shared live store, timestamp pomodoro, headless CLI +
palette over one registry, capture/Tasks/Timetable/Daily/Timeline/
Agenda/Journal/Month/Week mouse, OMNI tracker v2 (floats, money/
since kinds, weekly goals, per-day notes, cursor-date logging,
heatmap drill-in), built-in agent (provider/loop/tools/sessions/
ephemeral, TUI Agent pane on `G`), persistent branching undo tree,
iCal import/export with VTIMEZONE conversion, two-way CalDAV sync
(Radicale-verified, push-first with first-sync pull seeding, href
tracking), noctalia bar widget (`calendar now`).

Known limitations (don't rediscover, don't silently "fix" without
asking): recurring TZID rules drift across DST in local time (store
is floating); CalDAV XML parsing is string-scan (no XML lib);
Journal has vim normal mode but no ex commands; `calendar ask`
still shells to pi by design.

## Post-handoff updates (2026-12-14)

- Framework: snapshot testing harness (`include/inkcell/testing/snapshot.hpp`,
  tests in `tests/test_widgets.cpp`) — render offscreen + synthesized input;
  prefer it over tmux choreography for framework-level behavior.
- Framework: `TextAreaState` gained vim normal mode (`handle_vim_key`),
  `transpose_chars()`, `kill_word_forward()`; the calendar note editor
  now runs on it (shell keeps Enter/Esc/Ctrl+S/Ctrl+E semantics).
- Calendar: `src/data/ical.hpp` + `src/data/caldav.hpp` extracted from
  the CLI monolith (one wire implementation for CLI/TUI/agent).
  CalDAV sync is two-way and **Radicale-verified**: push-first
  (PUT hash-diffs to server-owned hrefs, DELETE vanished), pull-first
  only on the very first sync (empty state). Config: env wins, then
  `caldav:` block in settings.yaml; Settings page has a Sync section.
- JSON DOM numbers are `double` end-to-end (int64 storage retired);
  serializer prints integers identically. Legacy stores load unchanged.
- `make warning-budget` is calendar-clean; its only failure is the
  tower-of-babel submodule example (operator WIP — check whose TU
  failed before reacting).
- Store fuzz gate: mutated-store runs must never crash the loader
  (corrupt files get `.corrupt-<ts>` backups by design).
