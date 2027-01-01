# Home Overhaul — plan

> **v2 (Jan 2027) replaces the panels below.** v1 followed this plan literally and
> ended up with eight boxed panels repeating the same facts. v2 keeps the goals
> (fills any size, real data, no dead bands) and drops the boxes:
>
> - `src/ui/home/home_layout.hpp`: the pure solver. Three styles: Bridge,
>   Tape, Quiet (`H` cycles, Settings · LOOK · Home Layout).
> - `src/ui/home/home_view.hpp`: drawing, over one veiled field (`theme::stage`).
> - `src/ui/home/session_preview.hpp`: last exchange of the selected session,
>   read off the UI thread.
> - `i` types straight into a prompt, so a turn can start without leaving Home.
> - `make test-layout` checks every style over 506 terminal sizes.

The v1 plan, kept for its reasoning:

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
