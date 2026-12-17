# default — the primary general agent module

`manifests/agents/default/` is a complete, homogenous module (same shape as
`manifests/agents/deepsearch/` and `manifests/agents/coder/`):

```
default/
  agent.yml            orchestrator: deepseek-v4.1-flash + free fallback,
                       full tool surface, archive_first compaction
  USER.md              operator ground-truth context (<user_context>)
  agents/
    scout/             read-only discovery (free subq-savant, promote)
      agent.yml  system.md  persona.md
    worker/            implementation (deepseek-v4.1-flash, fallback free)
      agent.yml  system.md  persona.md
  workflows/
    deep-dive.yml      scout -> worker sequential pipeline
```

## Which agent boots bare?

1. `-m <name>` / manifest path — always wins.
2. Resumed session's agent (`-c` / `--session`).
3. **Configured default agent**: Settings → SESSION → Default Agent
   (`session.default_agent` in `settings.yml`), or env `LEVIATHAN_DEFAULT_AGENT`.
   Falls back to this `default` manifest when unset.
4. `leviathant-builtin-agent` — final fallback only when the configured name
   cannot be resolved (loud stderr notice).

## Tools

exec, grep, list, fs_read/write, json, sleep, squeezer (+ tree), artifact,
ask_tool, context_peek/pin/unpin, web_search/web_fetch (shared with the
deepsearch module), diagram_render (playground/diagram-junky).

## Sub-agents

- **scout** — read-only discovery on the free lane (`completion_policy:
  promote`); never edits.
- **worker** — scoped implementation incl. build/test verification.

The orchestrator keeps research tools for itself (default agent IS the
generalist); delegate when the operator asks for parallel/deep work, or run
`workflows/deep-dive.yml` for a scout→worker pass.
