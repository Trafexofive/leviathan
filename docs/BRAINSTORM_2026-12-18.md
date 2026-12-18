# Contextmax brainstorm — 2026-12-18 (brainstorm only, no code changed)

> Status: working notes from a planning session. Nothing here is verified by a live run
> unless stated. Read with `COMPETITION.md` and `SUBMISSION_CHECKLIST.md`.
> Operator filters; this file generates. Do not treat any idea below as decided.

## 1. Facts to keep straight

- **Deadline:** Fri 2026-12-18 23:59 PT = **Sat 2026-12-19 07:59 UTC** (per `COMPETITION.md`;
  re-check <https://subq.ai/contextmax/rules>). The operator mentioned "midnight UTC" in
  conversation — the docs say 07:59 UTC. Resolve against the rules page, not memory.
- Entry is complete only with **both** the X post and the entry form. Operator-only steps:
  video, X post, form. An agent must not post or submit.
- Judging: (1) use of long context — does it *need* one big request, beyond what
  short-context + retrieval can match; (2) technical execution; (3) usefulness; (4) originality.
- Up to 3 entries per person; each must be a *different project* with its own repo, post,
  form; each can win only one prize. Check rule wording before splitting.
- Operator note: the harness and demos were written largely with a cheap model and are
  considered unpolished. **Do not lean on the existing demos/docs as evidence of quality.**
  The brainstorm below starts from the premise, not from the demos.

## 2. Reading of existing evidence (sober)

| Artifact | What it shows | Weakness a judge will find |
|---|---|---|
| Whole-repo X-Ray | 1,737,013 prompt tokens in one request, ~949 s, `cached_tokens: 0` | Output is "risks, verify before fixing" — no ground truth, reads as a summary |
| Contradiction demo | 26 docs, recall/precision 1.0 | Probably far below 200k tokens (unmeasured) → does not need 4M; planted, not natural |
| Snap discovery demo | 2 files, ~8.7k tokens | Trivial scale; and discovery is itself a retrieval step, which cuts against "no RAG" |
| Efficiency eval | 96–97% token reduction via pin sets | Reduction without recall is meaningless |

## 3. Core premise (operator's thesis)

> Every component that exists to decide what the model sees — retriever, chunker, router,
> summarizer, memory manager, tool selector, agent-to-agent handoff — is a workaround for
> small windows. At 4M tokens each is a lossy step you can delete. The novelty is *deleting
> a layer and showing what it was costing*, not adding one. Retrieval needs a query, so it
> cannot find what you did not know to ask; exhaustive reading can ("queryless discovery").

Operator background: harness predates the cheap-model wave; dislikes harnesses becoming
dependent on prefix caching (append-only logs) instead of **dynamically built blobs**;
was waiting for bigger windows, better alignment (incl. harness-agnosticism) and retrieval.

## 4. Idea inventory (raw, unfiltered)

### A. Queryless discovery
1. **Cross-boundary drift auditor** — read code+config+compose+docs+CI together, list
   disagreements (doc says port X, code binds Y, retired service still routed). Retrieval
   fails: the contradictions share no vocabulary. Eval: hand-labelled sample on real repos.
2. **Static bisect / "why is it like this"** — full git history + diffs + issues in one
   context; name the commit that introduced a behaviour. Eval: known regressions.
3. **Log forensics** — 1–3M tokens of interleaved multi-service logs → causal chain
   incl. absences. Eval: real public postmortems.
4. **Pre-patch CVE finder** — repo snapshot just before a known fix, no hint, "find
   vulnerabilities". Eval: score against the CVE + fix commit (free objective ground
   truth). Defensive, historical only.

### B. Delete a layer
5. **Delete the tool router** — thousands of tool/OpenAPI definitions in context, no selector;
   selection accuracy vs retrieval-router as tool count grows.
6. **Delete the multi-agent telephone game** — fork N specialists (security/perf/API/docs)
   from one shared cached prefix instead of summary handoffs. Eval: same task, summary
   handoff vs shared prefix; measure information lost. *Strongest Agent-Workflow angle.*
7. **Delete the memory system** — transcript is the memory; measure the horizon where
   "forget nothing" stops beating managed memory; report the failure curve honestly.
8. **Delete fine-tuning (many-shot ICL)** — tens of thousands of labelled examples in
   context as the classifier; update by appending. Eval vs a fine-tuned small model.
