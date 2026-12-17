# Session analysis — substrate-1797536648089 (2026-12-17 19:44–19:49 UTC)

Artifact: `.leviathan/sessions/substrate-1797536648089.json`
Agent: default · provider opencode-go · model deepseek-v4.1-flash
Prompt: "test/use my harness HARD … pick an inkcell example, copy it, be core maintainer"

## What happened (evidence)

- 28 records / 40 UI rows.
- The agent actually made progress:
  - explored inkcell, picked `examples/markdown-buddy`,
  - copied to `/home/mlamkadm/repos/active/substrate/tmp/mdbuddy-maintain`,
  - built it (`build2` 28.8s), read `src/main.cpp`,
  - ran `./mdbuddy --help`, snapshot/tests and a preview-diff/stress batch
    (`run1` 28s/11,215B, `run2` 50.4s/1,043B).
- Autonomous continuation fired as designed on empty/thought-only generations:
  `AUTO_CONTINUE` at iterations 21, 22, 23, 24, then a refired mission prompt.
- Then iteration 25 hit `stream stall: no bytes for 45s` after 9 primary
  attempts. The stream error path emitted `emit.finish("provider_error")` and a
  fake final response (`⚠ Upstream network/HTTP failure… Retry suppressed…`),
  which surfaced as the turn's final response. Operator cancelled at iteration
  26.
- Compaction elided context: `run1` result header says `bytes="11215"` but the
  history copy was trimmed to 996 bytes (`…[elided 10.1KB of 11.0KB]`) because
  the default manifest compacts at `context_tokens: 30k` while the model window
  shown in the footer was 1.0M.
- Minor: result timeline kept full 10.7KB while session history record was
  elided — expected archive_first but surprising in a long-horizon run.

## Root causes / fixes

1. **Stoppage on provider/stream failure in autonomous mode** — FIXED
   (`src/core/loop/stream.cpp`): when `runtime.mode=autonomous` and the catch
   reaches TerminalFail (including stall after an action executed), the stream
   no longer calls `emit.finish("provider_error")` or writes a fake final.
   It emits `AUTO_CONTINUE` + `autonomous_retry` harness note, sleeps a bounded
   backoff, keeps executed results, and returns to the run loop so the next
   generation continues. Operator cancel/SIGTERM and budget cap still stop.
   Test added: `completion_policy_test` FailOnceProvider recovers on next
   generation (31/31 pass).
2. **Action metadata leniency** — earlier fixed: missing name/id no longer emits
   protocol_error; exec inferred from command; self-closing attr actions work.
3. **Rendering raw XML** — earlier fixed: `<command>/<cwd>/<parameter>` bodies
   render as YAML/clean text in PrettyJson/Yaml modes.
4. **Context elision at 30k (open recommendation)**: default manifest sets
   `runtime.compaction.trigger.context_tokens: 30k` + `trim.tail.cap: 1700`
   while main model window is ~1M; long-horizon tool outputs (11KB) get elided
   early. Recommend raising trigger (e.g. 200k–400k) or using a contextmax
   profile for long-horizon missions; archive_first preserves ctx:// refs but
   model sees elided body unless it calls context_peek. Operator decision.

## Success criteria going forward

- No autonomous turn ends on provider error/stall; only explicit final,
  operator stop, or money cap.
- Tool result bytes visible in history match result metadata unless a
  configured economy trigger explicitly elides them (and elision is reported).
- Session analyzer tool (`context_analyze`) can audit raw session dumps.
