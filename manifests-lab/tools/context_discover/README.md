# `tools/discovery` — SubQ Snap pin-set discovery (contextmaxxing)

Given a task `X` and a repository tree, answer: **which files should the
4M-context model PIN into its working context for `X`?** Emits a
directory-grouped pin tree with per-file reason / priority / size, token
estimate, and a recommended pin order (optionally constrained to a token
budget).

Built for LEVIATHAN's contextmax / SubQ Contextmaxxing track, but standalone:
pure Python 3 stdlib, no build step, no writes to the repo being scanned.

## Files

| File | Purpose |
|---|---|
| `subq_snap.py` | SubQ Snap Decisions API client + request builder + response parser (validation, auth/rate-limit error handling, retry/backoff, secret resolution). |
| `subq_discover.py` | CLI + manifest tool: repo scan, candidate packing, heuristic scoring, Snap call, budget, tree/json/list renderers. |
| `test_subq_discover.py` | Unit tests (mock Snap response, retries/errors, offline heuristic, tree output, budget, CLI, manifest mode). |
| `examples/example_slash_completion_pin_tree.txt` | Offline example run on this repo for `fix slash completion arg parsing`. |
| `manifests/tools/context_discover/tool.yml` | LEVIATHAN manifest tool wiring (runtime `python3`, entrypoint → this script). |

## Usage (standalone)

```bash
# deterministic offline heuristics (default; no network, no key)
# default output is compact pin order; HIGH only; 30k token budget
python3 tools/discovery/subq_discover.py \
  --task "fix slash completion arg parsing" --path . --offline

# human directory tree (opt-in)
python3 tools/discovery/subq_discover.py \
  --task "fix slash completion arg parsing" --path . --offline --format tree

# delta: exclude files already pinned, cap count
python3 tools/discovery/subq_discover.py \
  --task "trace ask_tool dispatch" --path src/tools --offline \
  --exclude src/tools/builtins/ask_tool.cpp,src/tools/ask_protocol.hpp --max-files 4

# live SubQ Snap decision (subq-snap-1.3, POST /v1/systemone)
export SUBQ_API_KEY=...            # or it is read from ~/.config/zsh/secrets.zsh
python3 tools/discovery/subq_discover.py \
  --task "add a new inference provider row" --path . --live --format json

# budget-constrained pin set + flat list output
python3 tools/discovery/subq_discover.py \
  --task "fix slash completion arg parsing" --path . --offline \
  --budget-tokens 60000 --format list

# task from a file
python3 tools/discovery/subq_discover.py --task-file TASK.md --path . --format json
```

Options:
`--task` / `--task-file`, `--path` (default `.`),
`--format list|tree|json` (default `list`; `tree` for human tree view),
`--budget-tokens N` (default `30000`; `0` selects nothing),
`--min-priority HIGH|MEDIUM|LOW` (default `HIGH`), `--max-files N`,
`--exclude` / `--pinned` (comma-separated or JSON list; delta mode),
`--threshold 0.5`, `--max-candidates 80`, `--max-file-bytes`,
`--excerpt-chars`, `--model subq-snap-1.3`, `--timeout`,
`--offline` / `--mock` (default), `--live`, `--strict-live`, `--quiet`.

Exit codes: `0` ok, `2` usage/scan error, `3` Snap error in `--strict-live`
(non-strict live falls back to heuristics, reports `mode: offline-fallback`).

### Output modes

- **list** (default) — compact primary selection order: rank, priority, path,
  tokens, probability, reason, plus budget-dropped and total lines.
- **tree** — ASCII directory tree of selected files with
  `[PRIORITY p=prob] ~tokens · sizeKB — reason`, header totals, recommended pin
  order (rank, priority, cumulative tokens), root dirs, budget drops, total.
- **json** — full structured result + `pin_tree` string:

```json
{
  "task": "...", "root": "...", "mode": "offline|live|offline-fallback",
  "model": "heuristic-v1|subq-snap-1.3",
  "files": [{"path","dir","bytes","tokens_estimate","language",
             "probability","priority","selected_by","reason"}],
  "selected_set": ["src/ui/chat/chat_command_catalog.hpp", "..."],
  "selection": [...],  // same entries as ordered
  "pin_set": ["..."],  // legacy alias
  "ordered": [{"rank","path","priority","probability","tokens_estimate","cumulative_tokens"}],
  "root_dirs": ["src/ui/chat", "..."],
  "budget_dropped": [{"path","tokens_estimate","priority","reason"}],
  "min_priority": "HIGH", "max_files": null, "excluded_files": 0,
  "totals": {"candidates_evaluated","files_scanned","selected_files",
             "bytes","tokens_estimate","budget_tokens","fits_budget","snap_answers_used"},
  "scan": {"source","total_candidates","skipped_binary","skipped_large",...},
  "fallback_reason": null,
  "pin_tree": "..."
}
```