9. **Source-grounded coding** — real source of every dependency in context instead of
   docs. Metric: hallucinated-API rate, docs-in-context vs source-in-context.

### C. Learning inside the context
10. **In-context learning curve on a game** — agent plays with its own past episodes in
    context, no training; plot win-rate vs episodes. (A fast C++ Slay-the-Spire simulator
    reportedly exists — *unverified*; otherwise any cheap deterministic roguelike/text game.)
    Best Most-Viral shape; weakest on "usefulness".
11. **Many-shot style conformance** — thousands of reviewed diffs in context; metric:
    reviewer acceptance.

### D. Domain-heavy
12. Regulation-to-system gap analysis (high WTP, hard to verify in time).
13. Polyglot migration planner across languages/configs.

### Where long context will break (skeptic checklist)
- Exhaustive enumeration ("list ALL N") degrades before simple recall; any "found all"
  claim needs a countable coverage check (per-file verdicts).
- Aggregation/counting across the window.
- Latency/cost: ~949 s for 1.7M tokens; interactivity depends on caching actually working
  — **verify SubQ cache semantics first** (`cached_tokens` was 0).
- Self-grading: ground truth must come from outside the model.

### Filter (score each idea)
1. Needs exhaustive reading retrieval cannot fake? 2. Ground truth free/cheap? 3. Pain
real enough that the operator would use it? 4. 30-second visual / one-line hook?
5. Buildable by one person in ~12 h?

Gut ranking: **6** (novelty + category fit), **4** (best objective eval), **10** (viral
shape), **1** (clearest usefulness), **9** (easiest ROI story). Candidate pairings:
**6+4**, **10+7**.

## 5. Strongest novelty candidate: context-policy frontier

The operator's thesis (dynamic blobs over cache-dependent append-only logs) is itself
measurable and, as far as we know, not measured by anyone.

Run one long-horizon task under three context policies and plot **accuracy vs cost vs
latency**:

1. **Append-only, cached** (the current industry default).
2. **Fully rebuilt each turn** from a typed store (files, facts, events, pins) by
   deterministic rules.
3. **Hybrid** — stable cacheable world prefix + small dynamic tail + occasional full
   rebuild at epoch boundaries.

Either outcome is a result: if prefill is cheap enough, (2) wins on accuracy and the
cache-dependence critique is empirically justified; if not, the plot shows the crossover.
Directly relevant to a vendor selling cheap long context.

**Reality check (pushback recorded):** the 1.74M-token run took ~949 s ≈ 1.8k tok/s
(including queueing). Per-turn full rebuild at 1M+ tokens is not interactive at that rate;
dynamic blobs are viable today around ~100–300k. Must measure **SubQ prefill throughput**
and **cache behaviour** before designing the experiment around either.

Open design questions (operator to decide; defaults in brackets):
- Dynamic blob = typed-store deterministic render **[default A]** vs LLM-curated rebuild
  (extra model call + failure surface) — optional only at epoch boundaries.
- Primary alignment/agnosticism failure to eliminate: models gaming the harness /
  harness quirks leaking into behaviour / swapping models breaking everything
  **[assume swap-breakage and quirk-leakage]**.

## 6. Harness thesis notes (feeds the audit)

- Compaction (large, well-tested) is scaffolding for small windows; label it as such.
- The XML protocol compensates for models that cannot be trusted with native tool calls;
  as models improve it becomes a tax. Decide what a strong model would be better without.
- A harness that survives better models owns only what the model cannot: sandbox and
  permissions, durable state/replay, budget, observability, steering, determinism.
- See `HARNESS_AUDIT_2026-12-18.md` for the UX/ergonomics/structure audit (source-read only;
  the TUI was not run — it needs the sibling `inkcell` repo).

## 7. Suggested order if time allows (≈16 h from 15:50 UTC on 12-18)

1. Fresh-clone reproducibility check (the Makefile hard-codes `INKCELL_ROOT ?= ../../../inkcell`;
   a judge cloning this repo may not be able to build).
2. Measure SubQ prefill throughput + cache semantics (gates everything in §5).
3. Pick 1–2 ideas from §4; write eval *before* implementation; ground truth from outside the model.
4. Operator: video, X post, form. Target submit ≤ 18:00 UTC per the checklist, hard stop 07:59 UTC.
