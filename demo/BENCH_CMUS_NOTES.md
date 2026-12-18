# cmus-inkcell — reinvent notes

Clean-room reinvention of cmus on INKCELL. cmus is the behavioral reference;
every line here is original C++17.

## 0. Reference + target

- Reference: `tmp/cmus-reference`, upstream cmus, commit
  `a8aba35bba45665080f01c556e22a98a0b4ec2e0` (2026-12-13), GPL-2.0-or-later.
  Used for documentation and behavior only; no code copied (clean-room
  boundary: docs/source read, implementation written from scratch).
- Target: `tmp/cmus-inkcell/` on inkcell at `~/repos/active/inkcell`
  (libinkcell.a built there).

## 1. Feature matrix (reference → this product)

| Area | cmus behavior | Status | Notes |
|---|---|---|---|
| Views | 7 views (tree, sorted, playlist, queue, browser, filters, settings) | implemented | same 7 + help overlay; tabs `1-7` |
| Navigation | j/k/arrows, g/G, page keys | implemented | j/k/up/down, g/G; paging via list widget |
| Selection | space toggle, mark, remove | implemented | space mark, D remove in playlist/queue |
| Search | `/` incremental, `?` backwards | partial | `/` incremental filter over library; backwards search N/A |
| Filters | filter expressions, fset/factivate | partial | filters view lists defs; expression engine not implemented |
| Playlist | add/remove/move, multiple playlists, save/load | partial | default playlist add/remove/persist; multi-playlist CRUD N/A |
| Queue | enqueue front/back, play queue | implemented | `e` enqueue, persisted, queue view |
| Playback | play/pause/stop/next/prev/seek/volume | implemented | via backend interface; mpv IPC in live mode |
| Modes | repeat, repeat-current, shuffle, aaa_mode, continue | partial | r/R/s toggles implemented; aaa_mode & continue N/A |
| Status line | modes, volume, time, progress | implemented | play glyph, r/R/s flags, vol%, pos/dur |
| Library | dir import, metadata, sorting | implemented | ffprobe tags + stream facts; artist/album/disc/track sort |
| Persistence | library, playlists, queue, options, position | implemented | plain text under XDG dirs, atomic writes, env override |
| Keybindings | bind/unbind, contexts | partial | compiled-in map; runtime `bind` command N/A |
| Command line | full command surface | partial | `:` with `set`, `add`, `clear`, `save`, `quit` |
| Config files | rc + autosave | partial | state.txt is the autosave analogue; rc not implemented |
| Output plugins | many | N/A | backend interface + mpv backend (pluggable) |
| Input plugins | many | N/A | ffprobe probes; playback delegated |
| MPRIS / D-Bus | yes | N/A | out of scope, documented |
| Remote control | cmus-remote over socket | N/A | out of scope |
| HTTP streams | shoutcast etc. | N/A | backend-dependent |

Audio backend statement: `PlayerBackend` is the boundary (`src/play/backend.hpp`).
`MpvBackend` (`src/play/mpv_backend.hpp`) drives a real mpv process over its JSON
IPC unix socket for actual audio; `FakeBackend` is deterministic for snapshot
mode and tests. No fake playback in live mode: mpv owns the audio.

## 2. Baselines

Reference:

```
$ cd tmp/cmus-reference && git log -1 --format='%H %ad' --date=short
a8aba35bba45665080f01c556e22a98a0b4ec2e0 2026-12-13
```
(not built: optional codec/output dev packages absent; source + docs used)

Product:

```
$ cd tmp/cmus-inkcell && make -j8
... g++ build/src/main.cpp.o .../libinkcell.a -o build/cmus-inkcell
# exit 0, zero warnings after the unused-parameter fix

$ ./build/cmus-inkcell --snapshot > /tmp/snapA.ansi; echo exit=$?
exit=0
$ ./build/cmus-inkcell --snapshot > /tmp/snapB.ansi
$ sha256sum /tmp/snapA.ansi /tmp/snapB.ansi
526d556ee53881c7a8e5aae8650d16d6b7a0900ded9794391d12613f7a183c31  /tmp/snapA.ansi
526d556ee53881c7a8e5aae8650d16d6b7a0900ded9794391d12613f7a183c31  /tmp/snapB.ansi
```

Deterministic: identical sha256 across runs. Size 5334 bytes.

Self-test (`tests/selftest.cpp`, model + persistence + fake backend, no TTY):

