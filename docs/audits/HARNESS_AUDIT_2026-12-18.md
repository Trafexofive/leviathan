# LEVIATHAN — Hostile Harness Audit

> Scope: UX, UI, features, QOL, ergonomics, feel, motion, architecture-as-it-affects-feel.
> Method: source + docs read on `main@4fbbc1b` (88k LOC C++, 62 docs / 10.7k lines).
> **Not run** — the TUI links a sibling `inkcell` repo that isn't in this container, so
> everything about *feel* below is inferred from code/constants/keymaps, not observed.
> Treat motion/visual claims as hypotheses to confirm in a live session.
> Tone: intentionally adversarial. Strengths are listed last and briefly on purpose.

---

## 0. The one-paragraph verdict

LEVIATHAN is a **feature census, not a product**. It has ~64 slash commands, ~50 hub
keys, 9 hub pages, 4 chat body modes, 2 themes, 25 `LEVIATHAN_*` env vars, a server,
voice, a git graph, a 2D canvas, docker relics, workflows, feeds and a manifest VCS —
and no single loop that is obviously *better than pi/opencode/claude-code at the one
thing an operator does 200 times a day*: type a prompt, watch the agent work, trust the
result, steer, repeat. Breadth was cheap to generate (flash model, sprints); depth,
coherence and taste are what's missing. The fix is **subtraction and a spine**, not
more pages.

---

## 1. Identity & mental model

| Problem | Evidence | Why it hurts |
|---|---|---|
| Three names for one thing | `leviathan`, `cortex-mk3` (TODO: "operator runs `cortex-mk3` from PATH"), "MK3 AGENDA", `agent-lib-cpp` | User/dev never knows which binary/doc is current. Install-step bugs ("my change did nothing") are a symptom. |
| Mythic lexicon with no payoff | agent / tool / **relic** / **feed** / **monument** / **cartridge** / harness / persona / prompt / system / skill / command — 12 manifest kinds | Every noun is a tax. A relic is "a service", a feed is "a context source". Names should compress meaning, these add a lookup step. |
| Cryptic 3-letter kind codes | `TOL FED RLC WFL SKL HRN PMT PER MAN` (`glyphs.hpp`) | `TOL`/`PMT`/`PER` read as typos. Either use full words or one strong glyph per kind + color. |
| No stated primary job | README "What it provides" = 9 dense bullets, each a list | There's no sentence of the form "use LEVIATHAN when ___, because it ___ better than X". |

**Fix:** one name everywhere. Collapse kinds to ~5 user-visible ones (Agent, Tool,
Service, Source, Workflow); the rest (harness/persona/prompt/system) are *parts of* an
agent, not peers in a browser. Write the one-sentence job and cut anything that doesn't
serve it from the default surface.

---

## 2. Information architecture

- **9 hub pages** (Feeds/Home/Sessions/Manifests/Tools/Relics/Workflows/Evals/Settings)
  for a tool whose core is chat. Tools and Relics are *filters of Manifests*
  ("kind-scoped manifest browser") promoted to top-level pages → three entry points
  to one list.
- **Home is a launcher for other pages** (`OPEN NEW SESSIONS REGISTRY` + recents).
  A launcher with four buttons that duplicate global keys is dead weight. Home should
  *be* the last session's chat or a single prompt box with recents beneath it.
- **Chat has 4 body modes** behind `Ctrl-O` (Stream → Compact → Alt/Observatory →
  Agent Debug). Docs disagree on the cycle: `TUI_KEYBINDS.md:114` says
  "stream/compact/canvas", `:211` says "Stream → Compact → Alt → Agent Debug". If the
  author's docs can't agree, users can't build a model of it. A cycle of 4 means
  "where am I" is always a question.
- **Overlays on top of modes on top of pages**: Artifacts (`Ctrl-A`), Git Graph
  (`Ctrl-G`), 2D context canvas (`Ctrl-G` in chat per TODO), palette, help sheet,
  ask-cards, modals. Escape semantics across ~4 layers are a minefield
  (Esc clears filter? closes overlay? leaves chat?).

