# ADR 0002 — leviathan is a fork of agent-lib-cpp

- **Status:** accepted
- **Date:** 2026-12-16
- **Supersedes:** [ADR 0001](0001-entry-strategy.md) decision 2 (source-free entry package)

## Context

ADR 0001 kept the competition repo source-free and pointed at
`agent-lib-cpp`. For the competition the public repo should build and run on
its own, and the entry should show the harness itself (technical execution)
rather than a thin wrapper around a separate repository.

The operator's direction: fork `agent-lib-cpp` for the competition entry and do
only an extremely minor cleanup — remove/leave out true AI slop and conflicting
signals, nothing more.

## Decision

1. `Trafexofive/leviathan` is a **fork** of
   `Trafexofive/agent-lib-cpp`, based on the active
   `feat/inkcell-agentshell` branch tip, merged with the competition scaffold
   (harness history preserved).
2. Root `README.md` is the competition entry README (Savant usage up front)
   merged with the harness documentation — one file, no duplicated READMEs.
3. Harness development still happens mostly in `agent-lib-cpp`; competition
   changes are synced into this fork for the public build. The fork stays
   public until winners are announced.
4. **Minor cleanup in the fork only:**
   - removed the tracked 24 MB test binary `tests/context_block_test`
     (build artifact; ignored from now on);
   - left out generated `tests/prompt-tests/runs/` outputs and internal
     `.artifacts/` session notes;
   - fixed conflicting/stale signals: `manifests/agents/default/agent.yml`
     summary model name, `docs/plans/COMPACTION_PLAN.md` status line, README
     references to non-existent files, and the harness prompt's
     thought-limit contradiction + typos in `manifests/harness/default.md`.
5. License: MIT at repo root covers the fork contents (the code is the
   author's own). SubQ Savant/Snap are third-party models, credited.

## Consequences

- Judges clone one repo and can build `cortex-mk3` (`make -j"$(nproc)" install`).
- Results record the fork commit SHA (and the upstream `agent-lib-cpp` SHA when
  synced).
- Syncing from `agent-lib-cpp` → `leviathan` is explicit; `.gitignore` and
  `README.md` conflicts are expected and resolved keeping the competition
  README + merged ignore list.
- Files intentionally excluded from the fork (`tests/context_block_test`,
  `tests/prompt-tests/runs/`, `.artifacts/`) stay available in
  `agent-lib-cpp` if ever needed.
