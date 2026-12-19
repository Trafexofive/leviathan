# Bench — cmus reinvent on INKCELL (live LEVIATHAN run)

- Date: 2026-12-18 ~14:52–15:15 UTC
- Agent manifest: `evals/contextmax-agent/agent.yml` (SubQ Savant 4M, trim/compaction disabled)
- Session: `leviathan-1797605546947` — **149 turns**, ~**22m42s** wall, exit 0
- Prompt: `manifests/prompts/bench/cmus-reinvent.md`
- Output: `tmp/cmus-inkcell/` (~1,775 lines C++17 across src/ + tests) and `tmp/cmus-reference/` (upstream cmus clone, pinned `a8aba35…` 2026-12-13)
- Full agent-written notes: [`BENCH_CMUS_NOTES.md`](BENCH_CMUS_NOTES.md)

## Result
- Built `tmp/cmus-inkcell/build/cmus-inkcell` warning-free against local inkcell.
- **8 views** (library, sorted, playlist, queue, browser, filters, settings, help), status line, `:` command line, `/` incremental search, marks, queue, modes r/R/s, volume/seek.
- **Real playback**: `MpvBackend` over mpv JSON IPC in live mode; `FakeBackend` deterministic for snapshot/tests. Live PTY playback/pause verified in tmux.
- **Persistence**: library, playlist, queue, state under XDG dirs (`CMUS_INKCELL_HOME` override), atomic writes, corrupt-file tolerance; quit→restart round-trip verified.
- Deterministic snapshot: sha256 `526d556ee53881c7a8e5aae8650d16d6b7a0900ded9794391d12613f7a183c31` across runs (5,334B).
- Self-test **16/16 PASS** (`tests/selftest.cpp`, model + persistence + fake backend).
- Clean-room boundary documented (cmus reference used for behavior/docs only, no code copied).

## Bugs the run found and fixed while maintaining the product
1. BLOCKER: import crashed on extension-less files (`src/data/library.hpp:92`) — fixed.
2. MAJOR: quit lost player state because `app.quit` is engine-intercepted — wired `Engine::on_exit` → `persist()`.
3. MAJOR: mpv backend blocking socket read in draw path could hang UI — `poll()` timeout + tick property cache.
4-5. MINOR: nonexistent `Engine::quit`, unused-parameter warning — fixed.
6. MINOR open (inkcell side): `examples/cmus-inkcell` dangling symlink.

## Harness observations (from CMUS-REINVENT-NOTES)
- Attribute-only text action triggered "unterminated" error in one early exec call (recovered).
- Contextmax agent completed 149 turns without compaction/stoppage; session persisted (fix landed before run).
- Full project remains in `tmp/cmus-inkcell` (untracked by design); notes copied here.

## Caveats
- Clean-room partial feature matrix: filter expressions, runtime bind, multiple playlists, rc files, MPRIS out of scope (documented in notes).
- One 149-turn campaign; no repeated benchmark averaging yet.

## Run r4 — 2026-12-19, after the prompt-cache fix (b9573ea) and SubQ prompt_cache_key (4b93bd0)

Same prompt (`manifests/prompts/bench/cmus-reinvent.md`, output dir swapped to `tmp/cmus-r4/`), same agent
(`evals/contextmax-agent/agent.yml`), SubQ, headless, `--iterations 250`.

| | r1 (2026-12-18) | r4 (2026-12-19) |
|---|---|---|
| model calls | 149 | 51 |
| wall | 22m42s | 27m49s (02:41:09 → 03:08:58 UTC) |
| product | ~1,775 lines | 3,819 lines (`chime`) |
| self-tests | 16/16 | 74/74 (`make test`, re-run by the orchestrator) |
| deterministic snapshot | yes | yes (sha256 `fbd20dda…`, identical across 2 runs) |
| cache hit:miss | not measured | 16:1, 94.6% of prompt tokens cached |

Cache misses: call 1 (cold), call 12 (only the ~8k system prefix reused: a transcript change, not yet traced),
call 15 (provider-side drop to 0 despite the session key). Hit = cached ≥ 90% of the previous call's prompt.
Product rebuilt with 0 warnings by the orchestrator. One run; no averaging yet.