**Fix:** 3 surfaces max: **Chat** (default, the product), **Library** (everything
manifest-shaped, one list with facets), **Sessions**. Everything else is a palette
command or an overlay invoked from chat. Chat gets 2 modes: *flow* and *inspect*.

---

## 3. Keymap & ergonomics (the worst area)

### 3.1 Conflicts and overloads
| Key | Meanings | Verdict |
|---|---|---|
| `g` | go Home (global hub) **and** top-of-list in `g/G` list nav | Direct collision. Vim users will teleport off-page when they meant "top". |
| `Ctrl-G` | Git Graph (hub) **and** infinite 2D context canvas (chat, per TODO/f946656) | Same chord, unrelated features. |
| `Z` / `z` | zen toggle; "expand workflow canvas (legacy)"; collapse-all in timeline (CHAT-004) | Three meanings by context, one marked legacy and never removed. |
| `r` | resume latest (Home), refresh (git graph), run/resume workflow (listed **twice** in workflow extras) | |
| `a` / `m` | both go to Manifests (a = clear filters, m = restore filter); `a` also = /ask staging in chat | Two keys for one destination differing by invisible state. |
| `Ctrl-J` / `Ctrl-K` | page ring **and** completion traversal | `Ctrl-J` is LF; many terminals can't distinguish it from Enter. `Ctrl-K` is kill-line to every readline user. |
| `Ctrl-Z` | "pop last exchange" | Hijacks job-control suspend. Destructive action on the universal "background this" chord. |
| `Ctrl-A` | Artifacts overlay | Beginning-of-line in every shell/readline/composer. Also tmux/screen prefix for many. |
| `Ctrl-U` | (used) | kill-to-start in readline. |
| `d d` | archive module | Double-press destructive with no visual armed state is error-prone; at least it's recoverable (`.trash/`). |

### 3.2 Structural problems
- **Single-letter global hub keys** (`a m t l w s g n q R T b z`) mean any page that
  ever grows a text field or a list action collides. It already happened (`g`, `a`, `r`).
- **`q` quits globally.** In a tool with long-running agent turns, single-key quit
  without confirm while a turn is live is a footgun.
- **Two undo systems**: `/undo` `/redo` (conversation), `Ctrl-Z` pop, `u` (block-op
  undo in timeline). Three undos with different scopes = nobody trusts any of them.
- **Discoverability depends on `?`** sheets + a palette + `/keys` + `/help` + a
  50-row markdown doc. Four help systems.

**Fix (concrete):**
1. Leader key for navigation (`Space` or `Ctrl-Space` → `h`ome, `s`essions, `l`ibrary…)
   — frees every single letter for in-page actions, ends collisions permanently.
2. Never bind: `Ctrl-A/E/K/U/W/J/Z/C(except cancel)/D` in anything with a text field.
3. One undo stack, one key, scoped to the focused surface, with a visible
   "undo: <action>" hint after every undoable op.
4. Generate the keymap doc, the `?` sheet and palette entries **from one table**.
   Add a test that fails on duplicate bindings in the same scope.

---

## 4. Command surface (64 slash commands)

`/agents /artifacts /ask /attach /budget /clear /compact /config /context /continue
/copy /cost /cp-all /cwd /debug /describe /doctor /expand /explain /export /feeds
/field /fork /git /help /keys /leviathan /manifests /max-tokens /model /models /new
/peek /pin /provider /quit /raw /redo /refs /relics /reload /rename /replay /search
/server /session /sessions /settings /stats /stop /summarize /temperature /theme
/thinking /thoughts /tools /tree /trim /truncate /undo /unpin /voice /workflows /zen`

Near-duplicate clusters a user must disambiguate:
- **Context shrinking:** `/compact /summarize /trim /truncate /clear` — five verbs
  for "make context smaller", with different, invisible semantics.
