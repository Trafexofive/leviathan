---
name: visual-qa
description: Visual QA for TUIs — tmux snapshot driving, invariant assertions (stray fragments, XML leaks, U+FFFD, card outlines), repro-step reporting. Use for render regression checks after any UI change.
---

# Visual QA

## Drive like a user

Launch in tmux at a fixed size (200x45 hub, 140x40 chat), wait for first
present, send keys with pauses, capture after each transition settles.

## Invariant checks (grep the captures)

- Stray fragments: lines matching `^ {10,}(go|er|pp|ng|in)$` — leftover
  glyphs from previous pages (diff ghosting).
- Raw XML: `<action`, `<harness`, `</you_must>` in pane text.
- Replacement chars: `�` (U+FFFD) — byte-truncation of multibyte glyphs.
- Card outlines: `╭`, `╰`, `╮`, `╯` on pages that should be borderless.

## Reporting

Per FAIL: scenario, snapshot file, line numbers, key sequence to repro.
Group by root cause when several invariants share one (e.g. one bad paint
path produces fragments on multiple pages).
