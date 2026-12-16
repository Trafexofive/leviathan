# Execution plan — 72 hours to submission

Window: Tue 2026-12-15 23:30 UTC → **Sat 2026-12-19 07:59 UTC** (deadline
Fri 2026-12-18 23:59 PT). Submission target: **Fri 2026-12-18 18:00 UTC**
(19:00 UTC+1) — 14 hours of margin.

Split of work:

- **`agent-lib-cpp`** — primary harness development: Savant provider row,
  `contextmax` mode, Snap decision layer, manifests, context meter, dev-dump
  report. Runtime commits land there first.
- **`cortex-4m`** (this repo, fork of `agent-lib-cpp`) — the public competition
  build: harness source synced from `agent-lib-cpp` + scenarios, runners,
  baselines, measurements, demo captures, docs, submission text. Harness edits
  can also land directly here for the contest and be synced back.

---

## Phase 0 — Scaffold (Dec 15, tonight) ✅

- [x] Capture official competition facts → [`COMPETITION.md`](COMPETITION.md).
- [x] Thesis + inverted invariants → [`THESIS.md`](THESIS.md).
- [x] Architecture and integration surfaces → [`ARCHITECTURE.md`](ARCHITECTURE.md).
- [x] Demo specs → [`DEMOS.md`](DEMOS.md), eval protocol → [`EVALS.md`](EVALS.md).
- [x] Submission + launch-post drafts → [`SUBMISSION.md`](SUBMISSION.md), [`LAUNCH_POST.md`](LAUNCH_POST.md).
- [x] Public repo `Trafexofive/cortex-4m` pushed; entry registered in substrate `projects/`.
- [x] Pointer plan in `agent-lib-cpp/docs/CONTEXTMAXXING.md`.
- [ ] Confirm `SUBQ_API_KEY` works and Savant/Snap are reachable from the box
      (one tiny request each — no quota probing).

## Phase 1 — Harness capability (Dec 16, in `agent-lib-cpp`)

**Done when** a headless `cortex-mk3` run can (a) send a >1M-token request to
Savant in one call and get a valid XML final, (b) show measured `prompt_tokens`
and `cached_tokens` in the dump, and (c) execute one Snap gate logged in the
transcript.

1. **SubQ provider row**
   - [ ] Register provider `subq` (base URL `https://api.subq.ai/v1`) and model
         `subq-savant-1.4` with `contextWindow = 4000000`.
   - [ ] Never send `temperature` (or send 1) and never `reasoning_effort:none`
         for Savant; map manifest `thinking_level` → `reasoning_effort`
         (`low|high|max`).
   - [ ] Pass `prompt_cache_key` / `x-session-id` per session for cache reuse.
   - [ ] Parse `usage.prompt_tokens_details.cached_tokens`; record it.
   - [ ] 400 error bodies surfaced verbatim; 429 exponential backoff + jitter.
2. **`contextmax` mode**
   - [ ] `context: contextmax` (manifest/runtime): disable trim + compaction +
         `history_cap` windowing; full result bodies in history; stable-prefix
         ordering; pre-send budget check against the model context window
         (warn at ~80%, refuse/checkpoint before exceeding ~3.5M).
   - [ ] Quick verification test (`make test-contextmax` or equivalent):
         history with N full bodies → sent prompt contains every byte; no
         `[elided` markers; budget math correct.
3. **Snap decision layer**
   - [ ] `SubqSnapClient`: `POST /v1/systemone` with `state` + `questions`
         (`noul|choice|score`), timeout, fail-closed fallback.
   - [ ] Decision record in transcript + dump (`decision-report`).
   - [ ] Wire first gate: **turn gate** (finalize vs continue) behind a
         manifest flag; **loop/stall gate** second; dispatch/approval stretch.
4. **Smoke gates (offline + minimal live)**
   - [ ] `PI_OFFLINE`-style offline checks and unit tests for new code.
   - [ ] Live: one small Savant call (max_tokens 64) → XML parse → final.
   - [ ] Live: one large Savant call (~1M tokens of a repo snapshot) → final;
         record tokens/cached/latency.
   - [ ] Live: one Snap call (noul) → probability logged.
5. **Docs in agent-lib-cpp:** short note in `docs/CONTEXTMAXXING.md` +
   `TODO.md` pointer; keep other WIP untouched.

## Phase 2 — Demos + measurements (Dec 17)

