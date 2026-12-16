# MK3 agent-lib-cpp — Continuation Prompt

You are continuing work on Cortex-Prime MK3, a C++ agent runtime.
This is a handoff from ~42 commits across a tuning/building/testing sprint.

## BUILD / VERIFY — read this first

```
make all -j$(nproc)     # build (touching a shared header = ~3 min on 20 cores)
make install            # REQUIRED: the PATH binary is ~/.local/bin/cortex-mk3
make test-compaction    # compaction invariants (16 assertions)
make test-pill          # pill dock geometry (colour-blind-terminal proof)
make eval               # live headless evals on deepseek-v4.1-flash, cheap
make chat-draw-bench    # per-frame chat draw + ctx-meter cost
```

**`make install` is not optional.** Rebuilding only refreshes the repo binary;
the operator runs `cortex-mk3` from PATH. A whole cycle was lost to this once.
If a change "does nothing", check the binary timestamp first.

Profiling: `CORTEX_FRAME_LOG=/tmp/f.log` appends slow frames with the section
name plus any ScopedProbe over 2ms. Dev mode shows `idle Nms` / `Nms Mfps` in
the app bar. FPS counts *presents*: an idle app correctly presents little, so a
low number there is not a slow loop.

Provider gotchas (opencode-go): requests need `x-opencode-session`; `top_k` is
rejected; `OPENCODE_GO_API_KEY` must win over the Zen key; the model window
lives in `limit.context`, not `context_length`. Free tier is only `beam-free`
(never emits an action — unusable) and `iceman-contributor-free` (works, needs
`completion_policy: promote`).
## PROJECT

```
Repo:  git@github.com:Trafexofive/agent-lib-cpp
Branch: feat/inkcell-agentshell
Binary: ./cortex-mk3
Build:  make cortex-mk3
Test:   make test-parser | make test-protocol   (both must report 0 failed)
```

## ARCHITECTURE — STRICT LAYER SEPARATION

```
Harness (--harness / manifests/harness/default.md):  Protocol ONLY. XML format, self-check, tags, rules.
Persona (--system):                               Behavioral/tonal framing ONLY. No tools, no protocol, no examples.
Tools (tool.yml):                                 Auto-loaded schemas. Descriptions at source.
Agent (agent.yml):                                Which persona, which tools, which model.
```

**This separation is non-negotiable.** The user will reject any work that mixes layers.

## KEY FILES

```
src/core/agent.cpp          828l  — constructor, core loop, prompt building
src/core/agent_tool_dispatch.cpp    343l  — dispatch, script exec, tool mgmt, reload, session persist, subagents
src/core/agent_session.cpp  107l  — save, load, dump, clear, undo
src/core/agent.hpp          125l  — single header for all 3 cpp files
src/manifest/manifest_loader.hpp 501l  — ManifestLoader (loadAgentConfig, loadToolManifest, loadRelicConfig)
src/manifest/mini_yaml.hpp      129l  — shared YAML parser (ManifestYaml)
src/manifest/manifest_autoload.hpp 144l — recursive manifest directory scanner
src/core/types.hpp           — AgentConfig, ToolDef, AgentContext
src/relics/reliquary.hpp  — session_journal, state_checkpoint + HTTP relic dispatch
src/workflows/workflow_engine.hpp — WorkflowEngine (load, toXml, step parsing)
src/providers/generic_openai.cpp — CURL retry, JSON parsing, streaming
manifests/harness/default.md    — protocol enforcement prompts
main.cpp                     1218l — CLI, config loading, manifest autoload
```

## CURRENT CAPABILITIES

| Feature | Status |
|---------|--------|
| 14 built-in tools (exec, list, grep, fs_read, fs_write, json, web_fetch, ask_tool, context_pin/peek/unpin, reload_manifests, disable/enable_builtin) | ✅ deployed |
| Synchronous script tool execution (returns actual output, no PendingTool stubs) | ✅ T17 fixed |
| Session persistence for dynamic tools (tools survive process restarts) | ✅ T04 fixed |
| Relic dispatch (built-in + HTTP fallback for Docker relics) | ✅ T12, T20 fixed |
| Kind-based manifest filtering (top-level `kind` field checked) | ✅ T16 fixed |
| CURL transient error retry (RECV_ERROR, SEND_ERROR, etc.) | ✅ deployed |
| Workflow engine (step parsing, params rendering, list-item YAML fixed) | ✅ deployed |
| Disable/enable builtins at runtime | ✅ deployed |
| Hot-reload tool manifests mid-session | ✅ deployed |
| Multi-generation self-improvement (agent creates + improves + chains tools) | ✅ verified |
| Production-scale manifest module (cpp-refactor-suite: 19 manifests, 1074 YAML) | ✅ in modules/ |
| `--iterations/-X <n>` CLI flag | ✅ deployed |

## REMAINING HIGH-ROI WORK

```
T03  — manifest max_iterations should override AgentConfig automatically (not just via CLI flag)
T09  — workflow step variable resolution (${step.output} piping)
T13  — feed auto-refresh (refresh_seconds parsed but never triggers)
T18  — workflow depends_on implementation
T19  — custom tools appear twice in system prompt (dedup)
T06  — system prompt cached mid-turn, doesn't rebuild after reload
T07  — server mode (--serve)
T21  — enable_builtin doesn't restore actual tool schemas (re-registration missing)
T25  — feed engine requires runtime+entrypoint, declarative feeds fail
T26  — disable_builtin param name mismatch (LLM sends "tool" not "name")
T28  — path traversal not blocked in manifest entrypoint paths
```

## BUILD & TEST

```bash
# Build
make cortex-mk3

# Full clean (header changes need this)
rm -rf build && make cortex-mk3

# Smoke test
make smoke

# All tests
make all-tests

# Run agent
./cortex-mk3 --raw --harness manifests/harness/default.md --provider deepseek --model deepseek-chat -p "hello"

# With custom iterations
./cortex-mk3 --iterations 30 --raw --manifest-dir /path/to/manifests -p "do stuff"

# Protocol test
make test-protocol

# Install system-wide
sudo make install
```

## GOTCHAS

1. **Header changes require full `rm -rf build` rebuild.** Stale .o files with different class layouts = segfault. The makefile dependency tracking isn't reliable for header changes.

2. **deepseek-chat ~60% protocol compliance** — the LLM produces bare text ~40% of turns regardless of harness quality. This is model-level, not code-level. deepseek-v4-pro has ~100% compliance but is slower and more expensive.

3. **Never mix harness/persona/tools layers.** If you add a tool description to the harness prompt, the user will notice. Tools belong in tool.yml only.

4. **iterations.md is the source of truth for debugging.** The user reads iterations.md to verify changes. All prompt improvements must be VISIBLE there.

5. **AgentConfig iterationCap defaults to 20.** Override via `--iterations N` or manifest `max_iterations`.

6. **deepseek-v4-pro** is near-100% compliant; `deepseek-chat` drifts out of protocol on roughly 1-in-3 simple Q&A turns and recovers when a result tag is injected. Use `chat` for cheap iteration, `v4-pro` for accuracy-sensitive work.