- **Money/usage:** `/cost /budget /stats /context`.
- **Model:** `/model /models /provider /max-tokens /temperature /thinking`.
- **Reasoning display:** `/thinking /thoughts /raw /debug /expand`.
- **Config:** `/settings /config /theme /field /zen`.
- **Session:** `/session /sessions /continue /new /fork /rename /export /replay`.
- **Copy:** `/copy /cp-all`.
- **Explain:** `/explain /describe`.
- Navigation-as-command: `/agents /manifests /tools /relics /feeds /workflows
  /artifacts /sessions /settings /git` — duplicates of hub keys.

**Fix:** ~15 verbs with subcommands and arg completion:
`/model [name|temp|max|think]`, `/context [pin|unpin|peek|compact|trim|refs]`,
`/session [new|fork|rename|export|replay]`, `/cost [budget]`, `/go <page>`.
Command count is not a feature; *predictability* is.

---

## 5. Chat — the core loop (where it must win)

What an operator needs per turn, and the questions to answer honestly:

1. **Time-to-first-token feel.** AGENDA lists "free-tier TTFT" and "honest phase/
   footer" as open. If the first 1–2 s show nothing meaningful, every other feature is
   moot. Need: immediate optimistic echo of prompt, phase line
   (`connecting → thinking → acting(tool) → writing`), elapsed timer from t=0.
2. **Trust in what's on screen.** The streaming pipeline has had multiple
   "slurp"/duplicate/partial-render bugs (EVAL2-STREAM-001/003, thought no-slurp
   not live-verified, `▀` artifacts counted in captures). Every rendering bug in the
   transcript erodes trust in the *agent*, not just the UI.
3. **Steering.** Live steer + cooperative cancel exist — good. But is the steer
   affordance visible *while* the agent runs (composer stays active, says "steer")?
   Cancel must be one key, always the same, always shown.
4. **Tool output.** Rich INPUT/OUTPUT inspector exists in Alt mode — i.e. hidden
   behind `Ctrl-O` twice. The default view should show a one-line tool summary with
   expand-in-place, not require a mode switch.
5. **Final answer readability.** Markdown via md4c + custom spans. Check: code blocks
   copyable without gutter glyphs, long lines wrap vs. scroll, diff rendering.
6. **Protocol leakage.** XML protocol (`<response final="true">`, `<result …>`) is the
   harness's internal contract. Any time the user sees protocol noise or "protocol_error"
   recovery, the illusion breaks. There's a whole `test-protocol-noise` target — the
   noise is clearly real.

**Benchmark you should run on yourself:** the same 10 real tasks in LEVIATHAN vs pi
vs one other harness; record wall time, keystrokes, number of mode switches, and how
many times you looked away from chat to understand state. That's the QOL metric.

---

## 6. Visual design

- **Graphite theme contrast.** Dim text `rgb(110,110,118)` on base `rgb(14,14,16)` ≈
  **3.7:1** — below 4.5:1 for body text. Secondary `140,140,150` ≈ 5.6:1 ok. If dim is
  used for anything you must *read* (hints, metadata, timestamps, tool args), it fails
  on laptop panels and in daylight. Neon theme fg is fine; its accent set
  (cyan/green/amber/red/violet all ~220–255 luminance) risks a "everything is
  important" screen.
- **Two themes hardcoded as paired RGB literals** inside style functions
  (`leviathan_theme.hpp`). No token layer (surface-0..3, text-dim/normal/strong,
  accent, ok/warn/err) → every new component picks its own pair → drift. No
  16/256-colour fallback visible; truecolor-only breaks over some ssh/tmux setups.
- **Chrome.** TODO keeps saying "remove remaining box-corner chrome", "pill
  misalignment is colour-only, captures can't show it". That a dedicated test exists
  for pill alignment says the layout primitives aren't trustworthy yet.
- **Density.** Footer "truth row", context meter, cost, activity telemetry, badges
  (`· streaming` `· live`), section heads, action strips, key-hint rows. Each is
  defensible; together they risk dashboard soup around a chat. Decide one place for
  status (footer) and one for hints (contextual, on demand).
