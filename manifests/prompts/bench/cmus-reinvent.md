---
description: Clone cmus as reference, reverse-engineer its product contract, then reinvent a real music player TUI on INKCELL (C++17) with PTY stress, persistence, playback, and harness self-critique.
argument-hint: "<workdir-override>"
---
# MISSION: Clone cmus, reverse-engineer the product, reinvent it on INKCELL

You are the core developer and maintainer of a real music-player TUI. Do not
build a toy demo. **cmus is the reference for behavior and product depth; the
implementation must be original C++17 on [INKCELL](../../../inkcell)** — treat
cmus as a clean-room specification, not code to copy.

## 0. Reference + target
- Clone upstream cmus into `tmp/cmus-reference` (keep it clean; record exact
  commit + date + license notice). Build it if deps allow; if not, document
  what is missing and continue from source/docs. Do not vendor cmus code into
  the new implementation (GPL clean-room boundary).
- Create the new product at `tmp/cmus-inkcell/` on the local inkcell tree
  (`~/repos/active/inkcell` by default; state the path). Normal inkcell app
  shape: `Makefile`, `src/` (`app/`, `data/`, `views/`, `ui/` or framework
  conventions), readable modules, snapshot + live modes, real persistence.
- `plan_todo submit` the campaign up front (phases below as steps/subs) and
  mark items as you go. The plan is part of the deliverable.

## 1. Reverse-engineer the contract (reference → matrix)
Read cmus docs/source enough to extract an explicit **feature matrix**:
- Views/tabs: Library, Sorted, Playlist, Queue, Filters (or the current cmus
  equivalents); navigation, focus, selection, sorting, incremental search,
  filter expressions, playlists, queue edits.
- Playback: play/pause/stop/next/prev, seek, volume, repeat/shuffle modes,
  status display, time/progress, end-of-track/end-of-queue behavior.
- Library + metadata: directory import, supported formats via probe, tag
  columns (artist/album/title/track/duration/format/path), sorting/sections,
  persistence (library, playlists, queue, state/volume/modes/position).
- Key/config contract: command surface, keybindings, config load/save,
  error handling for bad config/missing files.
- Explicitly list what you WILL implement vs what is intentionally out of
  scope (e.g., audio output backend choice) and why.
- State the audio backend cleanly: use an external player via IPC/CLI (mpv/
  mpc/etc.) or a documented pluggable backend; no fake playback. If the
  environment has no audio device, make playback logic testable with a probe/
  fake backend and prove behavior with deterministic tests.

## 2. Baseline + architecture
- Record reference baseline (commit, build result) and your product baseline
  (`make clean && make` exit/warnings, snapshot exit/size/sha256, run twice →
  determinism).
- Map with `squeezer` before reading bodies; keep modules small and testable
  (model/state, persistence, metadata probe, playback backend interface, input
  mapping, views, theme/chrome).
- Persist under a real config/data dir with env override (e.g.
  `INKCELL_CMUS_HOME`/`XDG_CONFIG_HOME`), atomic writes, corrupt-file recovery.
- Snapshot tests by default; live mode explicit (`--live`).

## 3. Functional stress in a REAL PTY
Drive through a real PTY (tmux/`term`, capture-pane), not piped stdin. Exercise:
- Import a real synthetic music tree (create test files/metadata; never rely
  on network); library browse, search/filter, sort; add/remove/reorder
  playlist/queue; play/pause/seek/volume/repeat/shuffle state transitions.
- Every view/tab/overlay/modal; forward and backward navigation; wrap-around;
  help; keybindings; settings/config changes apply live + persist.
- Playback edge cases: empty library, missing file, unsupported metadata,
  end-of-track/queue, pause/resume, rapid key spam, quit/restart round-trip.
- Terminal sizes: 40x12, 60x20, 80x24, 120x40, 200x60, live resize
  small→large→small (use `term resize` or tmux); check clipping/overflow.
- Quit paths: `q`, `Q`, ctrl-c, esc from modals/mid-playback; cleanup.
- Resource sanity: long idle/playback loop, repeated restarts, two instances
  with separate homes; no crashes/hangs/leaks obvious from RSS/fd checks.

## 4. Adversarial / edge cases (break it on purpose)
- Config/state: missing, empty, corrupt JSON/YAML, wrong types, unknown keys,
  duplicate keys, unicode titles, huge values, read-only dir, non-existent HOME.
- Persistence round-trip: library/playlist/queue/modes/volume/position → restart
  → identical; anything written-but-never-read or read-but-never-written?
- Metadata: malformed tags, missing tags, long/unicode paths, symlinks,
  unreadable files, duplicate entries.
- Failure: delete config mid-run, backend process dies, SIGTERM/SIGINT,
  interrupted scan; verify no data corruption.
Every finding gets a REPRODUCER (command/keys), OBSERVED vs EXPECTED, and
root cause (file:line).

## 5. Fix (only proven defects, before/after evidence)
- Rebuild after every patch. Minimal fixes in the project style; no stubs,
  no TODOs, no fake results. Risky fixes documented as proposed patches.
- Re-run affected PTY and persistence tests after each fix.

## 6. Harness self-critique (required)
Keep a running log of LEVIATHAN:
- Which tools saved time vs wasted tokens (especially `term` PTY, `squeezer`,
  `apply_patch`, `context_yank`, `session_bundle`, `context_analyze`,
  `manifest_self`/`manifest_vcs`/`manifest_reload`, subagents)?
- Protocol friction: streaming args/tool output, result elision, duplicate ids,
  malformed/unterminated actions, context pressure/compaction, final=true,
  attribute vs JSON body.
- Read `projects/leviathan/manifests/agents/default/` and relevant source where
  behavior surprised you; give exact proposed manifest/prompt diffs, not vibes.
- Note where subagents (`scout`/`worker`) actually parallelized work.

## 7. Deliverables
1. `tmp/cmus-inkcell/CMUS-REINVENT-NOTES.md`:
   - Reference commit + feature/parity matrix (implemented / partial / N/A why)
   - Baseline + final build/snapshot evidence (commands, exit codes, hashes)
   - Finding table: finding | severity | status (BLOCKER/MAJOR/MINOR/NITPICK)
   - Each finding: reproducer, observed, expected, root cause (file:line), fix
     and before/after evidence.
   - UX/ergonomics from a listener's seat (keyboard feel, readability, chrome,
     latency, state clarity).
   - Open issues with exact fix locations.
2. Final diff summary: files touched, lines changed, tests/PTY runs.
3. Harness report with concrete manifest/prompt diffs and tool friction log.

## Rules
- Evidence over assertion: every claim backed by a command and its output.
- No fake playback, no stub views, no copied cmus source; clean-room behavior
  parity with original C++/inkcell code.
- Batch independent work; use real PTY; don't burn turns one action at a time.
- Tear down test agents/tmux sessions; keep `tmp/` clean and reproducible.

## Definition of done
- Clean-room INKCELL product builds clean from scratch with warnings triaged.
- Every listed view/mode/feature exercised in a real PTY at multiple sizes.
- Real persistence round-trip + adversarial config/state cases tried.
- Deterministic snapshot mode verified (sha256 identical across runs).
- At least 5 real findings, at least 3 fixed and re-verified.
- CMUS-REINVENT-NOTES.md + diff summary + harness report complete.

LETS GO.
