# Compaction & Filtering — Trust Plan

Status: complete (2026-12-12) — see TODO.md §1 and this plan for the design/decisions.
Scope: `src/economy/compaction.hpp`, `CompactionConfig` / `TrimConfig`
(`src/core/types.hpp`), `Agent::applyCtxEconomyInPlace` (`src/core/agent_prompts.cpp`),
`resolveHistoryWindowStart`, the ctx meter, and the manifest surface.

---

## 0. Why this plan exists

The harness can drop or silently truncate a source of truth and then present the
remainder as if it were intact. That is the single most expensive failure mode a
protocol harness can have: the model is not lying, it is reasoning confidently
from a context the harness quietly damaged. Everything below exists to make
context loss **truthful, visible, recoverable and testable**.

Three mechanisms currently cause that damage:

1. **Silent truncation.** `transformLine` cuts a body to `truncateChars`
   (manifests use 1200 for action/result) with no in-content marker. A cut
   command output reads as a complete one.
2. **Unprotected sources.** `never_drop` defaults to `pin`/`open_ask` only.
   File reads, command output and error results are droppable by tail policy.
3. **Content-blind accounting.** The `[COMPACTED]` note reports counts
   ("dropped 14, kept 22"), so the model cannot know *what* it no longer has.

Plus one policy hole: `compactHistory` applies keep-policies only for
`user/parent/agent/system/other`. `action`, `result`, `response` are never
consulted in the keep phase, so a manifest that asks to keep results does not
get them kept.

---

## 1. Design principles (binding)

- **P1 — Nothing disappears silently.** Every byte removed is either replaced by
  an explicit marker naming what left and how much, or the removal is refused.
- **P2 — Everything removed is recoverable.** Marker carries an address
  (archive path or artifact id). `context_peek` can bring it back.
- **P3 — Contiguity is preserved.** An `<action>` and its `<result>` are one
  unit. Never split a pair; never orphan a result.
- **P4 — User and parent instructions are inviolable.** Never dropped, never
  truncated, under any profile. No configuration may override this.
- **P5 — Policy is declarative and validated.** Unknown keys, unknown tags and
  impossible combinations fail loudly at manifest load, not silently at runtime.
- **P6 — Trim and compaction share semantics, differ only in cost.** Same
  protection classes, same marker vocabulary. Trim may not use an LLM; that is
  its only difference.
- **P7 — Every claim is measured.** "Saved tokens" must be a measured delta, not
  an estimate of an estimate.
- **P8 — Deterministic.** Same history + same config ⇒ byte-identical output.
  Required for replay, tests and cache stability.

---

## 2. Phase A — Correctness foundation (engine)

Blocks everything else. No policy work lands before A is green.

### A1. Full tag coverage in the keep phase
- A1.1 Add `action`, `result`, `response`, `thought` to the kinds iterated by
  `applyKind` in `compactHistory`.
- A1.2 Ensure `classifyLine` returns those kinds distinctly (today system lines
  collapse together; `transformLine` re-maps System→result by heuristic —
  that heuristic must become the classifier, once).
- A1.3 Map every `LineKind` to exactly one policy key with an explicit table;
  no implicit fallthrough to `defaultPolicy`.
- A1.4 Reject at load time any `tags:` key that is not a known kind.
- A1.5 Test: `result: {keep: all}` now survives tail overflow; `action: {keep: none}`
  actually removes actions.
- **Done when** a manifest's per-tag keep instruction is observable in output.

### A2. Visible elision markers
- A2.1 Introduce `marker.hpp` with one canonical vocabulary:
  - `…[elided 8.1KB of tool output — full body: <address>]`
  - `…[elided 42 lines — full body: <address>]`
  - `…[dropped: 6 thought blocks]` (only for genuinely droppable kinds)
- A2.2 `truncateBody` takes a kind + address and always emits a marker; a
  truncation without an address is a programming error (assert in debug).
- A2.3 Marker budget counts toward the line's post-transform length, so
  measured savings stay honest.
- A2.4 Never marker user or parent lines (P4).
- A2.5 Test: for each kind, truncation length + marker == reported length.
- **Done when** no code path can cut a body without a visible marker.

