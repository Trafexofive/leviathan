# Review tickets — inkcell framework + calendar (2026-12-14)

Filed by the pi agent (cwd `~/repos/active/inkcell`) from specialized
Cortex manifest review passes run against the tree. **This file is
the ticket queue for the pi agent working in agent-lib-cpp** — pick
items from the top of each severity band.

Reviewers used:

- `coder` (architecture/taste) — framework files: `testing/snapshot.hpp`,
  `textarea.hpp` vim additions, `command_palette.hpp` draw rewrite.
- `coder-worker/reviewer` — calendar diff/risk pass.
- `tui-operator` — live calendar UX drive in tmux (palette, tracker, journal).
- `inkcell-builder` — self-review of its own grounding vs the tree.

Triage column is the filing agent's verdict after checking each
claim against the tree. "Fixed" items landed in inkcell commits
`7df62bc` (framework) — see git log there.

---

## META — agent/harness quality (the reviewers reviewing themselves)

| ID | Sev | Issue | Evidence |
|----|-----|-------|----------|
| M1 | major | `coder` repeatedly fails final-response emission: run 1 stopped with "Agent stopped without emitting `<response final="true">`"; run 2 emitted a bare `[response]` with mangled multi-line tickets. Suspect contributor: `prompt_building.runtime_capabilities.return_schemas: false` in `agents/coder/agent.yml`. | /tmp logs from 2026-12-14 session |
| M2 | major | `reviewer` (coder-worker) emitted *nothing* on its primary lane (`iceman-contributor-free`): immediate stop, zero thoughts. Its manifest lacks `completion_policy: promote` (qa/tui-operator have it and mostly survive). Works on `muse-ember-1.1-free` forced lane. | reviewer run 1 vs retry |
| M3 | minor | `reviewer`'s `git_diff` tool only returns working-tree diffs; committed-tranche review is impossible with it (self-reported by the agent). Add range support (`HEAD~8..HEAD`) or document the limit in the tool description. | reviewer ticket R2 |
| M4 | minor | `tui-operator` exhausts turn budget before synthesis (run 1: 8 iters, no tickets filed; run 2: filed but without the final tag). Free-lane drivers need earlier ticket-drafting or higher budgets for review tasks. | tuiop_review.txt |
| M5 | minor | Reviewer false positive: reported an uncommitted `CORTEX_KEYLOG` hook in inkcell `engine.hpp:580` doing per-keypress `fopen`. **Not reproducible**: `rg KEYLOG` clean tree-wide, `engine.hpp` unmodified in WT, no such hook in history. Likely misattributed diff from the wrong repo/cwd. | verified by filing agent |

## FRAMEWORK — command_palette / snapshot (coder pass)

Fixed in inkcell `7df62bc` (validated by filing agent):

| ID | Sev | Ticket | Verdict |
|----|-----|--------|---------|
| F3 | high | Scroll window counted items, not rendered rows — category headers could push the selection off-screen | FIXED (row-based window) |
| F4 | medium | `dim_overlay()` painted before the too-small early return | FIXED (size check first) |
| F1a | high | Virtual `draw()` discarded the passed `Theme&`, member `theme_` won | FIXED (draw-time theme authoritative) |
| F5 | medium | `command(Command)` accepted invisible commands while `commands()`/`registry()` filter them | FIXED (visibility parity) |
| F10 | medium | Tier-3 fuzzy subsequence matched across concatenated field boundaries (spurious hits) | FIXED (per-field subsequence) |
| S1 | medium | snapshot `keyChar`/`keyText`/`keyCtrl` populate different KeyEvent fields inconsistently | FIXED (keyText mirrors `ch`; contract documented) |
| S2 | medium | `renderWidget()` hard-coded focused state, no WidgetState param | FIXED (optional param) |
| S3 | medium | No dimension validation in render helpers | FIXED (clamped ≥1) |
| S4 | medium | `matchesGolden` exact-match brittle (trailing newline/space) | FIXED (normalized compare) |

Still open (valid, deferred):

