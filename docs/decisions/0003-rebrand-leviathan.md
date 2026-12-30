# ADR 0003 — Rebrand: LEVIATHAN (MK4 generation)

- **Status:** accepted
- **Date:** 2026-12-16

## Context

The competition entry repo was created as `Trafexofive/cortex-4m` ("CORTEX 4M")
and forked from `agent-lib-cpp` (ADR 0002). The operator chose **Leviathan**
as the harness name for the next generation (MK4), ahead of the planned MK4
work — full rebrand now while the entry is still young.

## Decision

1. **Project / harness brand = LEVIATHAN** ("the uncompacted agent harness for
   SubQ Savant"). Competition entry project name: **LEVIATHAN**.
2. **Repo renamed** `Trafexofive/cortex-4m` → **`Trafexofive/leviathan`**;
   local path `substrate/projects/leviathan/`.
3. **Docs/README/entry text** use LEVIATHAN throughout. The runtime section
   still documents the actual current binary name (`cortex-mk3`) truthfully.
4. **Staged code rebrand:** the C++ runtime (source namespaces, binary build
   target, manifests) keeps the CORTEX MK3 / `cortex-mk3` identifiers for the
   competition window; `make install` additionally links
   `leviathan → cortex-mk3` so the new CLI name works today. Full identifier
   rename lands with the MK4 refactor after the contest (deadline 2026-12-18).
5. Competition project name field: **LEVIATHAN**; short description updated
   (same thesis, new name).

## Consequences

- All repo links in docs/launch drafts point at `Trafexofive/leviathan`.
- Judges see the LEVIATHAN name; running `leviathan` or `cortex-mk3` both work.
- `agent-lib-cpp` keeps its repo name and history; its `docs/contest/CONTEXTMAXXING.md`
  pointer records the LEVIATHAN fork name.
- Old name ("CORTEX 4M" / repo cortex-4m) is only historical in ADR 0001–0002.
