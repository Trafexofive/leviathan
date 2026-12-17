# harness-analyst — full-session debugging agent (4M)

Specialized analysis agent for LEVIATHAN sessions: loads raw turns + metadata +
state checkpoint + rendered chat snapshot via `session_bundle`, then audits with
SubQ Savant 4M + Snap decisions (`context_analyze`). Trim/compaction disabled so
the full session fits one 4M context request.

Launch:

```bash
leviathan -m harness-analyst
# then ask: load session substrate-1797539193025 and analyze
```

Or use tools directly:

```bash
python3 manifests/tools/session_bundle/session_bundle.py '{"session_id":"substrate-1797539193025"}'
python3 manifests/tools/context_analyze/probe_analyze.py \
  '{"context_file":"/tmp/leviathan-session-bundle-substrate-1797539193025/raw_turns.md",
    "task":"audit session substrate-1797539193025","mode":"both"}'
```
