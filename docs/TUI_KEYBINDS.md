# LEVIATHAN TUI Keybinds

Canonical reference for the LEVIATHAN inkcell TUI. Pages carry no key legends:
`?` opens a sheet with every key that works right now, for the highlighted row
or block first, then its page, then everywhere. `F1` opens it while typing.
`j/k`, arrows and `PgUp/PgDn` scroll it, `Esc`, `?` and `q` close it, and any
other key closes it and does its job. Its style and dimming
are in Settings, Key sheet.

A key added to a handler goes into its sheet in the same change:
`scenes/hub_help.hpp` (hub), `AgentScene::helpSheet()` (chat),
`model/section_help.hpp` (module pages).

## Launch

```bash
leviathan                                  # default agent chat (subq/subq-savant-1.4)
LEVIATHAN_BOOT=hub leviathan               # boot directly on the hub (Home/Manifests/…)
leviathan -m <agent>                       # agent under manifests/agents/
leviathan --manifest <path>                # explicit agent manifest
leviathan -c | -r | --session <id>         # continue / picker / explicit session
leviathan --fork <id>                      # copy session and continue
leviathan run --ephemeral -p "…"           # headless one-shot
```

## Global hub keys

| Key | Action |
|---|---|
| `a` | Manifests (all; clears kind/tag/search when already on manifest pages) |
| `m` | Manifests (restores last Manifests filter) |
| `t` | Tools (kind-scoped manifest browser) |
| `l` | Relics |
| `w` | Workflows hub |
| `s` | Sessions |
| `f` | Feeds |
| `e` | Evals |
| `o` | Home |
| `,` | Settings |
| `Ctrl-J` / `Ctrl-K` | Previous / next page (hub ring), also completion traversal in chat |
| `?`, `F1` | Every key for what is highlighted |
| `Ctrl-G` | Git |
| `z` | Zen mode (hide chrome/pill; nav activity resurfaces) |
| `Z` | Zen mode |
| `T` | Toggle theme Graphite ↔ Neon (persisted) |
| `b` | Toggle field backdrop on/off (persisted) |
| `R` | Refresh manifests/sessions (re-scan) |
| `/` | Search on every list except Evals |
| `Esc` | Clear active filter/search/input (back out) |
| `Ctrl-P` | Command palette |
| any key | Leaves the idle screen (off by default; Settings · LOOK · Idle Screen, or the command palette) |
| `Ctrl-A` | Artifact page (also `/artifacts`): list, versions with `←/→`, preview; `Esc`/`q` closes |
| `n` | New session (Home/Sessions) |
| `q` | Quit |

## Home

| Key | Action |
|---|---|
| `i` | Type into the prompt. `Enter` sends it into a new session, or steers the turn that is running. `Esc` keeps the draft, `Ctrl-U` clears it |
| `j/k` | Move over the four actions and the recent sessions |
| `Enter` | Run the focused action, or resume the focused session |
| `H` | Next Home layout: Bridge, Tape, Quiet (persisted; also Settings · LOOK · Home Layout) |
| `n` | Arm a new session and open chat |
| `c` | Open chat (live transcript) |
| `m` | Browse manifests |
| `r` | Resume latest session or workflow |
| `x` | Stop live turn / running workflow |

## Manifests / Tools / Relics (shared browser chrome)

| Key | Action |
|---|---|
| `j/k`, `g/G` | Move selection (focusable manifest rows) |
| `Enter` | Launch agent / open workflow/tool/relic page / inspect |
| `v` | Toggle ownership tree (default **on**; header shows `tree on` / `flat`; persisted) |
| `0-9` | Kind facet (`0` = all; Tools/Relics are kind-scoped) |
| `a` | All manifests (clears kind/tag/search + memo) |
| `f` | Cycle kind facet (widget) |
| `/` | Filter manifests (name/summary/relPath/category/tags) |
| `e` | Export selected module → `./exported-manifests/<name>` (collision suffix) |
| `i` | Import module dir/file into primary manifests root (path modal in app bar) |
| `d`, `d` | Archive selected module → `<manifestsRoot>/.trash/` (recoverable, double-press confirm) |
| `R` | Reload manifests from disk |
| `?` | Contextual help (includes `v` tree, export/import/archive) |

