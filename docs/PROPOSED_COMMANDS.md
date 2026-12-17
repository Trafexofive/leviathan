# Proposed missing slash commands (operator denoise gate)

Existing surface already covers: help/clear/thoughts/truncate/raw/theme/manifests/sessions/cp-all/artifacts/model/models/provider/continue/replay/explain/stop/quit/debug/rename/describe/fork/session/tree/context/compact/trim/pin/unpin/peek/refs/cost/budget/cwd/export/attach/ask/summarize/thinking/max-tokens/temperature/tools/agents/workflows/relics/feeds/settings/keys/field/zen/copy/search/reload/voice/server.

Implemented 2026-12-17 (low-risk batch): `/new`, `/stats`, `/doctor`, `/undo`, `/redo`, `/expand`. Still candidates:

| Candidate | What it does | Notes / recommendation |
|---|---|---|
| `/resume [id|last]` | Resume session by id/prefix/last from chat | high QOL; pairs with `/session list` |
| `/manifest <cmd>` | list/validate/import/export/fork/archive/disable/enable + open config | exposes package manager from chat; CLI parity |
| `/retry [n]` | Retry last failed action/turn or selected block | history semantics need care; discussion item |
| `/forkpoint [block]` | Fork session from selected block boundary | needs block-level branch model (currently session-level fork) |
| `/snap <question>` | Ask SubQ Snap (/v1/systemone) typed decision directly for operator query | exposes decision layer; needs live key/fallback notice |
| `/memory ...` | Read/write memory graph entries | backend memory module not wired in LEVIATHAN yet |
| `/term ...` | Terminal/PTY pane management | operator explicitly deferred terminal management to later |
| `/mcp ...` | MCP server tools | no MCP runtime yet |

Recommendation next: `/resume`, `/manifest` (package ops), `/retry` (after history semantics), `/snap` (decision probe).
