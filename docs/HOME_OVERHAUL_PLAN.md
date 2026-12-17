# Home Overhaul — plan (implemented v1 in src/ui/home_layout.hpp + hub_draw Home)

Target: operator rated old Home 4/10 — static card, dead bottom space, fixed
layout. Goal ≥8/10: dynamic composition, useful data, any aspect ratio, fluid
motion.

## Solver

`homeui::layoutHome(Rect frame, bool wantContinue)` → named rects
(`identity`, `stage`, `meters`, `quick`, `recents`, `pulse`, `cont`, `footer`).
Tiers checked in order: Tiny, Short, Portrait, XL (≥150×40), L (≥105×30), M.
Every branch fills to the bottom (no dead bands); focus order = quick deck
(homeCursor 0..3) then recents.

## Panels

- **Identity strip**: LEVIATHAN wordmark, agent name/tags, READY/LIVE/STALLED/
  NO SESSION phase, provider/model, session id/title/age, clock, workspace,
  uptime/build.
- **NOW stage**: last prompt/response digest, live elapsed/iter/pending/rx;
  empty state fills with prod READY AGENTS (default/deepsearch/brainstormer),
  recent prompts, quick-start hints, registry composition, workflow launch
  list (no half-empty well).
- **Meter cluster**: ctx (provider-known window, 4.0M for Savant; limit tick),
  spend/cap meter, tokens/throughput sparkline, history/tail/compact profile.
- **Quick Deck**: OPEN / NEW / SESSIONS / REGISTRY tiles with eased focus rail
  and subtitles; homeCursor contract 0..3.
- **Recents**: up to 6 sessions (favorites/live first, title, turns, age).
- **Pulse rail**: registry kind bars, workflow live rail, relic dots, feed
  freshness, compact last, store counts, ambient waveform.
- **Continue lens** when last workflow/session/artifact exists.

Implemented + verified at 80×24 / 100×30 / 120×30 / 140×42 / 200×22; 60×40
shows min-size notice. Remaining optional polish: richer session-present stage
actions + idle-screen sibling plan.