## Workflows

| Key | Action |
|---|---|
| `j/k`, `g/G` | Move. The selected one is drawn beside the list, with its last runs as bars |
| `Enter` | Open its page |
| `r` | Open its page with the form for its inputs |
| `x` | Stop its run |
| `/` | Search by name, summary, path |

### The page of one workflow

Runs on the left, the steps in the middle, what the selected step did on the right.

| Key | Action |
|---|---|
| `h j k l` | Move over the steps, and into the runs |
| `Tab` | Runs, steps, details |
| `Enter` | Read all of a step. On a question that waits: answer it |
| `r` | Start a run. The form holds the last input |
| `d` | Dry run: what would happen, calling nothing |
| `x` | Stop |
| `R` | Take a failed or stopped run on from where it ended |
| `f` | Run again from the selected step, keeping what came before |
| `a` | Answer a question that waits |
| `c` | Compare with the run before it |
| `[` `]` | Previous, next round of a loop or item of a list |
| `v` `V` | Flow, timeline, outline (also Settings · WORKFLOWS · Layout) |
| `y` `Y` | Copy a step's answer, copy what it was given |
| `I` | Check the file |
| `Esc` | One layer back. A run goes on without its page |

## Sessions

| Key | Action |
|---|---|
| `j/k`, `g/G` | Move selection |
| `Enter` | Open the selected session. The one you leave stays open, and goes on if it runs |
| `n` | New session, with its own agent |
| `r` | Rename session (inline, Enter commit, Esc cancel) |
| `i` | Describe session (inline) |
| `f` | Fork session (deep copy, `forked_from`; forks nest under parent) |
| `F` | Fork active session from chat timeline/block focus (same as `/fork`) |
| `d`, `d` | Delete session (confirmation; refused while its turn runs) |
| `e` | Export session JSON |
| `x` / `X` / `K` | Stop the selected session's turn. The session stays; only `d`, `d` deletes |
| `*` | Star/favorite (pins first) |
| `u` | Toggle sub-agent sessions visibility (nested under parents) |
| `/` | Filter sessions |

Up to eight sessions are open at once, each with its own agent, model and
working directory. Past that the one you used longest ago is closed, never one
that runs. Open ones come first in the list, with their number and one word:

| Word | Meaning |
|---|---|
| `asks` | It has a question for you. Its clock waits until you open it |
| `live` | A turn is running |
| `ending` | You stopped it; the last command is being killed |
| `done`, `failed` | It finished while you were elsewhere, and you haven't looked |
| `open` | In memory, nothing running |

## Open sessions (any page)

| Key | Action |
|---|---|
| `Alt-1` … `Alt-9` | Go to the open session with that number |
| `Alt-n` / `Alt-p` | Next / previous open session |
| `Alt-0` | The one that asks, or the first that finished |
| `Ctrl-P` | The palette lists them on top, with "Stop every running turn" |
| `q`, `q` | With turns running elsewhere the first `q` says so; the second stops them, saves and leaves |

## Chat composer

