# Slash Commands & Command Manifests

Two command sources:
1. **Builtins** (`src/ui/chat/chat_commands.hpp`) — commands that must bind directly to runtime state (Agent, SessionManager, providers, UI scenes, field/theme).
2. **Command manifests** (`manifests{,-lab}/commands/**/command.yml`) — declarative prompt/macro commands discovered dynamically, executed as composer expansions.

Aliases are intentionally removed (`/cont`, `/commands`, `/art`, `/dp`, `/exit`, `/cancel`, `/rerun`, `/restart` are gone). Completion: Tab = LCP completion only (never cycles); arrows and Ctrl-J/K traverse rows; Enter commits/handles.

## Command manifest schema
```yaml
kind: command
name: plan                  # optional; default parent dir / file stem
description: Turn a goal into a concrete plan
argument_hint: <goal>       # shown in completion dropdown
args: [goal]                # named placeholders ${goal}; positional ${1}..${N}
prompt: |                   # body/template accepted too
  Goal: ${goal}
  Raw: $ARGUMENTS
```
Samples: `commands/plan`, `commands/review`, `commands/commit-msg`. Add to `manifests/commands/` for PROD, `manifests-lab/commands/` for experimental.

## Builtin commands (implemented unless noted)
| Command | Behavior |
|---|---|
| `/help` | list commands (single source; no command dump in `?` overlay) |
| `/debug <export-chat\|export-dump\|prompts\|dump-prompt\|copy-raw>` | all dev/debug tools, gated by DEV MODE |
| `/model [provider/model\|model]` | show or hot-swap engine (persists session provider/model) |
| `/models [provider]` | list providers/default models |
| `/provider <name>` | switch provider (default model for provider; `/provider` bare lists) |
| `/thinking [minimal\|low\|medium\|high\|off]` | live AgentConfig.thinkingLevel (manifest not rewritten) |
| `/max-tokens <n>` | live AgentConfig.maxTokens + provider setter (manifest not rewritten) |
| `/temperature <0..2>` | live AgentConfig.temperature + provider |
| `/cost` | spent/cap/tokens (prompt, completion, cached) + engine |
| `/budget [usd]` | live money cap + persists `max_cost` to config tier; 0 = off |
| `/budget all [usd]` | one cap for every session together, counted since leviathan started (config `max_cost_all`); 0 = off |
| `/context` | window/prompt estimate/history cap/trim/compact/spend summary |
| `/compact [light\|balanced\|aggressive\|off]` | set profile + run economy pass now (idle only) |
| `/trim [on\|off\|filter on\|off\|tokens <n>]` | configure tail/trim filter and run pass |
| `/pin [text]` | pin text or selected block(s) inline into context |
| `/unpin <label\|id>` | remove context pin |
| `/peek <ctx://...\|path>` | expand elided context body (first 40 lines notice) |
| `/refs` | collect ctx:// references in transcript |
| `/ask [question]` | submit prompt with selected blocks / pendingAskContext attached (works with v/V + /ask) |
| `/summarize [blocks]` | stage summarization prompt in composer from selection/last response |
| `/rename <name>` / `/describe <text>` | session metadata (description supports `clear`) |
| `/fork [title]` | deep-copy active session (ui_timeline+forked_from); active unchanged |
| `/session [show\|list\|export]` | metadata / list / portable export to /tmp |
| `/tree` | session tree (forked_from + sub-agent parent nesting; active marked `*`) |
| `/cwd [path]` | show/change session CWD (process chdir + sessionCwd) |
| `/attach <file>` | stage file in fenced block into composer (cap 256KB) |
| `/export [chat\|dump]` | alias of debug exports (dev gate still applies) |
| `/tools [list\|run <name> [json]]` | list rootAgent tools; run tool inline when idle |
| `/agents [list\|launch <name>]` | list subagents; launch resolved agent manifest |
| `/workflows [list\|run <name>]` | list workflows; run and route to Workflow page |
| `/relics [list\|probe <name>]` | list relics; open Relic page (probe = open page) |
| `/feeds [list\|sample <name>]` | list feeds; open Feed page |
| `/settings [section]` | route to hub Settings (section arg not yet focused) |
| `/keys` | open contextual help sheet |
| `/field [on\|off\|next\|prev\|shader <id\|idx>\|intensity <pct>\|speed <permille>\|interval <ms>\|alpha <pct>]` | live field controls + persist |
| `/zen` | toggle zen mode |
| `/copy [last\|all\|selection]` | copy transcript text to /tmp fallback + notice |
| `/search <query>` | search rendered transcript lines (first 12 matches) |
| `/edit [name]` | open a manifest in `$VISUAL`/`$EDITOR`: the agent's own, or a tool, feed, relic, workflow or agent it imports |
| `/reload [manifests\|ui]` | refresh manifests (dashboard + agent) / reload ui prefs |
| `/explain` | stage explanation prompt from selection/last response |
| `/thoughts`, `/truncate`, `/raw`, `/theme [graphite\|neon]` | existing toggles |
| `/clear`, `/stop`, `/continue`, `/replay`, `/quit` | existing lifecycle |
| `/cp-all` | copy transcript to file |
| `/artifacts` | artifact page: every key, version and a preview (same as `Ctrl-A`) |
| `/artifacts <args>` | hand the arguments to your own manager (`~/.pi/agent/bin/art`) |
| `/manifests`, `/sessions` | surface inspection / recent sessions |
| `/voice`, `/server` | documented TODO stubs (honest not-implemented notice) |

## Sync notes / documented gaps
- `/budget`, Settings MODEL "Session Money Cap", `--max-cost`, manifest `runtime.max_cost_usd` all hit `Agent::setMaxCostUsd`; `/budget` also persists config `max_cost`.
- A cap needs a price. leviathan ships prices for the DeepSeek v4 models only; give any other model one in Settings, Model, Money, or in `~/.config/leviathan/prices`, one line each: `provider/model = input output [cached input]` in dollars per million tokens. `nvidia/* = 0 0` covers a whole provider and means free. The file is read again when it changes.
- Config `retry_patience` (seconds, default 90): how long one request waits in all for a limited provider when no other engine is left. With an `alt` or `fallback` to go to it is 45 at most.
- `thinking`/`max-tokens`/`temperature`/`trim`/`compact` profile mutate live AgentConfig only — agent.yml manifest is NOT rewritten (documented gap; dedicated manifest settings pages will bind YAML later).
- Settings keys → config tier (`provider`, `model`, `manifest_dir`, `manifest_dirs`, `system_prompt`, `max_cost`, `tui`); manifest runtime keys → AgentConfig (per-manifest override wins at launch per resolveEngine rules).
- Extra manifest roots: env `LEVIATHAN_MANIFEST_DIRS` (colon list) + `manifests-lab` auto sibling + config `manifest_dirs`; Settings MODEL "Extra Manifest Dirs" edits live env/config/cache.
- `/tree` currently renders fork/subagent parent relationships from session metadata; full pi-style in-TUI tree navigation/branch switching is still a follow-up.
