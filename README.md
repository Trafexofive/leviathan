# LEVIATHAN

A C++17 agent harness for long-running coding work: a contained XML action loop, YAML manifests for agents and
tools, sandboxed exec, resumable sessions, and an inkcell terminal UI.

**Status:** active · v3.1.0 · checked 2026-12-20
Works: the agent loop, multi-provider backends, tools and sub-agents, sessions with forks, the TUI, and the
`leviathan serve` S1 subset (REST, SSE, `/ws/v1`, OpenAI-compatible `/v1/chat/completions`). Not yet: Snap gates
inside the C++ loop, a `context: contextmax` manifest keyword, server snapshots and federation. See Limitations.

> **SubQ Contextmaxxing entry.** How LEVIATHAN uses SubQ Savant (4M context) and SubQ Snap, the measured demos
> and the competition links are in [`docs/CONTEXTMAX_ENTRY.md`](docs/CONTEXTMAX_ENTRY.md) and
> [`docs/SAVANT_USAGE.md`](docs/SAVANT_USAGE.md).

## Build

Needs g++ with C++17, GNU make, libcurl, jsoncpp, readline and md4c, plus **inkcell** checked out next to this
repo (`../inkcell`, or set `INKCELL_ROOT`). inkcell is the author's TUI library and is **not public yet**, so
the binary can't be built from public sources today.

```sh
sudo pacman -S --needed curl jsoncpp readline md4c   # Arch; same packages elsewhere
make -j"$(nproc)" install                            # -> ~/.local/bin/leviathan (PREFIX=~/.local)
```

Tests are Makefile targets: `make all-tests`, or one at a time (`make test-parser`, `make test-protocol`,
`make test-context`, ...). `make eval` runs live provider evals and needs a key.

## Run

```sh
leviathan                                   # inkcell TUI: hub + chat
leviathan -m default                        # pick an agent from manifests/agents/
leviathan --provider subq --model subq-savant-1.4 \
  --no-session --ephemeral --no-ansi run -p "explain this repo"   # headless one-shot
leviathan --provider subq --model subq-savant-1.4 --dry-run run -p "ping"   # check config, no model call
leviathan serve                             # REST + WebSocket server
```

Config lives in `~/.config/leviathan/config` (`leviathan config set provider subq`). API keys come from the
environment only: `SUBQ_API_KEY`, `ANTHROPIC_API_KEY` (or pi's OAuth store), `GEMINI_API_KEY`, and the usual
OpenAI-compatible provider keys. Never commit them.

## How it works

The XML protocol keeps model-visible history explicit; the runtime owns `<result>` blocks:

```xml
<thought>Reasoning and planning.</thought>
<action type="tool" name="list" id="a1" mode="sync">
  {"path":"src","max_entries":30}
</action>
<result id="a1" ok="true" ms="1.2" bytes="400">
  Full runtime result.
</result>
<response final="true">Operator-facing answer.</response>
```

Sessions, archives and dump tooling keep completed work inspectable, while
operators choose whether each kind of history is kept whole, trimmed or
summarized. The protocol authority is [`docs/protocol/CANON.md`](docs/protocol/CANON.md).

- **Providers** sit behind one `ILlmProvider` interface: OpenAI-compatible backends, SubQ, Anthropic (native
  Messages streaming), Gemini, and local models.
- **Tools and sub-agents**: shell, filesystem, search and context tools, background exec sessions, multi-file
  `apply_patch`, delegated agents. Exec can run under bubblewrap (read-only root, writable workspace, private
  `/tmp`, optional network namespace).
- **Manifests**: providers, models, prompts, tools, sub-agents, workflows, limits, a money cap, sandbox and
  context policy, all YAML. `manifests/` is production; `manifests-lab/` is opt-in.
- **Context policy**: trim and compaction profiles with archive-first elision (`ctx://` refs), or both off for
  uncompacted long sessions; `context_pin` keeps whole files in view.
- **Sessions**: JSON under `~/.leviathan/`, resumable, `/fork` with lineage, sub-agent tree.

More: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), [`docs/COMMANDS.md`](docs/COMMANDS.md),
[`docs/SERVER_MODE.md`](docs/SERVER_MODE.md).

## Layout

| Path | What |
|---|---|
| `src/` | runtime: agent loop, XML protocol parser, providers, tools, feeds, sessions, server, inkcell UI, CLI |
| `manifests/` | production manifests: agents (default, brainstormer, deepsearch), harness, system, persona, tools, commands |
| `manifests-lab/` | experimental/lab modules + `tools/context_discover` (SubQ Snap pin-set discovery) |
| `evals/` | offline eval scripts, contextmax manifest fixture, live eval cases |
| `demo/` | 2-min video script + honest offline transcript |
| `docs/` | competition brief, Savant usage, submission checklist, X post, commands, protocol, continuity |
| `scripts/` | live eval runners (`eval.sh`, `eval_compaction.sh`), QA scripts |
| `tests/` | protocol fixtures, integration/harness tests, real-scenario runner |
| `Makefile`, `main.cpp`, `server_main.cpp` | build system + CLI/server entrypoints |

## Limitations

- No `context: contextmax` manifest keyword yet — use the disable-trim/compaction
  configuration profile (`evals/contextmax-agent/agent.yml`); default agent
  still trims/compacts at 30k tokens.
- No `prompt_cache_key` / `x-session-id` header yet; cached tokens are parsed if
  the provider returns them.
- Snap gates are not wired into the C++ agent loop; Snap is integrated through
  the Python discovery tool (manifest tool + CLI).
- `thinking_level` is a prompt hint; API `reasoning_effort` defaults to `high`
  for SubQ (not mapped from manifest yet).
- SubQ pricing row is absent from `src/core/cost.hpp`; tokens/cached are tracked
  and SubQ is currently free, so `/cost` shows `$0`.
- No automatic whole-repo prompt packing yet: use discovery + pinning/attach.
- Server mode S1 subset is live (REST sessions API + /ws/v1 with hello/welcome, attach/replay, async prompt streaming, queue, steer/cancel, idempotency, fan-out); full actor snapshots/peer federation pending.
- `/tree` renders fork/subagent relationships; full interactive branch switching
  is a follow-up.

## License

[MIT](LICENSE). LEVIATHAN continues the codebase that lived at
[`Trafexofive/agent-lib-cpp`](https://github.com/Trafexofive/agent-lib-cpp) (CORTEX MK3). SubQ Savant and SubQ
Snap are third-party models from Subquadratic (<https://subq.ai>).

```
GODSPEED
```