**Done when** Demos 1, 2, 3 each have a committed summary with an A/B(/C)
comparison and the raw `runs/` artifact locally; Demo 4 has a TUI capture.

1. **Demo 1 — Whole-Repo X-Ray**
   - [ ] Pick a medium repo snapshot with a clean, hand-labelable surface (or
         seed defects in a fork); freeze commit SHA.
   - [ ] Build the one-request payload (all text files + file tree) and the
         structure-output schema for routes/auth map.
   - [ ] Run Arm A (full 4M, one request). Save response + usage.
   - [ ] Run Arm B (retrieval top-k, same questions). Tune k to be generous.
   - [ ] Score against ground truth (route recall, unguarded precision/recall,
         evidence validity).
2. **Demo 2 — The Uncompacted Agent**
   - [ ] Choose a real long-horizon task (test-failure hunt on a repo the
         harness knows; many tool calls).
   - [ ] Run with `context: contextmax`; keep the dev dump.
   - [ ] Run the same task with compaction/trim defaults (Arm C).
   - [ ] Ask 5–8 forensic questions; score exact-match vs the dump.
   - [ ] Capture footer/context growth + Snap turn-gate decisions.
3. **Demo 3 — Contradiction Finder**
   - [ ] Build a controlled corpus (public-domain docs + planted
         contradictions/duplicates) with ground truth; freeze hash.
   - [ ] Arm A full corpus in one request; Arm B retrieval.
   - [ ] Score contradiction P/R/F1 + citation validity.
4. **Demo 4 — Snap Control Plane**
   - [ ] Live TUI run with Snap gates on; capture decisions, probabilities,
         latency; count avoided iterations; test fail-closed outage.
5. **Figures**
   - [ ] Terminal screenshots/GIFs (or short asciinema-style video) under
         `demo/`; README results table wired to `evals/results/*`.

## Phase 3 — Ship (Dec 18, submit by 18:00 UTC)

- [ ] README: results tables filled, "How we use Savant" polished, quickstart
      verified from a clean shell.
- [ ] Repo stays public; `agent-lib-cpp` public commits referenced/pinned.
- [ ] Launch post final (X + LinkedIn) with repo link, demo video/screenshots,
      `@subquadratic`, `#BuiltWithSavant #contest`.
- [ ] Post on X from the public account.
- [ ] Fill entry form: name, email, X handle, country (Morocco), project name,
      ≤500-char description, repo link, X post link, 18+/rules confirm.
- [ ] Record submission timestamp + links here / in `SUBMISSION.md`.
- [ ] After submission: do not force-push/delete the repo; monitor email/X DM
      (winners week of Dec 21).

---

## Cut lines (must-have vs stretch)

**Must-have (Grand/Agent Workflow/Coding competitive):**
- Savant provider + `contextmax` mode + verified one-request >1M run.
- Demo 1 (repo) and Demo 2 (uncompacted agent) with A vs B/C numbers.
- Snap turn-gate integrated + logged (Demo 4 minimal).
- README + launch post + entry form live before deadline.

**Should-have:**
- Demo 3 contradiction corpus (Best Document Intelligence angle).
- Snap loop gate + dispatch; cache-hit visualization.

**Stretch (drop without guilt):**
- 3M+ token single request, Files API PDF corpus, second model baseline (D),
  fancy video production.

## Risks & mitigations

| Risk | Mitigation |
|---|---|
| 2M-token request slow / times out | Test at 100K → 500K → 1M → 2M progressively; set generous timeouts; stream if supported; keep a 1M variant ready |
| Rate limits (5M input/min, 5M concurrent input) | Sequential large requests; 429 backoff+jitter; exact model IDs for separate pools |
| Savant 400s from parameter rules | Provider strips temperature, never sends `reasoning_effort:none`; surface error body verbatim |
| Harness budget gaps (history caps/trims reappear) | Explicit unit test asserting full bodies + no elision in contextmax mode |
| Ground-truth labeling eats time | Prefer planted-by-construction corpora (Demo 3) and seeded bugs/small repos (Demo 1) over hand-auditing a huge codebase |
| Submission admin slips | Checklist in `SUBMISSION.md` with fixed target 18:00 UTC Dec 18; both X post **and** form required |
| Dirty trees across repos | Explicit staging only; commits per milestone; never `git add -A` outside `~/.pi/agent` |
