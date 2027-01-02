# What the runtime did to the modules

2027-01-01. Found by writing 73 manifest modules and playing them, and the
ones that were here already, through the real binary with a scripted model
(`make play`, `evals/play/`). On the runtime before this work (a78e29f) 71 cases
ran and 45 of them failed. After it none of the ones that run fails.

Ranked by how many modules each one touches. "Shown by" is the module that
tripped over it. Line numbers of fixed items are from a78e29f, of open ones from
this branch.

## Open: proposals, best first

| # | Finding | Shown by | Where | Proposal | Size |
|---|---|---|---|---|---|
| 1 | The runtime neither fills in `input_schema` defaults nor checks types. `tree {"max_depth": "deep"}` answers "Value is not convertible to Int"; an unknown parameter is ignored. All new tools do it themselves in `_shared/modkit.py`. | every script tool | `src/core/agent_tool_dispatch.cpp:429` | `SchemaValidator` and `applyDefaults` already exist in the workflow engine. Move both next to `yaml_json.hpp`, call them before every dispatch (tool, relic endpoint, feed tool), coerce "5" to 5, and answer with the parameter's own description. | M |
| 2 | A workflow's `import.tools` is read and never used. Its steps run with the calling agent's grants, so `ship-check` fails on an agent without `git_status`. | 11 of 13 workflows | `src/workflows/workflow_engine.hpp:182`, `src/core/delegate/workflow.cpp:52` | At load, compare the import with the agent's tools and report what is missing. Better: bind the workflow's own tools with `ManifestLoader::bindTool` and let only its steps use them. | M |
| 3 | `${input.x}` is pasted into shell text. Every workflow that runs a command writes `'${input.x}'` and breaks on a quote in the value. | repo-intake, debug-crash, release-notes, wait-until, smoke-test | `resolveString`, `src/workflows/workflow_engine.hpp` | A filter: `${input.x\|sh}` quotes for the shell, `\|json` for JSON, `\|trim` drops the final newline (`release-notes` needed `printf %s "$(...)"` for that). | S |
| 4 | Skills are cut at 900 bytes and prompt files at 1200, the same for a 4k and a 4M window. 4 of the 10 shipped skills are longer, up to 21 KB. The cut now says where the rest is. | inkcell, manifest-architect, manifest-expert, manifest-schemas | `src/manifest/manifest_loader.hpp:1567` | `context.skill_bytes` in agent.yml, default 900. Or a `skill` tool that reads one on demand, so the card stays small. | S |
| 5 | A package cannot carry shared code. `tools/_shared/modkit.py` works because every tool sits two directories below it; installing one tool alone leaves it behind. | all 34 new tools | `src/cli/commands.hpp` (`manifest import`) | `implementation.shared: [../_shared]` in tool.yml, copied on import and put on `PYTHONPATH`. | M |
| 7 | Feeds are all "refresh at the end of the context". Nothing can push when something happens. | failed_units, journal_errors, git_repo | `src/core/agent_prompts.cpp:520` | `delivery: inject` with `on_change: true`: poll between actions, add a `<feed>` block only when the answer differs. PLANNED.md asks for both kinds. | M |
| 8 | `timeout` on a workflow step is parsed and ignored. | perf-compare, wait-until | `src/workflows/workflow_engine.hpp:1082` | Pass it to `executeTool` as `timeoutSec`; the script runner has the mechanism. | S |
| 9 | A reference to a step that does not exist becomes the text `null` without a word. | host-health, local-model-check | `resolveString`, `src/workflows/workflow_engine.hpp` | Check references against step ids at load; at run time add a diagnostic. | S |
| 10 | A relic endpoint has a description but no schema, so the model learns its parameters from prose. | memory, searxng, ntfy, llama_cpp | `RelicEndpoint`, `src/relics/docker_dispatcher.hpp` | `params:` per endpoint, shown in the card and checked by item 1. | S |
| 12 | Loading one agent reads and parses the same agent.yml about nine times. | every agent | `src/manifest/manifest_loader.hpp` | Parse once into a `LoadedManifest` and hand that to the loaders. | M |
| 13 | A human step in a workflow answers itself with its default. `production-deploy` would approve its own gate (read from the code: its run stops earlier, its `code-quality` agent does not exist). | production-deploy | `src/core/delegate/workflow.cpp:140` | Ask through the `ask_tool` handler; without a TTY stop the run instead of taking the default. | S |
| 14 | A relic starts on demand and never stops. | all relics | `src/relics/docker_dispatcher.hpp` | `idle_stop: 15m`, or stop on session end when this session started it. | S |
| 15 | Agents have no hooks or rules, so "run the formatter after a write" has to be prose. | native-dev | PLANNED.md | `hooks: { after_tool: [{ match: fs_write, run: ... }] }`, through the same dispatch as tools. | L |

Number 13 is the one to take first if `production-deploy` is ever used for real.

## Fixed on this branch