| Key | Action |
|---|---|
| `Enter` | Submit prompt / run slash command / `!cmd` / `!!cmd` |
| `Shift-Enter`, `Ctrl-Enter` | Insert newline |
| `Tab` | Complete to longest common prefix only (never cycles); single match adds trailing space and refreshes arg menu |
| `Shift-Tab` | Reverse traverse completion rows (legacy) |
| `Ctrl-J/K`, `↑/↓` | Traverse completion rows when menu open; otherwise history/rows |
| `Ctrl-P` | Command palette |
| `Ctrl-U` | Clear whole composer draft |
| `Backspace` (empty) | Stays in composer (never navigates back) |
| `!cmd` | Run shell async; Log row lands immediately; composer clears at submit |
| `!!cmd` | Run shell async and insert output into composer |
| `@path` + Tab | Complete filesystem path |
| `/` | Open stacked slash completion (kind + description); `Ctrl-J/K` traverse; Tab LCP; arg suggestions + per-command prompt history |
| `?` on empty composer, `F1` | Open the key sheet (with text present `?` is a letter) |
| `Esc` | Move focus to timeline/block selection |
| `Ctrl-C` | Stop live turn (second when idle exits) |
| `Ctrl-X` | Kill switch: stop running turn |
| `Ctrl-O` | Next view: Stream, Outline, Inspector, Agent |
| `Ctrl-T` | Toggle thought rows |
| `Ctrl-F` | Footer details: tokens, cache, limits, history, mode, session, folder. With the panel footer (Settings, CHAT, Footer) it cycles the pages |
| `PageUp/PageDown` | Scroll transcript half page |
| `Home/End` | Line start/end in composer |

### Slash command surface (highlights)

`/help`, `/clear`, `/context`, `/compact [light|balanced|aggressive]`, `/trim`,
`/pin`, `/unpin`, `/peek`, `/refs`, `/cost`, `/budget [usd]`, `/model | /models`,
`/provider`, `/tools`, `/agents`, `/workflows`, `/relics`, `/feeds`, `/settings`,
`/keys`, `/field`, `/zen`, `/copy`, `/search`, `/reload`, `/session`,
`/rename`, `/describe`, `/fork`, `/tree`, `/export`, `/attach`, `/ask`,
`/summarize`, `/new [agent]`, `/stats`, `/doctor`, `/undo`, `/redo`, `/expand [all|none|block]`, `/thinking`, `/max-tokens`, `/temperature`, `/debug`
(`export-chat|export-dump|prompts|dump-prompt|copy-raw`), `/voice`
(`status|transcribe <audio>|speak <text>`), `/server` (REST S1 status).
Removed alias slop (`/cont`, `/commands`, `/exit`, `/cancel`, `/prompts`, `/dump-prompt`);
dev commands live under `/debug`.

## Select mode (timeline/block focus)

Press `Esc` from composer or `j/k` at timeline. `?` reflects the focused block
type and operators only.

| Key | Action |
|---|---|
| `j/k`, `gg/G`, `Shift-[`/`]` | Move block selection |
| `Enter`, click | What this card is for (table below); `?` names it for the card under the cursor |
| `.`, right click | Menu of everything the card can do |
| `z` | Collapse/expand block body |
| `Space` | Pick the block, or drop it again (`Space` twice is still the palette) |
| `v` | Visual pick (toggle as cursor moves; Esc ends) |
| `V` | Visual range (grab contiguous range from anchor) |
| `y` | Yank selected block(s) text |
| `Y` | Yank stable refs (`block/action/ctx://` refs) |
| `x` | Delete selected block(s) (refused while turn live; `u` undo) |
| `J` / `K` | Move selected block(s) down / up (`u` undo) |
| `u` / `U` | Undo / redo block operator edits (64-deep snapshot incl. selection + Agent history) |
| `a` | Ask with selection (`/ask --refs` for refs) |
| `p` | Pipe/stage selected block(s) into composer |
| `P` | Pin the picked blocks into agent context (with none picked, a letter like this starts a message) |
| `e` | Peek `ctx://` body when elided |
| `Ctrl-Z` | Pop last exchange (not while running) |
| `Ctrl-J/K`, `↑/↓` | Fine scroll transcript ±1 |
| `Esc` | Return focus to composer |
| `?` | Contextual block help |

### What a card does on Enter and click

The first column is the default. Settings · CARDS changes it per kind of card
(also "Ask Me", the menu), and what a click does.