- **Glyph vocabulary** is small and good (`▌ ─ · › ● ○ ✓ ✗ ↳ ▸`). Keep it; enforce it.

---

## 7. Motion & feel

Found in `src/ui`: durations `100ms ×7, 120ms ×2, 160ms, 250ms ×3, 500ms ×3,
530ms, 1000ms ×3` and easings `easeOut, easeInOut, easeOutQuint, easeInOutCubic`, plus
ad-hoc `ease*` helpers (~30 refs). No central motion spec.

- **No motion tokens.** Pick 3 durations (fast 90ms for selection, base 160ms for
  panels/overlays, slow 260ms for page transitions) and 1–2 curves. Everything else
  is noise that makes the app feel inconsistent even if each animation is "nice".
- **Animation on the critical path.** Animated help sheet, palette animation, 120ms
  list bg ease, page transitions. In a terminal, **latency is the feel**. Any animation
  that delays the *first* frame of the destination is a regression. Rule: content
  appears instantly; motion only decorates (fade/slide of chrome), never gates input.
- **FPS ≠ smoothness** (your own note). Measure input-to-paint latency (keypress →
  changed cell flushed), p50/p99, during a live stream. That's the number that
  matters; draw-time 0–2 ms avg is necessary, not sufficient.
- **Streaming cadence.** Token-by-token repaint can shimmer; batching at ~30–60 Hz
  with stable line wrapping (no reflow of earlier lines) feels far better. Verify
  long markdown paragraphs don't re-wrap above the cursor mid-stream.
- **Shaders / field backdrop / "dedsec" shaders** (`shaders_dedsec.hpp`, `b` toggles
  backdrop). Fun, on-brand, but default should be off for a work tool; on for demo.

---

## 8. Features: depth vs breadth

| Feature | Status signal | Call |
|---|---|---|
| Voice (`/voice`, TTS) | niche | Cut from default build or hide. |
| Server mode (REST/SSE/WS/OpenAI-compat) | lots of hardening tickets | Valuable later; it doubles the attack surface and test matrix now. Freeze. |
| Git graph overlay | v1, read-only | Not this tool's job; `lazygit`/`tig` exist. Cut or shell out. |
| 2D infinite context canvas | shipped | Cool demo; ask if you've used it unprompted in a real task. If not, cut. |
| Docker relics / workflows / feeds | own pages | Keep the *engine*, demote the *pages*. |
| Manifest VCS / disaster recovery | exists | That's git's job. |
| Compaction suite (57 subtasks, fuzz) | most mature part | Keep — it's real engineering. |
| Failover ring, completion policies | heavily tested | Keep, but expose as one status line, not tuning knobs. |
| Sandbox (bwrap) | partial, policy-only for fs_* | Either finish (fs tools confined too) or label "advisory" loudly. Half-sandboxes create false trust. |

Pattern: features were added when they were cheap to generate, not when a daily task
demanded them. **Rule going forward: a feature ships only after you hit its absence in
real work twice.**

---

## 9. Configuration surface

- **25 `LEVIATHAN_*` env vars** (+15 others: provider keys etc.) *and* YAML manifests
  *and* a Settings page with live toggles *and* `ui_prefs` persistence *and* session
  metadata that overrides model (`/model` persists to session) *and* CLI flags.
  Six config layers; precedence exists (`test-cli-precedence`) but is not *visible*.
- Debug/dev knobs (`DUMP_CELLS`, `FRAME_LOG`, `PROBE_US`, `DEV_CWD_COPIES`,
  `DEBUG_COMPACT_FILE`, `TUI_SNAPSHOT`) live in the same namespace as user config.

**Fix:** `leviathan config explain` (or `/doctor`) printing every effective value and
*which layer set it*. Move dev knobs under `LEVIATHAN_DEV_*`. One config file
(`~/.config/leviathan/config.yml`) as the documented user path.

---

## 10. Onboarding & first run

