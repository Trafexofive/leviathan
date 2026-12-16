# ADR 0001 — Entry strategy: separate public package, harness development stays in agent-lib-cpp

- **Status:** accepted; decision 2 superseded by [ADR 0002](0002-fork-agent-lib-cpp.md)
- **Date:** 2026-12-15
- **Context:** SubQ Contextmaxxing Competition (deadline 2026-12-18 23:59 PT)
- **Note (2026-12-16):** the competition repo is now a fork of `agent-lib-cpp`
  carrying the harness source; see ADR 0002. Decisions 1, 3 and 4 stand.

## Context

The operator already owns a mature harness — CORTEX MK3 (`cortex-mk3` in
`Trafexofive/agent-lib-cpp`): XML containment protocol, providers, tools,
sub-agents, sessions, compaction economy, inkcell TUI. The competition requires
a public repo whose README explains how Savant is used, and rewards a project
that *depends* on long-context in one request.

Two options were on the table: fork/copy the harness into a new competition
repo, or keep developing the harness where it lives and make the competition
repo the entry package.

## Decision

1. **Harness development stays in `agent-lib-cpp`.** Savant provider row,
   `contextmax` mode, Snap decision layer, manifests, tests — all land there.
   This aligns with the operator's goal: an unreasonably good daily-driver
   harness that also competes.
2. **New public repo `Trafexofive/leviathan`** (located at
   `substrate/projects/leviathan/`) is the competition entry package: thesis,
   scenarios, eval runners, baselines, measurements, demo captures, launch and
   submission text. It does not fork harness source; it credits and pins
   `agent-lib-cpp`.
3. **Model roles.** SubQ Savant (`subq-savant-1.4`) does all long-context work
   in one request (repo, agent lifetime, corpus). SubQ Snap (`subq-snap-1.3`)
   is the runtime decision layer (typed probabilities: turn gate, loop/stall,
   approval, dispatch, eval judge). Other models only for non-long-context side
   work.
4. **License:** MIT for the competition package contents; `agent-lib-cpp` is
   the author's own code (currently unlicensed) and stays as is unless the
   operator decides otherwise.

## Consequences

- The entry repo is small, judge-readable, and reproducible from committed
  scenarios + runners; no 360MB binary/build tree in it.
- The README must state Savant usage at the top and link the harness repo
  (rules requirement).
- Measurements must record the `agent-lib-cpp` commit SHA + `cortex-mk3`
  version so results remain traceable as the harness improves.
- Substrate's `projects/leviathan` is a nested git repo (gitlink in substrate),
  following the existing `projects/apify/services/apify-scraper` pattern.