| ID | Sev | Ticket | Suggested fix |
|----|-----|--------|---------------|
| F1 | high | `CommandPaletteState` and `CommandPalette` duplicate query/selection/filtering; State searches the registry (substring, unranked) while draw ranks — the same index can select different commands | One ranked implementation in `command.hpp` (`searchRanked` with tiers); State and widget both consume it |
| F6 | medium | `theme(const Theme&)` stores a borrowed raw pointer, no lifetime contract | Store by value, or document lifetime; draw-time theme now authoritative (F1a) reduces exposure |
| F7 | medium | Labels always truncated to `body.w - 14` even without shortcuts; long shortcuts silently dropped | Compute label width from actual shortcut width |
| F8 | medium | Disabled commands can be the selected/active row | Either skip disabled during selection or render distinctly non-selectable (calendar palette already flashes the reason on Enter) |
| F9 | medium | `lowerOf`/`tierOf` are byte-wise ASCII despite display-width-aware rendering elsewhere | Unicode-aware casing via `inkcell/text.hpp` helpers, or document ASCII-only explicitly |
| F11 | medium | `rankedMatches()` runs every draw: allocates + lowercases a haystack per command, hand-written insertion sort | Cache keyed by query/commands version; `std::stable_sort` |
| F12 | low | Query truncated independent of count width (count can overwrite query); no caret; `selected_` sentinel tri-state (-1/0/clamped) | Measure count width first; render caret when focused; one sentinel convention |

## REVIEWER pass (calendar diff/risk)

| ID | Sev | Ticket | Verdict |
|----|-----|--------|---------|
| R1 | P1→invalid | `CORTEX_KEYLOG` hook in `engine.hpp:580`, per-keypress fopen/fprintf | **Not reproduced** — no KEYLOG anywhere in tree/history; WT clean. See M5. |
| R2 | P2→meta | Reviewer could not inspect committed calendar diffs (tooling limit) | Filed as M3 |

## TUI-OPERATOR pass (live calendar UX; muse-ember, tmux evidence)

| ID | Sev | Ticket | Verdict |
|----|-----|--------|---------|
| U1 | medium | Enter on a notebook subject with no links/observations gives almost no visible feedback (flash only, row marker unchanged, detail pane stays blank) | VALID — subject Enter needs a visible scaffold or explicit "nothing to jump to" state |
| U2 | medium | Tracker inspector hint truncates mid-word: `o observation · L link · e e…` at 120×38 | VALID — shorten hint strings or truncate at word boundaries in the inspector |
| U3 | low | Disabled palette rows have no `[disabled]` marker in plain text; reasons truncate at `box.w/3` | PARTIAL — rows are italic with amber reason (invisible in plain captures); reason truncation real |
| U4 | low | Footer advertises `p` (Pomodoro) but not Ctrl-P; palette discoverability relies on docs | VALID minor — consider footer hint or first-run hint |
| U5 | — | "Ctrl-P unreliable", "query polluted to `timp`/`timptim`", "ranking is grouping not relevance" | Operator-process artifacts (keys sent while palette closed; retyped queries). Ranking evidence actually shows tier order working; cross-field subsequence noise already fixed as F10. No product action. |

Note: the operator's Enter test hit a *subject* row, not a counter —
the counter drill-in (heatmap/history) was not actually exercised in
that run. Re-drive with a counter selected for heatmap evidence.

## BUILDER SELF-REVIEW (inkcell-builder grounding vs tree)

Fixed in this tranche (agent-lib-cpp commits for the manifest):

| ID | Sev | Ticket | Verdict |
|----|-----|--------|---------|
| B1 | minor | system.md skill-path text pointed at a nonexistent relative path | FIXED (full manifests-relative path) |
| B2 | minor | Canon docs paths wrong (`docs/ARCHITECTURE.md`, `docs/COOKBOOK.md`) | FIXED (`docs/reference/…`, `docs/guides/…`; both verified to exist) |
| B3 | minor | tower-of-babel called a "(submodule)" — it is a nested `.git` checkout, no `.gitmodules` mapping | FIXED (wording in system.md/README/gates skill) |
| B4 | — | "calendar_shell.hpp missing from tree" | FALSE POSITIVE — agent's `find` maxdepth missed it; file exists (~8k lines). Evidence-discipline note for the builder's own reviews. |

Confirmed accurate by the self-review: repo map, calendar layout,
Makefile targets, install destinations, off-limits trees,
snapshot-harness existence, platform module layout.

---

## Recommended order for the agent-lib-cpp pi agent

1. **M1/M2** — harness compliance: these tax every future review pass.
   (`return_schemas: false` audit + `completion_policy: promote` on
   reviewer; consider it on coder too.)
2. **F1** — unify ranked search (framework coherence; unblocks F2-class bugs).
3. **U1/U2** — calendar UX paper cuts (in the inkcell repo, not here).
4. **F6/F11** — palette widget lifetime/perf hygiene when next touched.
5. **M3** — git_diff range support for reviewers.
