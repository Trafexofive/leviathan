# inkcell-builder

Hands-on builder agent for **inkcell** (`~/repos/active/inkcell`) —
the C++17 TUI framework and its products, foremost the calendar
(`examples/calendar`): TUI + headless CLI + built-in agent over one
locked, undo-tree-backed store.

Created to hand off the calendar overhaul arc (shared live store,
timestamp pomodoro, Omni tracker, built-in agent harness, CalDAV
sync) so Leviathan dogfooding drives real builder work and surfaces
framework bugs in the process.

## Shape

| Piece | File | Role |
|-------|------|------|
| Manifest | `agent.yml` | deepseek-v4.1-flash primary, muse-ember fallback; full tool surface incl. shared tmux `term` tool for live TUI verification |
| Grounding | `system.md` | repo map, architecture rules (framework vs product, locked store, CLI=TUI headless, mouse-in-on_mouse), build/test/commit discipline, current-state snapshot |
| Persona | `persona.md` | evidence-first, atomic tranches, honest commits, no slop |
| Skill | `manifests/agents/inkcell-builder/skills/inkcell-gates/SKILL.md` | ship checklist: gates, both-binaries deploy + hash check, tmux scratch-store verification |
| Imported skill | `inkcell` (shared `manifests/skills/`) | framework masterclass (API, runtime, widgets, Leviathan boundary) |
| Prompt module | `prompts/review-tranche.md` | severity-ticket review format (evidence rules, final-response contract) |
| Workflow | `workflows/ship-tranche.yml` | gate spine: pulse → make test → warning-budget → reviewer diff pass |

Single-agent by design (no worker split): the work is seat-of-the-
pants builder flow in one tree, and the tmux `term` tool gives the
operator a shared live terminal (`tmux attach -t leviathan-term-<name>`).

## Running it

Via the Leviathan hub once scanned (`manifests/` is the PROD tree):
pick **inkcell-builder** as the agent and point the working
directory at `~/repos/active/inkcell`. Provider keys come from the
environment (`OPENCODE_GO_API_KEY` for the agent lanes; the
calendar's own agent reads CalDAV/provider env per its README).

## Boundaries it must respect

- Never edits `examples/sql-master/**` or `examples/tower-of-babel/**`
  (operator concurrent WIP); submodule pointer moves need approval.
- Never tests against the operator's real store
  (`~/.config/inkcell-calendar/`); scratch stores only.
- Every write through `updateStore` (undo tree); CLI `--json`
  schemas frozen; both binaries redeployed + hash-verified per change.

See `system.md` for the full charter and current-state inventory.
