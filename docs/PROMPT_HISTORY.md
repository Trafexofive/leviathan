# Prompt History — persistence & scope

- Stored line-escaped (`\\`, `\n`, `\r`, `\t`) one entry per line, capped at 500
  entries, consecutive exact duplicates skipped, draft restored when leaving
  history (Up/Down) at bounds, Esc exits history.
- Default scope: **per working directory**. File path:
  `${XDG_CONFIG_HOME:-~/.config}/leviathan/history/<slug>-<hash>.txt`
  (canonicalized CWD; legacy `~/.leviathan_history` seeds first run).
- Configuration: **Settings · CHAT → Prompt History** (`Per-CWD` | `Global`),
  persisted in `ui.json` as `prompt_history_scope`.
  - `Global` uses `.../leviathan/history/global.txt` shared by all CWDs.
- **Recursive (documented, not implemented yet):** future mode that walks
  parent/child registered CWD histories to merge prompts across a project
  tree. Kept out until operator asks; per-CWD + Global cover current flows.
- Slash `/cmd` argument completion reads this same history (most recent
  invocations of the same command first, deduped), plus rich suggestions.