### A3. Source-of-truth protection class
- A3.1 Add `SourceClass`: `Instruction` (user/parent) · `Source` (file reads,
  command output, error results) · `Narrative` (agent prose, thoughts) ·
  `Chrome` (compaction notes, notices).
- A3.2 Classifier assigns a class per line, reusing `looksLikeErrorResult` +
  tool-kind metadata from the result body.
- A3.3 Protection levels per class: `Instruction`=never drop/never truncate;
  `Source`=never drop, may elide only with address; `Narrative`=drop-eligible;
  `Chrome`=regenerated, always droppable.
- A3.4 `never_drop` becomes an *additional* user list, not the mechanism.
- A3.5 Test matrix: each class × each profile must obey its level.
- **Done when** no profile can drop a `Source` line, and no profile can truncate
  an `Instruction`.

### A4. Action↔result pairing integrity
- A4.1 Parse action/result ids during classification (`#__auto_1` style).
- A4.2 Build pair groups; a keep decision applies to the group.
- A4.3 If a result is kept but its action was dropped, keep the action too (the
  result is meaningless without the call).
- A4.4 Emit a single paired marker when both elided.
- A4.5 Test: fuzz histories with interleaved sync/async ids; assert no orphan
  result, no orphan action whose result survived.
- **Done when** pairing is invariant under every profile and on repeated runs.

### A6. Idempotence and re-entrancy
- A6.1 Compacting an already-compacted history must be a no-op on markers
  (no marker stacking, no double counting).
- A6.2 Detect existing markers and treat them as `Chrome`.
- A6.3 Test: compact→compact→compact produces identical output after the first.
- **Done when** double compaction is byte-identical.

### A7. Measured accounting
- A7.1 `CompactResult` carries `bytesBefore`, `bytesAfter`,
  `tokensBeforeMeasured`, `tokensAfterMeasured`, `elidedByClass`,
  `droppedByClass`, `durationUs`.
- A7.2 All values measured on the real vectors, not extrapolated.
- A7.3 Note text derives from these numbers only (P7).
- **Done when** the harness can state exactly what it removed and what that was
  worth, with no estimation chain.

### A8. Archive completeness and atomicity
- A8.1 Every elided or dropped line is written to the archive before the
  compacted history replaces the original.
- A8.2 Write to temp + rename; never leave a partial archive.
- A8.3 Archive index file maps address → session, turn, kind, bytes.
- A8.4 If the archive write fails, **abort the compaction** (fail closed, keep
  the context). Losing context is recoverable; losing it unrecoverably is not.
- **Done when** killing the process mid-compaction cannot produce a marker with
  a dead address.

---

## 3. Phase B — Policy surface (manifest)

### B1. Separate "filter policy" from "compaction policy"
Today `compaction:` mixes retention policy, triggers and output mode, and
`trim:` secretly re-uses it. Split:

```yaml
compaction:
  enabled: true
  profile: balanced
  trigger: { context_pct: 0.65, turns: 15 }
  cooldown: { min_turns: 2, min_seconds: 30 }
  filter:                 # retention + elision, reusable by trim
    protect: [instruction, source]
    elide: { source: { max_chars: 1200, address: archive } }
    drop:  { narrative: { keep_last: 40 } }
    never_drop: [pin, open_ask]     # additive to the built-in classes
  output:
    mode: summarize_llm             # drop | summarize_rules | summarize_llm
    note: ledger                    # ledger | counts | none
  archive: { sink: artifact, format: markdown }
```

- B1.1 `FilterPolicy` extracted as its own struct, shared verbatim by
  `TrimConfig::asFilter()` and `CompactionConfig::filter`.
- B1.2 Legacy `policy:` / `tags:` keys keep working via translation.
- B1.3 `trim.filter` and `compaction.filter` accept the same block.
- **Done when** one policy definition drives both, with no adaptation layer that
  drops fields (today `asCompaction()` silently forces `summarize_rules`).

### B2. Profiles as data, not code
- B2.1 Move the five profiles into a table (`profiles.hpp`) with explicit
  fields, so adding a profile is data.
- B2.2 Each profile declares protect/elide/drop/output/archive.
- B2.3 Profile names validated at load; unknown name = hard error.
- **Done when** `aggressive` is readable as a row, not inferred from switch logic.

### B3. Validation and loud failure
- B3.1 Unknown key, unknown tag, unknown profile, negative budget → manifest
  load error with file + line.