| Card | Enter | Also in the menu (`.`) |
|---|---|---|
| exec | output | run again, change it then run, what was sent |
| exec, failed | menu | change it then run, run again, output |
| exec in the background, exec_output | live output, follows until you move up | run again, change it |
| fs_read | the file, at the lines that were read | `$EDITOR` at that line, the text |
| fs_write, apply_patch | the diff | the file, `$EDITOR`, the text |
| grep | its lines; one match goes straight there | the text |
| list, tree, squeezer | its lines | the text |
| web_fetch | the text | the web browser |
| artifact | the artifact page, on that version | the text |
| ask_tool | the question and what you answered | the text |
| sub-agent | its page | the text |
| workflow, relic, feed | its page | the text |

In a text that names files (`src/a.cpp:12`), `Enter` or a click on the line opens
the file there and `Esc` comes back. "Run again" runs the command as your own
`!command`, in the folder it ran in, and keeps the draft you were writing.

`/ask --refs <question>` combines selection/yanked refs; `/refs` lists stable
refs including selected blocks.

## Sessions / workflow / manifest config pages

- Manifest config sub-pages (`manifest_config_scene`): `j/k` rows, `Enter` open
  value, `Esc` back, `r` reload, `?` help.
- Feed/Relic scenes: context `?` help; Relics `p` probe health; Feeds `r` sample.

## Settings

| Key | Action |
|---|---|
| `j/k` | Move: sections on the left, rows once you are in one |
| `l` / `Enter` | Into the section. On a row `l` is the next value |
| `h` / `l` | Previous, next value (off, on; less, more) |
| `[` / `]` | First, last value (much less, much more) |
| `Enter` / `Space` | Switch, type, or open the list of values. The list applies each one as you move; `Enter` keeps it, `Esc` takes it back |
| `r` | As on a fresh install |
| `u` | As it was when leviathan started |
| `H` / `Tab` | Back to the sections |
| `/` | Search every section: names, descriptions and values |

Every change is applied and saved as you make it (`~/.config/leviathan/ui.json`,
the Model section in `~/.config/leviathan/config`). A dot marks what differs
from a fresh install. `/settings SECTION` opens one section from the chat.

Settings, This page, Page: Classic brings back the page from before with its five
layouts. Settings, Motion, Motion sets how everything moves (Off, Snappy, Fluid).
Settings, Background, See-Through sets how much of the background comes through.

## CLI companions

```bash
leviathan sessions [list|show|rename|describe|fork|tree|rm|export|compactions] <args>
leviathan manifest [list|validate|import|export|fork|disable|enable|archive] <args>
leviathan voice [status|transcribe <file>|speak <text>] [--provider p] [--model m] [--voice v] [--out file]
leviathan serve [--host H --port P --api-key T --threads N]
```

## Command palette (Ctrl-P / space space) — customizable

Open with `Ctrl-P` (chat/hub/scene) or `space space`. Type to filter, `↑↓`/`j/k`
move, `Enter` run, `Esc` close. Query `!cmd` runs a shell command; `↑` recalls
query history. Match modes: Fuzzy / Prefix / Substring (Settings · PALETTE).

Settings · PALETTE (persisted to `ui.json`, applied live):
- Width 40–85% · Height 40–80% of page
- Max Visible Rows 8/12/16/20/24/Auto
- Density Comfortable / Compact
- Match Mode Fuzzy / Prefix / Substring
- Toggles: Group Headers, Key Hints, Descriptions, Detail Strip, History Hint, Animations, Match Highlight, Case Sensitive
- Backdrop: Plasma field · Dark · Minimal (keep frame + veil)
- Default Category: All / NAV / ACTION / CHAT / PROMPT / SLASH / SYSTEM (empty-query scope)

## The chat's other views

`Ctrl-O` goes Stream, Outline, Inspector, Agent. Settings, Chat, View picks the one a chat opens in.

- **Outline**: one line per step. A call and its result are one step, with how long it took as a number and a
  bar. A failed step says why. With rows to
  spare, what came back stands under each step. `j`/`k` one step, `[`/`]` four, `PgUp`/`PgDn` ten.
