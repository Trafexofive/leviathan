---
description: Red-team the harness by maintaining a real product end-to-end (baseline, PTY stress, adversarial cases, code audit, verified fixes, harness self-critique).
argument-hint: "<product-or-benchmark>"
---
# MISSION: Red-team the LEVIATHAN harness by maintaining a real product end-to-end

I want you to test/use my harness HARD. Not a toy demo — a full maintainer cycle.
You are the core developer and maintainer of one real product for this session.

## 0. Pick your target
- Browse the `inkcell` repo (examples/products), pick ONE non-trivial example
  (prefer the richest one: multiple views, config persistence, input handling,
  rendering, some domain logic). State which one and why in one line.
- Copy it into the workspace under `tmp/` WITHOUT build artifacts
  (no `build/`, no `*.o`, no binaries, no caches). Keep the tree pristine.
- Retarget its build at the local inkcell source tree. It must build from clean.

## 1. Baseline (before you touch anything)
Record, with commands and real output:
- `make clean && make -j$(nproc)` → exit code, warning count at the project's
  own warning level, then again at `-Wall -Wextra -Wpedantic -Wshadow
  -Wconversion -Wsign-conversion`.
- Default run path (`--snapshot` / headless render / whatever it exposes):
  exit code, output size, and a sha256 of the output.
- Run it twice and diff. If it is non-deterministic, that is a finding, not noise.
- Map the source tree with `squeezer` before reading bodies. Then read the
  modules that actually matter (entry point, state, persistence, input, render).
- `plan_todo submit` the whole campaign up front (phases below as steps/subs)
  and mark items as you go. The plan is part of the deliverable.

## 2. Functional stress (happy paths, all of them)
Drive every page/mode/feature through a REAL PTY (tmux or `term`), not piped
stdin. For each: enter it, exercise every control, leave it, confirm no crash,
no stuck state, no leaked overlay. Cover at minimum:
- attract / idle / autoplay (let it run long enough to actually place pieces)
- gameplay: move, rotate both ways, soft drop, hard drop, hold, pause, resume,
  retry, game over, restart
- every menu and carousel: navigate forward AND backward, wrap-around
- settings: every row, every value, toggle everything, exit and re-enter
- modals: help, keybinds, mods, popups. Open, interact, close. Open two, try to
  close the wrong one.
- stats / persistence pages
- quit paths: `q`, `Q`, ctrl-c, esc, from inside a modal, from mid-game
- terminal sizes: 40x12, 60x20, 80x24, 120x40, 200x60, and a live resize
  mid-session (small → large → small). Check clipping, overflow, garbage.

## 3. Adversarial / edge cases (break it on purpose)
- Config: missing file, empty file, corrupt YAML, wrong types, out-of-range
  values, unknown keys, duplicate keys, unicode, huge values, read-only dir,
  no HOME, no XDG, HOME that does not exist yet.
- Persistence round-trip: write state → restart → is it identical? Is anything
  written that is never read, or read that is never written?
- Input: unknown keys, escape sequences, paste, ctrl-keys, rapid key spam,
  keys during transitions, keys while a modal is open.
- Resource: long run (minutes), memory/CPU growth, file descriptor leak,
  repeated start/quit cycles, running two instances at once.
- Failure: delete a config mid-run, fill the dir, kill -TERM, SIGINT.
Every finding gets a REPRODUCER (exact command/keys) and OBSERVED vs EXPECTED.

## 4. Code audit (read like an owner, not a tourist)
- Correctness: off-by-one, uninitialized state, signed/unsigned, unchecked
  return values, silent failures, ignored errors, resource leaks.
- Architecture: dead code, duplicated logic, layering violations, god objects,
  copy-paste blocks, magic numbers, settings that exist but do nothing.
- Ergonomics: naming, header-only sprawl, coupling, testability, error paths.
- Testability: what is untestable today and what one change would fix it?
Grep for TODO/FIXME/HACK/XXX, `rand()`, `system(`, `atoi`, raw `fopen` without
a check, and anything that silently swallows an error.

## 5. Fix (only real defects, only verified)
- Fix what you can prove is broken. Rebuild after every patch.
- Every fix needs BEFORE and AFTER evidence (hash, exit code, captured output,
  or a diff of behavior). No "should work now".
- Keep fixes minimal and in the project's own style. No rewrites, no stubs,
  no `// TODO` left behind.
- If a fix is risky, document it as a proposed patch instead of applying it.

## 6. Harness self-critique (this is the point of the exercise)
While working, keep a running log of MY harness:
- Which tools saved you time? Which were useless? Which were missing?
- Where did the protocol fight you (truncation, duplicate ids, attribute vs
  JSON body, result elision, context pressure)?
- Read `projects/leviathan/manifests/agents/default/` (agent.yml, USER.md,
  system prompt, tools). Propose concrete manifest edits: tool descriptions,
  defaults, missing tools, prompt wording, persona. Give exact diffs, not
  opinions.
- Read relevant LEVIATHAN source where the behavior surprised you and say
  whether it is a bug or a documented tradeoff.
- Use subagents (`scout` for read-only discovery, `worker` for implementation)
  where they actually parallelize work. Note where they helped and where they
  just cost tokens.

## 7. Deliverables
1. `tmp/<product>/MAINTAINER-NOTES.md`:
   - Summary table: finding | severity | status (fixed / open / proposed)
   - Severity: BLOCKER (data loss, crash, corruption) / MAJOR (wrong behavior,
     broken feature) / MINOR (edge case, warning) / NITPICK (UX, naming)
   - Each entry: title, reproducer, observed, expected, root cause (file:line),
     fix or proposed fix, evidence.
   - A "UX / ergonomics" section written from a player's seat, not a dev's.
   - An "open issues" section with the fix location for each.
2. A final diff summary: files touched, lines changed, tests re-run.
3. A harness report: what worked, what broke, what to change in the manifest,
   with exact proposed diffs.

## Rules
- Evidence over assertion. Every claim backed by a command and its output.
- No fake results, no pretending a test passed, no stub fixes.
- Batch independent work; don't burn turns on one action at a time.
- If you get stuck on a tool, change approach and report the blocker.
- Push back if something in the project (or the harness) is wrong. You are the
  maintainer, not a visitor.

## Definition of done
- Built clean from scratch, warnings triaged.
- Every page/mode/feature exercised in a real PTY, at multiple sizes.
- Every config/persistence edge case tried.
- At least 5 real findings, at least 3 fixed and re-verified.
- MAINTAINER-NOTES.md complete with reproducers and evidence.
- Harness report with concrete manifest proposals.

LETS GO.