### Manifest mode (LEVIATHAN script-tool contract)

The script also accepts a JSON params object as `argv[1]` or on stdin and
prints one JSON object (`success`, all structured fields, plus `tree` and
`pin_tree` strings):

```bash
python3 tools/discovery/subq_discover.py \
  '{"task":"fix slash completion arg parsing","path":".","offline":true,"format":"tree"}'
echo '{"task":"...","path":".","offline":true}' | python3 tools/discovery/subq_discover.py
```

`manifests/tools/context_discover/tool.yml` points at
`../../../tools/discovery/subq_discover.py` with `runtime: python3`; no core
C++ wrapper is required. If the manifest loader ever rejects relative paths
outside the tool dir, add a thin `src/main.py` shim that execs this script —
do **not** edit core source.

## Scan / packing behavior

- File list: `git ls-files -z --cached --others --exclude-standard` when the
  root has `.git` (respects `.gitignore`, includes untracked non-ignored
  files); otherwise a recursive walk with a small `.gitignore` reader.
- Skips `.git`, `node_modules`, `vendor`, `build`, `dist`, `out`,
  `.leviathan`, `.cortex`, `.artifacts`, `.pi`, `.venv`, `venv`,
  `__pycache__`, and other common noise; skips binaries (extension + NUL
  sniff) and files > `--max-file-bytes` (default 512 KiB).
- Token estimate = `ceil(bytes / 4)` (approximate; good for budgeting, not
  billing).
- Candidate packing: heuristic pre-rank (task term/synonym groups matched in
  path/basename/content, explicit path mentions in the task, file-type
  weight, plus a small **co-location tiebreak** (+0.12, only when the file
  already has a real task-term match — never threshold-crossing on its own)),
  top `--max-candidates` (default
  80, capped 256) sent to Snap. State = task + repo root + manifest summary +
  per-candidate metadata/excerpt (`--excerpt-chars`), not full bodies — Snap
  judges relevance, LEVIATHAN then pins the real full files.
- Offline heuristic probability: `1 - exp(-raw/3)` (explicit path mentions
  force `0.99`); selected if explicit or `>= --threshold`. Priorities:
  HIGH `>= 0.75`, MEDIUM `>= threshold`, LOW otherwise. Full rationale is
  deterministic (`matched task terms: ...`, `explicitly named in task`).
  `--min-priority` filters out lower priorities before budget selection;
  `--max-files` caps after ordering; `--exclude`/`--pinned` drops files
  already pinned (path suffix/prefix tolerated) and reports `excluded_files`.
- Budget (default 30,000 tokens): selected files sorted by probability desc,
  priority, then smaller tokens; greedy prefix that fits `--budget-tokens`.
  Dropped files listed in `budget_dropped`; `fits_budget` reports whether the
  result respects the cap. Pass `--budget-tokens 0` to select nothing; there
  is no unlimited default because a discovery map must fit its own context.
- `--live` applies Snap `noul` probabilities per candidate (`pin_f{i}`), and
  falls back to heuristics for any missing answer; Snap failure falls back to
  offline unless `--strict-live`. `fallback_reason` records why.

## SubQ Snap API assumptions (verified 2026-12-17)

Verified against `docs/RESEARCH.md` in the entry repo and the public docs
(`docs.subq.ai/llms.txt`, `/markdown/using-the-api/make-a-decision.md`,
`/markdown/endpoints/decisions-api.md`). No live API call was made while
building this tool.

- Endpoint: `POST https://api.subq.ai/v1/systemone`; **not**
  OpenAI-compatible. Header `Authorization: Bearer $SUBQ_API_KEY`.
- Model: `subq-snap-1.3` (384K-token / 393,216 input context; free).
- Request body: `{model, state, questions: {name: {type, instructions, criteria?}}, images?}`
  — 1–256 questions; `state` text | object | array.
- Question types: `noul` (yes/no, returns `noul` probability 0..1),
  `choice` (2–2500 options in `criteria` map; returns `choice`,
  `probabilities`, `confidence`), `score` (2–10 ordered levels in `criteria`
  list; returns `score`, `legend`, `probabilities`, `confidence`).