- **Inspector**: the same list, and the selected step in full beside it (under it below 84 columns): what was
  asked and what came back, or the answer as the Stream draws it. `Up`/`Down` and `PgUp`/`PgDn` scroll the text.
- `f` in both: everything, failures, tools, prompts, answers, thoughts, notes.
- While you type, both follow the newest step. `Enter`, `y`, `p`, `a`, `z`, `v` and the rest work as in the Stream.
- **Agent**: state, spending, context gauge with the point where compaction starts, engines in the order they are
  tried, last steps, tools, files. `j`/`k`, `PgUp`/`PgDn`, `g`/`G` scroll.
- **Context map** (`Ctrl-G`): every block as tiles, as many as its share of the chat's tokens. `h j k l` move,
  `Enter` reads, `+`/`-` zoom, `r` reads again.

### Manifest debug overlay (Manifests/Tools/Relics/Feeds/Workflows)
- `I` — open read-only debug page for selected manifest (identity, validation
  checks, module contents, details/tags/endpoints, ownership/imports children,
  local VCS counts, actions).
- `j/k` scroll line · `PgUp/PgDn` page · `g/G` top/bottom · `y` yank report ·
  `r` refresh · `Esc`/`q`/`I` close.

### Git graph overlay (hub)
- `Ctrl-G`, chat `/git`, or palette → Git Graph — read-only repository view: working tree,
  HEAD, branches, recent commit graph, stashes/remotes.
- `j/k` scroll · `PgUp/PgDn` page · `g/G` top/bottom · `r` refresh · `y` yank report · `Esc`/`q`/`Ctrl-G` close.

### Block operator: ask refs
- `A` stages selected block(s) as stable block/action/ctx:// references into
  `/ask` (like `Y` yank refs; `a` stages block text).

### Dedicated manifest pages (Tool / Relic / Feed / Workflow)
- `I` on a detail page opens the shared manifest debug overlay for that file
  (identity, validation, module inventory, ownership, local VCS); Esc closes.

### Page ring navigation (Ctrl-J/K)
- Chat → Workflows → Tools → Relics → Feeds → Chat.
- `Enter` on kind list opens item detail; `Backspace` in detail returns to kind
  list; `Backspace` on kind list returns to Chat; `Esc`/`m` return to hub.

### Sessions tree overlay
- `t` on Sessions opens fork/subagent lineage (├─/└─, active ●).
- `j/k` select · `g/G` ends · `Enter` resume selected · `y` yank id · `r` refresh · `Esc/q/t` close.

## Ask card

When the agent asks something, the card opens where the composer sits, on any
page. The chat above it stays readable. Answers land in the chat as
"question → answer", with secrets hidden.

| Key | Does |
|---|---|
| `↑` `↓`, `j` `k`, `g` `G` | Move between options (in a text field, `j` and `k` are letters) |
| `1` to `9` | Jump to an option |
| `/` | Filter a long list; `Esc` clears the filter |
| `Space` | Pick or unpick (several choices); pick up or drop (ranking) |
| `J` `K`, `Shift-↑` `Shift-↓` | Carry an option up or down (ranking) |
| `y` `n`, `←` `→` | Answer a yes or no question |
| `Enter` | Take the answer, or the greyed default |
| `Tab` | Put the greyed default in the field to edit it |
| `Ctrl-J`, `Shift-Enter` | New line in a multi-line answer |
| `Ctrl-U` | Clear the line |
| `Shift-Tab` | Back to the previous question, answer kept |
| `PgUp` `PgDn` | Scroll a long message above the question |
| `Alt-↑` `Alt-↓` | Scroll the chat behind the card |
| `Esc` | Cancel (asks once more when answers would be lost) |
| `Ctrl-C` | Cancel now |
| `Ctrl-X` | Stop the whole run |

The clock in the corner is for the first key. After that you get at least five
minutes from each key press. Questions that arrive together wait their turn.
