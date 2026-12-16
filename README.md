# LEVIATHAN

**A context-first agent harness for long-running coding work.**

Leviathan is a C++17 agent runtime and terminal interface built around a
simple goal: give an agent enough durable context to do real work. It keeps
tool results, sub-agent work, session history and operator-visible reasoning
inside a controlled protocol loop instead of relying on a chat wrapper.

The harness is deliberately agnostic to any one model, provider or use case.
The provider layer is replaceable, agents and tools are loaded from manifests,
and runtime behavior can be configured per agent. It is useful today and
becomes more capable as model context windows grow.

## What it provides

- **Contained agent loop** — structured actions, runtime-owned tool results,
  explicit turn completion and bounded iteration.
- **Multi-provider support** — OpenAI-compatible backends, local models and
  hosted providers through a shared `ILlmProvider` interface and provider
  factory.
- **Tools and sub-agents** — shell execution, filesystem operations, search,
  feeds, delegated agents and join/wait workflows.
- **Manifest-driven configuration** — providers, models, prompts, tools,
  sub-agents, workflows, iteration limits, sandbox policy and context behavior
  are declared in YAML and can be extended by other agent trees.
- **Configurable context policy** — manifests can enable or disable trimming
  and compaction, choose retention rules and control cooldowns and triggers.
- **Persistent sessions** — resumable conversations and session exports.
- **Terminal interface** — a live hub and chat instrument with compact,
  stream and canvas views.
- **Operator controls** — session checkpoints, prompt export, dry-run
  validation, live steering, provider/model switching and session dumps.

## Quick start

```bash
make -j"$(nproc)"
make install
```

`make install` places `leviathan` on `~/.local/bin`, alongside the current
runtime-compatible executable.

```bash
# Interactive terminal interface
leviathan

# Run a manifest
leviathan -m coder

# Run one task headlessly
leviathan --ephemeral --no-session \
  --provider opencode-go --model deepseek-v4-flash \
  run -p 'list path=. max_entries=20'
```

For a provider-specific setup, use the CLI help and provider listing:

```bash
leviathan --help
leviathan list --providers
leviathan list --models
```

API keys can be supplied through environment variables or the existing provider
authentication/configuration mechanisms.

## Context model

The protocol keeps model-visible history explicit:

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

The runtime is responsible for `<result>` blocks; the agent cannot forge them.
Tool and sub-agent output remains in the active history according to the
manifest's trim and compaction policy. Sessions, archives and dump tooling
keep completed work inspectable, while operators can choose whether each kind
of history is kept whole, trimmed or summarized.

This is the harness's modular context model: provider, protocol, policy,
tools and UI are independent surfaces. A provider or model can be swapped
without changing the agent protocol or tool implementation.

## Repository map

| Path | Purpose |
|---|---|
| `src/core/` | Agent loop, manifests, prompts and sub-agents |
| `src/protocol/` | Streaming structured protocol parser |
| `src/providers/` | OpenAI-compatible and provider-specific clients |
| `src/tools/` | Built-in tools and execution sandbox |
| `src/session/` | Session persistence and export |
| `src/ui/` | Terminal interface |
| `src/cli/` | CLI parsing, commands and server mode |
| `manifests/` | Agents, harness rules, tools, feeds and prompts |
| `src/providers/` | Provider factory and OpenAI-compatible adapter |
| `src/manifest/` | YAML manifest loading and cataloging |
| `src/workflows/` | Declarative workflow definitions and execution |
| `docs/` | Architecture notes, protocol authority and operator material |
| `tests/` and `src/testing/` | Unit and integration coverage |

The protocol authority is [`docs/protocol/CANON.md`](docs/protocol/CANON.md).
The live implementation backlog is [`TODO.md`](TODO.md).

## Build and test

```bash
make -j"$(nproc)"
make test-parser test-ui-model test-chat-scene
make test-protocol
make test
```

Build requirements include a C++17 toolchain and the repository's native
dependencies. The terminal interface also uses the sibling UI library expected
by the build system.

## Status

Leviathan is an actively developed harness with a stable core, a terminal
interface and resumable sessions. It is released as an independent project,
with work informed by the capabilities of modern and future large-context
models rather than tied to a single launch event or deadline.

Some public demonstrations and evaluations exercise long-context behavior:
repository-scale analysis, whole-session continuity and cross-document work.
These are concrete applications of the harness, and a public hackathon provides
one reason to demonstrate them. The hackathon is a proof context, not the
project's architecture or identity.

## License

Repository contents are licensed under [MIT](LICENSE).
