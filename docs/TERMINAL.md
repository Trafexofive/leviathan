# Terminal management — design spike (deferred, operator timing call)

Goal (operator, 2026-12-12): spawn TUIs from within cortex; LLM and human
share the same terminals. Decided: **leave for later** — this doc is the
spike so the later build starts from analysis, not scratch.

## Options

### A. tmux-backed shared sessions (recommended first step)
- Cortex owns named tmux sessions (`cortex-<id>`); the agent's exec tool can
  target them (`tmux send-keys` / `capture-pane`), and the operator attaches
  to the identical session from their own tmux (`tmux attach -t cortex-<id>`).
- Pros: zero new terminal machinery; human+LLM literally same TTY/PTY;
  full scrollback, resize, copy-mode for free; operator already lives in tmux.
- Cons: tmux dependency; attach/detach etiquette (multi-client resize fights);
  `!`/exec capture-pane is poll-based, not streamed.
- First slice: `term` tool/verb: create session, send keys, capture pane
  (bounded), list/kill. No in-app rendering.

### B. In-app PTY panes (inkcell)
- Cortex embeds PTYs (forkpty) as panes inside scenes; agent and operator
  type into the same pane.
- Pros: single-window UX, calendar-grade composition, no external dep.
- Cons: large build (PTY lifecycle, resize propagation, escape-sequence
  fidelity through the differential renderer, focus routing vs composer);
  cannot attach from outside; crash isolation weaker (pane TUI can wedge
  the host loop if input handling starves).

### C. External terminal attach (`$TERMINAL -e` spawn)
- Cortex spawns the operator's terminal emulator running shell/agent TUIs.
- Pros: trivial; real terminal fidelity.
- Cons: no programmatic access (screen-scraping only, fragile); window
  management across WMs; LLM can't drive it reliably.

## Recommendation

A first (named tmux sessions + term tool), C as escape hatch already
available via `!` shell escape, B only if A proves insufficient in daily
use. Trigger to revisit: operator explicitly schedules it (TODO §6).
