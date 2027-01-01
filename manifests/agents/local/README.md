# local

A coding agent for a small model on your own GPU.

```bash
make local-up                      # llama-server on :8080, model from LOCAL_MODEL
leviathan -m local                 # chat
leviathan -m local --headless -p "fix the failing test"
```

| | default | local |
|---|---|---|
| Tools | about 30 | 6 |
| Prompt files | about 38 KB | about 2 KB |
| Context | append-only, cache-stable | rebuilt from the log every step |

**Context.** The transcript is kept whole as a log, and each request is a view of it: finished steps as
one line with an excerpt, every file you touched once with the text on disk now, the last two steps
verbatim. A shortened step names `ctx://step/<id>`, and `context_peek` brings the full text back. Knobs
are under `runtime.context` in `agent.yml`, explained in
[docs/CONTEXT_MODES.md](../../../docs/CONTEXT_MODES.md).

`--context-mode append` runs the same agent with the cache-stable layout.

Another server: set `LLAMACPP_BASE_URL`, or use `-P ollama -M <tag>` (`OLLAMA_BASE_URL`).
