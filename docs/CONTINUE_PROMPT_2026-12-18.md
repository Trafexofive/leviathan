# Continuation prompt — paste into the CLI session

```
You are continuing a planning session on LEVIATHAN for the SubQ "Contextmaxxing"
competition. Deadline per docs/COMPETITION.md: Sat 2026-12-19 07:59 UTC (re-check
https://subq.ai/contextmax/rules). I'm the operator; I filter, you generate.

READ FIRST (in order): docs/BRAINSTORM_2026-12-18.md, docs/COMPETITION.md,
docs/SUBMISSION_CHECKLIST.md, docs/HARNESS_AUDIT_2026-12-18.md.

GROUND RULES
- Do NOT treat existing demos/docs as evidence of quality; I wrote them fast with a cheap
  model and consider the harness unpolished. Start from the thesis in BRAINSTORM §3.
- We are brainstorming and designing evals first. Do not write product code until I pick.
- Ground truth for any eval must come from outside the model (labels, CVEs + fix commits,
  git history, human-checked samples). No self-graded results.
- Never claim a number you didn't measure. Mark anything unverified as unverified.
- Never post to X or submit the entry form; those are operator-only.
- Direct, terse, no preamble. Push back once if I'm wrong, with a reason.

STATE
- Idea inventory (13 ideas, A–D) and a skeptic checklist are in BRAINSTORM §4.
- Strongest novelty candidate: the context-policy frontier (BRAINSTORM §5): same
  long-horizon task under append-only-cached vs rebuilt-each-turn vs hybrid; plot
  accuracy/cost/latency. Gated on two unknowns: SubQ prefill throughput and cache
  semantics (the one 1.74M-token run showed cached_tokens=0, ~949 s).
- Gut ranking of ideas: 6 (shared-prefix specialists vs telephone-game handoffs),
  4 (pre-patch CVE finder), 10 (in-context learning curve on a game), 1 (cross-boundary
  drift auditor), 9 (source-grounded coding).
- Open decisions for me: (a) dynamic blob = typed-store deterministic render (default) vs
  LLM-curated; (b) primary alignment/agnosticism failure to kill; (c) one entry or the
  3-entry split (check rules wording on "different project"); (d) which 2–3 ideas to pursue.

FIRST TASKS
1. If a SUBQ_API_KEY is available in this environment, run a minimal, cheap probe (small
   max_tokens) to measure prefill throughput and whether a repeated long prefix returns
   nonzero cached_tokens. Report numbers with the exact request shape. If no key, say so
   and stop.
2. Verify the fresh-clone build story (INKCELL_ROOT is hard-coded relative). Report only.
3. For the 2–3 ideas I select, draft: thesis paragraph, eval design with outside ground
   truth, kill criteria, cost estimate in tokens, and an X-post hook. Then wait for me.
```
