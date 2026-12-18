# Demo 1 — Whole-Repo Savant X-Ray (live capture)

Status: **live run completed** (2026-12-18 ~00:45–01:01 UTC).
Artifact: [`WHOLE_REPO_XRAY.json`](WHOLE_REPO_XRAY.json) (full probe output).

## Run

- Model: `subq-savant-1.4` (4M window), single request via `context_analyze` (mode `llm`)
- Corpus: 943 tracked text files from `git ls-files` (binaries/large files skipped), 6,695,962 bytes / 6,595,816 chars / 162,114 lines, **~1,648,954 tokens by bytes/4 estimate**; `truncated: false`
- Actual API usage: **1,737,013 prompt tokens**, 16,082 completion tokens (12,836 reasoning tokens); wall time ~949 s including HTTP/queue
- Task: enumerate HTTP/WS entrypoints with auth/guard verdicts, top risks with evidence, and what was verified across the whole repo.

## What Savant returned (excerpt)

- **Entrypoint map:** LEVIATHAN runtime server routes (`/health`, `/api/v1/agents*`, `/v1/chat/completions`, `/api/v1/providers`, `/api/v1/self`, `/api/v1/sessions*`, `/ws/v1` frames) with guard verdicts; plus discovered peripheral HTTP servers (diagram-workspace relic, test mock).
- **Auth summary:** per-route `checkAuth`, `Bearer` / `X-Api-Key`, plain `==` compare (flagged as timing side-channel), WS handshake/hello gate, pre-auth `ping`, non-loopback bind refused without token.
- **Top risks (Savant output; verify before fixing):** wildcard CORS + loopback no-token RCE risk; REST/WS busy TOCTOU; constant-time compare; SSE response accumulation from callback threads; unbounded WS/REST bodies; OpenAI-compat route drops conversation history and reports fake usage; legacy agent DELETE busy→404; WS idempotency key join/eviction; duplicated bind/auth policy + missing server tests; diagram-workspace relic binds 0.0.0.0 without auth.
- **Model caveats (honest):** the dump did not include numbered source lines or complete tree; Savant explicitly declined proof-of-absence and gave symbol-level anchors; confidence 0.90 for the server surface, 0.25 for whole-repo completeness. Next iteration: add numbered lines + complete `src/testing/` server tests.

## Reproduce

Build `/tmp/leviathan-whole-repo.txt` from tracked text files (`git ls-files`, skip binaries/large files, prefix each with `===== FILE: path (N bytes) =====`), then call `manifests/tools/context_analyze/probe_analyze.py` with:
`{"context_file":"/tmp/leviathan-whole-repo.txt","mode":"llm","llm_model":"subq-savant-1.4","llm_max_tokens":32768,"max_context_chars":8000000,"timeout":1200,...}`.

Raw Savant response is preserved in `WHOLE_REPO_XRAY.json`; no claim is made that the findings were all independently verified yet.
