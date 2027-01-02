# IDLE Screen — design plan

> **Built smaller than this plan (Jan 2027).** `solveIdle` + `drawIdle` in
> `src/ui/home/`: a clock lit by the field, the date, and one status row (running
> turn, else the last session). It comes up after 5 minutes without a key on the
> hub (Settings · LOOK · Idle Screen) or from the palette. The meters and rails
> below were left out: Home already has them, and an idle screen is read from
> across the room.


Goal: a visually rich idle state that still keeps the full-bleed field alive and
shows useful information; not a static card. Same graphite/neon design language
as Home, but slower/ambient rhythm for unattended periods.

## Composition (response to any aspect / any size)

Use a pure geometry solver (like `src/ui/home_layout.hpp`) keyed off width,
height and aspect; tiers:

- **XL (≥150×40):** 3-zone — left identity/clock/workspace; center ambient
  hero (breathing waveform/ASCII emblem + current session/agent summary);
  right telemetry pulse (ctx/cost/tokens/registry/feeds/workflow).
- **L (≥105×30):** 2-zone hero + telemetry rail.
- **M (default terminal):** hero stack — identity strip, ambient waveform,
  "what can I do now" quick hints (`n` new · `m` manifests · `?` keys), recent
  prompts/sessions if present; compact metrics bottom.
- **Short (≤24 h):** single-row hero + one metric row + quick hints; no dead
  panel chrome.
- **Portrait / narrow (<76 w or tall):** vertical stack (identity → hero →
  metrics → pulse), never horizontal squeeze.
- **Tiny (<58 w or <18 h):** minimal identity + clock + session count.

## Content / motion

- Full-bleed field behind everything (shared compositing path), slow ambient
  intensity multiplier while idle (never blank).
- Clock/date/uptime, workspace, active agent/model, `NO SESSION / READY / LIVE`
  phase with spinner/pulse, last-turn duration when present.
- Ambient waveform derived from recent token/action ring or synthetic slow
  cadence (time-driven, idle-skip friendly — mark clock only on active frames).
- Ctx/spend meters, registry composition pulse bars, workflow/feed freshness.
- Recent prompts (per-CWD/global scope aware) and recent sessions; quick
  actions with same `homeCursor`-style focus rail.
- Bounded entry animation + selection rail easing; no permanent CPU burn when
  idle (static/ambient bucketed at 200–500ms; respect Settings field motion).

## Implementation path

1. Reuse Home snapshot (`homeui::liveSnapshot`, registry pulses, meters).
2. Extract a `IdleLayout` solver sibling to `HomeLayout`; draw via
   `homeui` panels with a distinct ambient hero.
3. Add Settings LOOK toggle `idle_screen` / timeout (later); register route
   `Idle` in hub nav (key e.g. `i` from Home or auto after N idle minutes).
4. Verify at 140×42, 80×24, 60×40, 200×22, 100×30; frame-profile `<8ms` draw.