- Response: `{model, answers: {name: {...}}, usage: {input_tokens, output_tokens}}`.
- Errors: `{detail: {error_type, message}}`; HTTP 400/401/402/403/413/422/429/5xx.
  `429`, `5xx`, `529` retried with exponential backoff + jitter (no
  `Retry-After` header). 4xx (other than 429) fail fast.
- Key resolution: `SUBQ_API_KEY` (then legacy `SUBQ_API`) from environment,
  else parsed from `~/.config/zsh/secrets.zsh` **without executing it**. The
  key is only placed in the Authorization header; error strings/logs never
  include it.

### Assumptions / open issues

1. **Per-candidate `noul` questions** are used instead of `choice` because
   pinning selects an arbitrary subset (not one option). At most 256 candidates
   per request (Snap limit); default 80. If candidate count exceeds 256 they
   are truncated by heuristic pre-rank (explicit paths always kept).
2. **Rationale is deterministic** — Snap returns typed probabilities, not
   free-form explanations. `reason` is derived from matched task terms/explicit
   path/co-location, plus `selected_by: snap|heuristic`.
3. **Excerpts are truncated** (`--excerpt-chars 400`) to keep state small;
   Snap judges from manifest + excerpt, not full bodies. For very large repos
   raise `--max-candidates` / `--excerpt-chars` within the 384K window.
4. Token counts are `bytes/4` estimates, not tokenizer-exact; leave headroom
   (e.g. budget ~3.5M of 4M) for prompt overhead.
5. `.gitignore` fallback is minimal (no nested `.gitignore` files, simple glob
   + dir patterns); when `git` is available the authoritative `git ls-files`
   path is used.
6. Manifest loader path resolution for `../../../tools/...` was written per
   `manifest_loader.hpp` (`manifestDir / entrypoint`) but not exercised against
   the running TUI binary in this session (no builds per operator instruction).
7. No live API smoke test was run (per operator preference for mock); the
   request builder/parser are tested against the documented schema and a mock
   transport.

## How LEVIATHAN consumes the output

1. Run manifest tool `context_discover` (or the CLI) before a contextmax turn /
   at task intake:
   ```json
   {"task": "fix slash completion arg parsing", "path": ".", "live": true,
    "budget_tokens": 200000, "format": "tree"}
   ```
2. Read `ordered` (or `pin_set`) from the JSON result. Each entry is a
   repo-relative path with priority/probability and cumulative token estimate.
3. Pin in `ordered` sequence with the existing builtin:
   `<action type="tool" name="context_pin">{"path": "src/ui/chat/chat_command_catalog.hpp"}</action>`
   (repeat per file; `context_pin` canonicalises the key and stores full
   content under `<pinned_context>`). Use `context_unpin` to drop files or
   re-run discovery for a new task.
4. Keep the pin sum under the 4M Savant budget: use `--budget-tokens`
   (e.g. `3_500_000`) or `totals.tokens_estimate` / `ordered[].cumulative_tokens`.
   `mode: offline-fallback` means Snap failed; the pin tree is still usable
   (fail-closed deterministic path, matching LEVIATHAN's Snap policy).
5. Optionally log `mode`, `model`, `fallback_reason`, and `snap_answers_used`
   in the decision log / dev dump for the competition demo evidence.

Suggested C++ integration later (documented interface only, no core edits
here): a `context_discover` native tool wrapper could shell out to this script
(mirroring manifest script-tool execution) or `src/decisions/` could reuse the
same request shape (`noul` gate / `choice` for dispatch) — the Python client is
the reference implementation of the request/response codec.

## Tests

```bash
python3 -m unittest discover -s tools/discovery -v
```

Covers: request validation & normalization, response parsing (noul/choice/score,
missing answers, error detail), 429 retry with backoff + 401 fail-fast without
leaking the key, secrets-file parsing, offline heuristic selection/explicit
paths, tree/list/json rendering, budget enforcement, live Snap via mock client
override, live failure fallback vs `--strict-live`, manifest-mode CLI and CLI
formats.

## Next steps

- Add optional `choice`/`score` questions for scope (e.g. which subsystem owns
  the change) and a "needs full body vs excerpt" score.
- Use Savant/squeezer functional maps as candidate excerpts for better Snap
  relevance on large C++ headers.
- Cache scan + heuristic ranks keyed by git HEAD / mtime to speed repeat calls.
- Persist pin-set provenance (probabilities + mode) into LEVIATHAN session /
  dev dump for eval reporting.
- Add fixture-based test against a recorded Snap response once a live call is
  approved.