Today: build a sibling repo at `../../../inkcell` (hardcoded relative path in
Makefile), `make all && make install` (mandatory or you run a stale binary), set
provider keys, learn manifest dirs, learn the lexicon, learn ~50 keys.

- Hardcoded `INKCELL_ROOT ?= ../../../inkcell` means a fresh clone **does not build**.
  For any outsider (judges included), that's the whole experience.
- `make install` being mandatory is a smell: run-from-tree should Just Work, or the
  binary should warn "you are running X, tree is at Y (newer)".
- First launch should be: detect keys → pick provider → land in chat with 3 example
  prompts and a one-line "`?` for keys". No hub.

---

## 11. Code structure as it affects UX velocity

| File | LOC | Concern |
|---|---|---|
| `ui/scenes/agent_scene.hpp` | 4095 | God object; chat input, rendering, commands, state in a header. |
| `ui/scenes/hub_draw.hpp` | 3182 | All pages' drawing in one header. |
| `ui/chat/chat_view.hpp` | 2097 | |
| `manifest/manifest_loader.hpp` | 2001 | |
| `protocol/parser.cpp` | 1750 | |

- Massive header-only units → every UI tweak recompiles the world → slow iteration →
  less polish. Split into `.cpp`, one page per TU.
- `src/ui/_archive/` and a legacy `--tui legacy` "oracle" still in tree. Dead code
  in-repo is cognitive load for you *and* for any agent you point at the repo.
- ~45 `make test-*` targets. Need one `make check` (fast, <60 s) and one `make
  check-all`; everything else is internal.
- 62 docs / 10.7k lines, many named `*_PLAN`, `*_AUDIT`, `*_OVERHAUL`. Docs outnumber
  decisions. An agent re-reading these every session burns tokens on stale plans.
  Archive anything that isn't current truth; keep ~5 docs.

---

## 12. Reliability perception

Users judge reliability from: spinner honesty, cancel that actually cancels, no
frozen UI, no ghost characters, resumed sessions identical to live ones. Your ticket
history shows each of these broke at least once recently (stall indicator not live-
verified, live/resume parity test exists because they diverged, `▀` artifacts,
`free(): invalid pointer`, ask_tool blocking on getline). These are fixed per ticket,
but the *class* keeps recurring → missing invariants at the architecture level:
- single source of truth for turn state (one reducer, UI is a pure projection),
- every blocking call behind a deadline (you have this rule — enforce with a lint),
- render = f(state) with a snapshot test per scene.

---

## 13. Priority list (if you only do 10 things)

1. **One name, one binary, fresh-clone build** (vendor/submodule inkcell or fetch it).
2. **Leader-key nav**; remove every Ctrl-chord that collides with readline/job control.
3. **Keymap table → generated docs/help/palette + duplicate-binding test.**
4. **Chat = home.** Delete Home-as-launcher; 3 surfaces total.
5. **Two chat modes** (flow / inspect), tool summaries expandable inline.
6. **Collapse 64 commands → ~15 verbs with subcommands.**
7. **Motion tokens** (3 durations, 2 curves); never gate input on animation.
8. **Theme tokens** + raise dim text to ≥4.5:1 + 256-colour fallback.
9. **Freeze/cut**: voice, git graph, canvas, manifest VCS, server (freeze).
10. **`config explain`** and `LEVIATHAN_DEV_*` split.

---

## 14. What's genuinely good (keep it)

- Compaction engine with invariants + fuzz + "archive-first, recoverable via ctx://"
  — the most thoughtful subsystem; honest about aggressive mode losing.
- Runtime-owned tool results (model can't forge `<result>`), explicit final semantics.
- Hard rule that every subprocess has a wall clock.
- Failover ring with scripted end-to-end tests.
- Custom TUI substrate you control end-to-end; draw times already in the 0–2 ms range.
- Small, tasteful glyph set; flat chrome direction (no box corners) is right.
- Live steer + cooperative cancel exist at the runtime level.

The bones are better than the skin. The skin is better than the shape.
Cut the shape down until the bones show.
