---
name: tui-driving
description: Drive interactive TUIs in shared tmux sessions with multi-look capture verification. Use when operating any live TUI/shell/REPL through the term tool.
---

# TUI driving discipline

## The loop

1. **create** the session (name it for the task: `leviathan-term-<task>`).
2. **capture** — confirm readiness (prompt/frame stable). If blank or
   mid-startup, capture again; shells need a beat after create.
3. **send** one action at a time (text + Enter, or a named key via exec
   tmux send-keys when literal text can't express it).
4. **capture again** — verify the effect landed (new line, state change).
   Compare quotes, not vibes.
5. **cleanup** — quit the program cleanly if possible, then kill the
   session. `list` to prove no orphans remain.

## Reading captures

- Prompts are ground truth for shells; frames are ground truth for TUIs.
- Scrollback (-S) shows history — stale lines prove the past, not now.
  For "current state" use a fresh capture tail.
- Wrap artifacts (`-J` join) can glue lines; if a quote looks broken,
  capture twice and diff mentally before claiming garble.

## Failure modes seen live

- Sending before shell readiness loses the first command (keys land in
  the void). Readiness capture first, always.
- TUI redraws make single captures mid-frame: double-capture 300ms apart
  and use the stable one.
- A session that looks dead may just be waiting for input — capture
  before declaring failure.