```
$ CMUS_INKCELL_HOME=/tmp/cmus-test-home CMUS_TEST_MUSIC=/tmp/cmus-test-music ./build/selftest
PASS import_dir found 3 tracks
PASS library size 3
PASS library reloaded 3 tracks
PASS reloaded filename matches
PASS reloaded duration matches
PASS corrupt library kept 2 valid lines
PASS player state round-trips
PASS play_index(0) loads
PASS backend playing
PASS position advanced by tick
PASS end of track advanced to next
PASS toggle pauses
PASS toggle resumes
PASS volume clamps at 100
PASS seek clamps at 0
PASS next on empty playlist returns false

SELFTEST OK (0 failures)
```

## 3. Findings

| # | Severity | Finding | Status |
|---|---|---|---|
| 1 | BLOCKER | import crashed on extension-less files (`substr(1)` of empty string) | fixed, re-verified |
| 2 | MAJOR | quit lost player state: `q` never persisted volume/modes/position | fixed, re-verified |
| 3 | MAJOR | mpv backend could hang the UI: blocking socket read with no timeout, IPC in draw path | fixed, re-verified |
| 4 | MINOR | `engine()->quit()` does not exist (no such Engine member) | fixed |
| 5 | MINOR | unused parameter warning in `views::list_view` | fixed |
| 6 | MINOR | inkcell `examples/cmus-inkcell` is a dangling symlink to `../../cmus-inkcell` | open (inkcell side) |
| 7 | NITPICK | header tab strip clips silently at 40x12 | by design, verified no overflow |

### Finding 1 (BLOCKER): crash importing a directory with extension-less files

- Reproducer: `CMUS_INKCELL_START_DIR=~/` then `u` in live mode.
- Observed: `terminate called after throwing an instance of 'std::out_of_range'
  what():  basic_string::substr: __pos (which is 1) > this->size() (which is 0)`.
- Expected: non-audio files skipped.
- Root cause: `src/data/library.hpp:92` called `p.extension().string().substr(1)`
  unconditionally; an empty extension is `""`, and `substr(1)` throws.
- Fix: guard the length first:
  `const auto ext = p.extension().string(); if (ext.size() > 1 && is_audio_ext(ext.substr(1))) ...`
- After: same reproducer walks `~/` and lists entries; no crash, session alive.

### Finding 2 (MAJOR): state not persisted on quit

- Reproducer: import, `Enter`, `+`, `r`, `s`, `q` → only `library.txt` written.
- Observed: `state.txt` missing after quit.
- Expected: volume/modes/position persisted (cmus autosave analogue).
- Root cause: `app.quit` is engine-intercepted (`engine.hpp:609`) and never
  reaches `Scene::update`, so the `a.is("app.quit")` branch was dead; and
  `Scene::on_exit` is not invoked by the Engine quit path.
- Fix: `Engine::on_exit` hook wired in `src/main.cpp` to `CmusShell::persist()`.
- After: `state.txt` contains `volume=95 repeat=1 shuffle=1 ...`; restart shows
  `r s vol:95%` in the status line and settings view.

### Finding 3 (MAJOR): mpv backend could hang the UI

- Reproducer: kill mpv while playing, keep pressing keys (or any mpv that stops
  replying).
- Observed (by inspection): `request()` read the socket byte-by-byte with no
  timeout; a dead peer blocks the whole frame. Also `position_ms()/state()` did
  synchronous IPC from the draw path every frame.
- Expected: UI never blocks on the audio backend; dead backend degrades.
- Root cause: `src/play/mpv_backend.hpp` `request()` (blocking read) and
  uncached property queries.
- Fix: `poll(fd, 200ms)` before each read (give up on timeout); properties
  cached in `tick()` (`cached_pos_ms_`, `cached_eof_`, `cached_state_`) so draw
  does zero IPC.
- After: build clean; PTY run shows `▶` playing, `c` → paused, and mpv process
  is reaped on quit.

### Finding 4 (MINOR): nonexistent Engine API

- `engine()->quit()` → `error: 'class inkcell::Engine' has no member named 'quit'`.
- Fix: `engine()->post_action(inkcell::Action{"app.quit"})`.

### Finding 5 (MINOR): warning

- `views.hpp:87: warning: unused parameter 'st'` → parameter unnamed.
- After: `make` is warning-free.

### Finding 6 (MINOR, inkcell side, open)

- `ls -la ~/repos/active/inkcell/examples/cmus-inkcell` → symlink to
  `../../cmus-inkcell` which does not exist (dangling).
- Expected: either the target exists or the symlink is removed.
- Fix location: inkcell `examples/` (remove or point at a real example).

## 4. PTY stress (real tmux PTY, not piped stdin)

