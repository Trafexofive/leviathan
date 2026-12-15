# scripts/ — runners and tooling

Empty scaffold. Planned scripts (add in Phase 1–2, keep each single-purpose and
stdlib-only where possible):

| Script | Purpose |
|---|---|
| `pack_repo.py` | Deterministically snapshot a repo at a commit into a full-context payload (file tree + every text file), emit token estimate + sha256 manifest |
| `pack_corpus.py` | Package a document corpus (text/PDF) for inline or Files API upload; emit corpus hash |
| `run_savant.py` | Minimal SubQ Savant client (`POST /v1/chat/completions`) with retries/backoff, cache key, usage capture → `runs/<...>/raw_response.json` |
| `run_retrieval_baseline.py` | Top-k retrieval baseline builder (BM25/grep-based) feeding the same questions to the same model |
| `run_snap.py` | SubQ Snap decision client (`POST /v1/systemone`) + typed question helpers |
| `score.py` | Generic scorer: exact set, citation validity, planted-pair F1, verbatim match |
| `report.py` | Render `runs/` artifacts into `evals/results/<scenario>.md` tables |

Rules: no hardcoded API keys (`SUBQ_API_KEY` from env), every run writes its
raw artifacts under `runs/<timestamp>-<scenario>-<arm>/`, never hide retries or
429s.