| # | Was | Modules it held back | Where |
|---|---|---|---|
| 1 | Two YAML readers, both partial. The manifest one agreed with PyYAML on 12 of 179 tracked files: `temperature: 0.36` became 0, `2026-01-01` became 2026, scripts in `\|` lost indentation and `#` lines, `enum: [a, b]` inside braces became text, tool examples merged into one. Agrees on all 179 now, and workflows use the same reader. | all | `mini_yaml.hpp:222`, `yaml_json.hpp:18`, `workflow_engine.hpp:26` |
| 2 | The result tag showed the first of `content`, `output`, `stdout`, ... and dropped every other field. A failure with output lost its error, a failure with an error lost its data, a script's stderr was lost. | all script tools | `agent_run_helpers.hpp:359` |
| 3 | Every registered feed ran on every turn, one after the other, other agents' included. `interval_secs` was parsed by nothing, and each feed ran twice at load. | 11 feeds | `agent_prompts.cpp`, `feed_engine.hpp:140` |
| 4 | Bare names of feeds, relics, skills and workflows did not resolve to the shared manifests, without a word on stderr. | 11 feeds, 4 relics, 13 workflows, 10 skills | `manifest_loader.hpp:1060` |
| 5 | An unknown workflow reported success with no steps, and the model never saw what a workflow produced, only its step names. | 13 workflows | `workflow.cpp:31`, `dispatch.hpp:295` |
| 6 | Conditions compared pasted text: `0 == 0` was false, `<` tested for non-empty. `${a.b.c}` and ids with a hyphen did not resolve. Input defaults were ignored. A failed step lost its answer. `map` and `reduce` ran one body step. `return` in a branch did not end the run. | 8 workflows | `workflow_engine.hpp:1031` |
| 7 | A relic imported by path was never registered. | 4 relics | `manifest_loader.hpp:1089` |
| 8 | The documented `endpoints:` map was ignored: always `/name`, GET only without parameters, no query, 5 s limit, empty error on HTTP 4xx and 5xx. | 4 relics | `docker_dispatcher.hpp:90` |
| 9 | A relic whose container died was waited for in silence, then "Failed to start container". The exit code and the end of its log come back within seconds now. | searxng | `docker_relic.hpp` |
| 10 | The JSON body of a relic call was freed before curl sent it. | 4 relics | `docker_relic.hpp:162` |
| 11 | A feed that prints text was frozen at its first answer; one that prints a JSON list threw. | any text feed | `feed_engine.hpp:392` |
| 12 | `grep {"pattern": "TODO"}` was refused as an empty body because it has no path. | grep, list, tree | `parser.cpp` |
| 13 | `leviathan run -m NAME`, the form in the help, started the default agent. | every agent | `options.hpp:569` |
| 14 | A compiled tool imported by bare name lost its build step. | binary tools | `manifest_loader.hpp` |

## Second round, same day

Six configurable feeds, ten tools, two REST relics, six slash commands. What the
runtime did to them:

| # | Finding | Shown by | Where | Proposal | Size |
|---|---|---|---|---|---|
| 16 | Only feeds can be set up in an import. A tool cannot be pinned to one database, one host or one directory, so the model is told in prose. | pg_query, ssh_run, sqlite_query, mcp, checkpoint | `loadTools`, `src/manifest/manifest_loader.hpp` | The feed form for tools and relics: `{ use: pg_query, as: shop_db, with: { dsn: ... } }`, pinned parameters taken out of the schema the model sees. | M |
| 17 | The news of a feed is in the prompt for one step and then gone: the end of the context is rebuilt and never kept. | watch | `src/core/agent_prompts.cpp` | Number 7: write a change into the transcript as a `<feed>` block. | M |
| 18 | MCP works through one generic tool, so the model needs two calls before it knows a server's tools. | mcp | `loadTools` | `import.mcp: [server]`: list once at load, one tool per MCP tool with its real schema, one process per session. | L |
| 19 | A server-backed tool starts its server on every call: clangd 1 to 3 s, longer on a big tree. | lsp, mcp | `tools::Tool` | `implementation.keep_alive: 10m`: the script stays up and gets one JSON line per call. | M |
| 20 | Slash commands exist only in the chat screen. `leviathan run -p "/fix make test"` sends the text as it is, and `make play` cannot reach them. | all commands | `src/ui/chat/chat_command_catalog.hpp` | Move discovery and expansion to `src/manifest`, call it from both. | S |
| 21 | A command with the name of a compiled one never runs and nobody says so. `undo` became `rollback` for that. | rollback | same | Warn at discovery. | S |
| 22 | `exit_code` disappears from a successful result: the result tag only shows it on failure. | terminal (renamed to `ended_with`) | `src/core/agent_run_helpers.hpp` | Keep the field in the body whenever it is not 0. | S |
| 23 | Any agent can poll any feed the process knows, imported or not. | watch | `src/core/delegate/action.cpp` | Refuse a feed outside the agent's import, as tools do. | S |

Fixed in this round: feed parameters through the process environment (was open
number 11), a feed's schema defaults never filled in, feeds polled twice when the
prompt was built twice for one turn, a loaded session replacing the feeds of its
manifest, remote relics without a base address or headers.

## Third round, 2027-01-02: editing while it runs

| # | Was | Where |
|---|---|---|
| 6 | `manifest validate` passed nearly anything, and failed with "stoi" where it did not. It names file and line now, for what an agent imports too. | `src/manifest/manifest_check.hpp`, `ManifestLoader::scan` |
| 24 | `manifest_reload` never saw an edit to a feed, relic or workflow (kept for the whole process), kept what was no longer imported, dropped `--provider/--model`, and could stop half way. | `src/core/agent_live.cpp` |
| 25 | Nothing looked at the files of a running agent. They are followed now, and `make play ONLY=live:` plays it. | `src/core/agent_live.cpp` |

## Not played here

Modules that need something the machine lacked are listed as skipped by
`make play`, with the reason. See the pull request for the list of this run.