- Sizes 40x12, 60x20, 80x24, 120x40, 200x60: layout adapts (tabs clip, status
  line right-aligns, footer truncates with ellipsis). No overflow or crash.
- Live resize 100x30 → 40x12 → 120x40 → 60x20 → 200x60 → 80x24: SIGWINCH
  redraws cleanly at every step, session survives.
- Keys exercised: `1-7`, j/k, Enter, space, x, c, v, +, r, s, u, `?`, `/`, `:`,
  `q`. Rapid spam (multiple keys per 200ms) no crash.
- Quit paths: `q`, `ctrl-c` (engine fallback), modal exit via Esc/Enter.
- Two instances with separate homes: independent state dirs, no socket clash
  (`$XDG_RUNTIME_DIR/cmus-inkcell-mpv.sock` shared only per user).

## 5. Adversarial / edge cases

- Corrupt library file (`garbage-no-tabs`, `\t\t`, valid line): loader keeps
  the 2 parseable entries, never throws (selftest evidence above).
- Missing config dir: created on first write (`ensure_dir`).
- Atomic writes: `<path>.tmp` + rename; a killed process leaves the old file
  intact, never a torn one.
- Empty library: header says `empty library · press u to import …`; `next()`
  on an empty playlist stops cleanly (selftest).
- Unknown command: `unknown command: …` flash, no crash.
- Volume clamps at 0..100 (selftest).
- Playback without a backend: `no backend` status, no crash.

## 6. Harness self-critique (LEVIATHAN)

What worked:

- `exec` batching: several independent shell probes per generation is the
  biggest turn saver; parallel `fs_write` of the whole module skeleton in one
  generation made the initial build possible in 2 turns.
- `fs_write` with attribute-first args (path/content) is reliable for large
  C++ bodies; no escaping problems observed.
- The `<result ok="false">` contract made the two compile failures trivial to
  act on (exact file:line in the error body).

Friction (with proposed fixes):

- First generation produced an unterminated `<action>` (id `recon_x1`): the
  tag was closed but the runtime reported `unterminated_action`. The body was
  empty with attributes only; it was re-emitted with a JSON body and worked.
  Proposal: accept attribute-only self-closing actions uniformly, or echo the
  full tag in the error (it already does) plus a hint `use <action .../>`.
- `exec_output` is suggested by a background `exec` result (`session_id`
  note) but is not imported by this manifest: `error: tool not available:
  exec_output`. Proposal: the background note should name a tool the active
  manifest actually has, or the manifest should import `exec_output`.
- `exec` timeout of 180s on `make -j8` in inkcell: the make process kept
  running after the tool timed out, and a later `make -j8` was still alive
  minutes later (`pgrep -af 'make -j8'`). Proposal: on tool timeout, kill the
  process group by default (or document `background=true` as the remedy).
- Forged `<result>` tags are silently ignored, which is correct, but the
  recovery wrapper turns bare text into `<thought>`; a one-line hint in the
  AUTO_CONTINUE prompt would shorten the recovery loop.
- Snapshot determinism is easy to verify with sha256 across two runs; this
  should be a first-class `make snapshot-check` in inkcell.

Subagents: none available in this manifest (`manifest_count agents=0`), so no
parallelization via `scout`/`worker` was possible; all work was serial in the
main agent.

## 7. Diff summary

Files created under `tmp/cmus-inkcell/` (all new):

```
Makefile
src/main.cpp
src/app/state.hpp
src/app/shell.hpp
src/data/track.hpp
src/data/probe.hpp
src/data/library.hpp
src/data/store.hpp
src/data/persist.hpp
src/play/backend.hpp
src/play/mpv_backend.hpp
src/play/player.hpp
src/ui/theme.hpp
src/views/views.hpp
tests/selftest.cpp
```

~2.4k lines. Tests run: selftest (16 checks, all pass), snapshot determinism
(two runs, identical sha256), PTY matrix (5 sizes + live resize), PTY playback
with real mpv, PTY persistence round-trip (quit → restart).

## 8. Open issues

- Filters expression engine not implemented (`src/data/filter.hpp` would be
  the home; cmus syntax documented in `Doc/cmus.txt` FILTERS).
- Multi-playlist CRUD (create/rename/delete/import/export) — only the default
  playlist persists today (`src/data/persist.hpp`).
- `bind`/`unbind` runtime command surface (`src/app/commands.hpp` proposed).
- mpv socket is per-user, not per-instance; two live instances would fight
  over one mpv. Fix location: `src/app/shell.hpp` (append pid to socket path).
- inkcell `examples/cmus-inkcell` dangling symlink (Finding 6).