- B3.2 Contradictions (e.g. `protect: [instruction]` + `drop: {instruction: …}`)
  → error.
- B3.3 `summarize_llm` either implemented or rejected with "not implemented yet".
- **Done when** no configuration error can become a silent runtime no-op.

### B4. Defaults that are safe
- B4.1 Default protect: `[instruction, source]`.
- B4.2 Default elide: source → 1200 chars + archive address.
- B4.3 Default archive sink: artifact; sink `none` refused when any elision
  class is enabled (P2).
- B4.4 Default note: ledger.
- **Done when** a manifest with no `filter:` block still behaves safely.

---

## 4. Phase C — Truthful summaries

### C1. Context ledger (replaces count-only note)
- C1.1 Emit a compact ledger block instead of `[COMPACTED] dropped 14 kept 22`:

```
<context_ledger>
  elided: 3 tool results (8.4KB) — recover with context_peek <addr>
  dropped: 6 thoughts, 2 agent notes
  intact: all user/parent instructions, all tool call ids
  oldest retained: turn 12
</context_ledger>
```

- C1.2 Ledger is machine-parseable and rendered specially in the chat.
- C1.3 Ledger is `Chrome`: regenerated, never itself elided.
- **Done when** the model can enumerate exactly what it is missing.

### C2. Retrieval path for elided bodies
- C2.1 `context_peek` accepts an archive address and returns the full body.
- C2.2 Advertise that capability in the ledger line.
- C2.3 Test: elide → peek → content matches original bytes.
- **Done when** P2 is true end-to-end, not just on disk.

### C3. summarize_llm (real summarization)
- C3.1 Summarizer call over the dropped slice only, with a hard token cap.
- C3.2 Summary replaces *narrative* content only; sources become pointers.
- C3.3 Failure falls back to `summarize_rules` and says so in the ledger.
- C3.4 Cost accounting surfaced in the metrics (it is a model call inside a
  context-saving operation — must be visible).
- **Done when** semantic compaction exists and is honest about its own cost.

---

## 5. Phase D — Observability

### D1. Per-compaction metrics
- D1.1 Structured record: trigger that fired, numbers from A7, classes affected,
  duration, archive address.
- D1.2 Persist beside the session for post-hoc analysis.
- **Done when** any compaction can be audited after the fact.

### D2. Operator surface
- D2.1 Footer shows compact badge with measured savings (already partly wired
  via `compactBadgeActive`; switch it to measured numbers).
- D2.2 A view listing compactions for the session, with addresses.
- **Done when** the operator can see what the harness did to their context.

### D3. Replay tooling
- D3.1 Rebuild a pre-compaction history from archive + retained lines.
- D3.2 Diff view: what the model saw before vs after.
- **Done when** any loss can be reproduced on a bench.

---

## 6. Phase E — Tests

### E1. Unit — invariants
- E1.1 Instruction never dropped/truncated (all profiles).
- E1.2 Source never dropped; elision always addressable.
- E1.3 Ordering preserved exactly.
- E1.4 Action/result pairing intact.
- E1.5 Idempotence.
- E1.6 Determinism (same input ⇒ same bytes).
- E1.7 Token delta measured and strictly decreasing when anything is removed.

### E2. Property / fuzz
- E2.1 Generator: random histories with realistic kinds, sizes, ids, pins,
  nested sub-agent blocks.
- E2.2 Assert the six invariants hold for 10k random cases × every profile.
- E2.3 Shrinking on failure so a counterexample is minimal.

### E3. Integration
- E3.1 Long live session (100+ turns, real tool output) with all profiles.
- E3.2 Assert: every file read performed during the session is either retained,
  elided-with-address, or explicitly listed in the ledger.
- E3.3 Assert: no turn's final answer references an address that does not exist.

### E4. Regression benches
- E4.1 `make test-compaction` gate in CI-style run.
- E4.2 Bench: compaction cost vs history size (must stay linear).
- E4.3 Bench: per-frame ctx-meter cost unaffected by marker growth.

---

## 7. Phase F — Migration

- F1.1 Translation of legacy `policy:`/`tags:` into `filter:` on load, with a
  one-line deprecation notice in the manifest diagnostics.
- F1.2 Default-protect change is opt-out via `protect: []`, documented as
  unsafe.
- F1.3 Existing manifests in `manifests/agents/**` audited: for each, state what
  its effective protection is. Fix any that would have dropped sources.
- F1.4 `manifests/PLANNED.md` entries closed as each phase lands.

---

## 8. Decisions to lock before code (operator input wanted)

1. **Marker style**: inline per line (proposed) vs a single ledger block only.
   Inline is more truthful per-line; ledger is quieter. Proposal: both — inline
   marker + ledger summary.
2. **Address form**: archive file path vs artifact id vs `ctx://` scheme.
   Proposal: `ctx://<session>/<n>` resolved by `context_peek`, backed by archive.
3. **May compaction ever drop a user turn?** Proposal: never (P4), no override.
4. **Archive sink default**: artifact vs file. Affects portability of sessions.
5. **Does trim inherit `filter:` by default** or only when explicitly declared?
   Proposal: inherit protection classes, not budgets.

---

## 9. Ordering and dependencies

```
A1 ─┬─ A2 ─┬─ A3 ─┬─ A4 ─┬─ A6 ─┬─ A7 ─┬─ A8 ─── B1 ─┬─ B2 ─┬─ B3 ─┬─ B4
    │      │      │      │      │      │            │      │      │
    └──────┴──────┴──────┘      │      │            └──────┴──────┘
                                │      └── E1/E2 (invariant gate, per phase)
                                └── C1 (ledger) ─ C2 (peek) ─ C3 (llm summary)
                                                      └── D1 ─ D2 ─ D3
```

Ship order: **A1 → A2 → A3 → A4 → A6 → A7 → A8 → E1/E2 → C1 → C2 → B1..B4 →
C3 → D1..D3 → F1..F4**.

Rationale: correctness and the invariant gate (E1/E2) land before any policy
surface, so later policy work cannot regress truthfulness. `C1/C2` come before
the schema split because the ledger is what makes any policy change auditable.

---

## 10. Definition of done for the whole plan

- No profile can produce a history where a source of truth is absent and the
  model cannot tell.
- Every removed byte is addressable and recoverable via `context_peek`.
- Unknown or contradictory policy is a load-time error.
- `make test-compaction` covers all six invariants with property tests.
- Trim and compaction share one `FilterPolicy` with no field-dropping adapter.
- One real long session demonstrably shows: same answers under `aggressive` as
  under `none` on tasks that need the sources.

---

## 11. Progress log

| Item | State | Evidence |
|------|-------|----------|
| A1 result/response keep | **done** | `result:{keep:all}` protects System lines; asserted in `make test-compaction` |
| A1.3/A1.4 kind→policy table, load-time tag validation | pending | still implicit fallthrough + unvalidated tag keys |
| A2.1 elision marker w/ sizes | **done** | `…[elided 8.1KB of 9.1KB]` |
| A2.2/A2.3/A2.4 marker discipline | partial | marker emitted, address + debug assert + budget accounting pending |
| A3.3 Instruction inviolable | **done** | User/Parent protected before tag policy; gate asserts it |
| A3 source class for *Source*/*Narrative*/*Chrome* | partial | error results protected; explicit `SourceClass` enum pending |
| A3.4 never_drop demoted to additive | pending | |
| A4 action↔result pairing | **done** | id groups kept whole; `pairedRescued` measured |
| A6 idempotence | **done** | compact-twice byte-identical |
| A7 measured accounting | **done** | bytes/tokens before-after, elidedLines, pairedRescued |
| A8 archive atomicity + fail-closed | pending | last hole: a marker can point at a failed write |
| E1 gate | **partial (done)** | `make test-compaction`, 16 assertions |
| E2 property/fuzz | pending | |
| C1 context ledger | pending | note is still count-only |
| C2 ctx:// retrieval via context_peek | pending | |
| B1 filter/trigger split, shared with trim | pending | `asCompaction()` still drops fields |
| B2/B3/B4 profiles-as-data, loud validation, safe defaults | pending | |
| C3 real summarize_llm | pending | still aliased to rules |
| D1/D2/D3 observability + replay | pending | |
| F1..F4 migration + manifest audit | pending | |

Next up: **A8** (archive fail-closed), then **A1.3/A1.4**, **A3 SourceClass**,
then C1+C2 (ledger + retrieval) which is what makes the policy surface auditable.
