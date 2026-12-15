# Thesis — what "contextmaxxing" means for a harness

## The gap

Every agent harness built in the 100K–200K-token era was engineered around
**scarcity**. Ours included: `cortex-mk3` has an entire compaction economy —
trim/keep policies per tag, tail budgets, elision markers, an archive with
`context_peek` recovery, triggers at `context_pct`. That was the right answer
when a request could hold ~128K tokens and every re-sent token cost full price.

Those assumptions are now wrong at the top of the market:

- **SubQ Savant** reads **4M tokens in one request** (`subq-savant-1.4`), at
  the same rate per token at any prompt length, with cached input priced at
  0.2% of output ($0.01/M cached input vs $0.50/M output list; currently free).
  Reading a 1M-token contract set and answering 2,000 tokens costs the input
  price once plus ~0.2% of the output price.
- **SubQ Snap** (`subq-snap-1.3`) is a 384K-context decision model that
  returns typed probabilities (`noul`, `choice`, `score`) at 1,200 req/min and
  is free. Decisions that used to be regexes and heuristics can be calibrated
  model calls.

Harnesses kept their compaction, chunking and retrieval pipelines because that
is how they were built. The bottleneck moved: it is no longer *how do I fit
this into the window* — it is *how do I engineer an agent that works when the
window holds the whole world*.

**Contextmaxxing is the discipline of making the context window the memory and
the workspace, and moving harness complexity from eviction to control.**

## Three claims

### 1. Context as memory — the uncompacted lifetime

A long-horizon agent with compaction is a *lossy autopilot*. Summaries drop
exact strings (error text, version numbers, line numbers, the original ask) and
the model then reasons confidently over a context the harness quietly damaged.
`cortex-mk3`'s own compaction plan named this "the single most expensive failure
mode a protocol harness can have".

With a 4M window the default flips: keep **every** `<action>`/`<result>` pair
at full body, every thought, every response, for the entire session. The model
can revisit the original evidence instead of a summary of it. Compaction stops
being the default and becomes an explicit, operator-consented contingency for
sessions that actually approach the window.

What the harness must still do — now *because* context is large:

- **Full-fidelity SoT.** History is never truncated to fit; UI truncation is
  paint-only.
- **Cache-first assembly.** Stable prefix (harness, system, persona, tool
  schemas, pinned context) first; append-only history; new turn last. Same
  `prompt_cache_key` (or `x-session-id`) on every turn so the growing prefix is
  served from cache at 0.2% of output price.
- **Honest budget.** Measure `usage.prompt_tokens` (not estimates), track
  cached share, and warn/checkpoint before a request would exceed 4M.
- **Containment still binds.** The XML protocol is unchanged: the model emits
  `<action>` / `<thought>` / `<response final="true">`, the runtime injects
  `<result>`, the model never forges results.
- **Everything addressable and logged.** Token counts, cached tokens, latency,
  cost, retries, every decision-model verdict.

### 2. Context as workspace — global questions in one request

Retrieval answers *local* questions well ("what does file X say about Y") and
fails *global* ones:

| Question class | Retrieval top-k | One 4M request |
|---|---|---|
| Enumerate **all** occurrences / entrypoints / callers | Misses tail; cannot prove completeness | Exhaustive by construction; "no other occurrence" is provable |
| Prove **absence** ("no unguarded route", "no other caller") | Impossible — an unretrieved chunk may contain it | Episode-wide check across every line |
| **Cross-document contradictions** | Needs both statements in one prompt by luck | Both statements always in view; contradiction is a global property |
| **Whole-repo invariants** (dataflow, layering, auth path) | Cross-file paths break at chunk boundaries | Paths stay intact across files |
| **Forensic early-turn evidence** | Not indexed / evicted by compaction | Exact turn, exact bytes, present verbatim |

This is the judging criterion: *"Does the project depend on Savant seeing a
large context in one request, in a way a short-context model with retrieval
couldn't match?"* Our demos are built so that the retrieval baseline fails on
the question class itself, not merely on score.

### 3. Decision models as the runtime's reflex layer

`cortex-mk3` currently makes runtime control decisions with parsers and
heuristics: parser-based completion detection (plus a `completion_policy:
promote` workaround for a model that closes with a thought), stall handling,
manifest/stall logic, routing.

**SubQ Snap** turns those into typed, probabilistic, auditable decisions made
by a long-context decision model (384K tokens of state, not just the last
message):

| Runtime point | Question | Type | Action on the answer |
|---|---|---|---|
| Turn gate | "Is the agent's work finished for the operator's ask, or should it continue?" | `noul` | finalize vs next iteration; replaces completion heuristics |
| Loop / stall gate | "Is the agent repeating itself or stuck?" | `noul` | nudge, change strategy, or stop with a diagnosis |
| Approval gate | "Does this action need operator confirmation before execution?" | `noul` | auto-run vs ask; criteria declared per manifest |
| Dispatch | "Which sub-agent / model / tool path should handle this task?" | `choice` | route without an extra generation call |
| Progress / sufficiency | "Is there enough evidence to answer, or read more?" | `noul` | continue tool loop vs answer |
| Eval judge | "Score this answer against the rubric." | `score` | rubric grading with probabilities |

Properties that matter: the *state* sent to Snap can be the whole current
context window (up to 384K), decisions return probabilities and confidence
(not a brittle string match), every verdict is logged, and at 1,200 req/min and
free it is cheap enough to sit inside the inner loop.

## Why a small-context model + retrieval cannot match (the defensible claim)

We do not claim a 4M request makes *every* task better. The claim is narrower,
and it is the one the judges ask about:

1. **Exhaustive coverage and absence proofs** over a 1–2M-token workspace are
   not in the range of a top-k retriever: retrieval maximizes relevance to a
   query; it offers no certificate that nothing relevant exists outside the
   retrieved set.
2. **Global properties** (contradictions, invariants, dependency cycles,
   auth-path completeness) are not decomposable into independent chunks; the
   evidence pair must coexist in the same attention context.
3. **Uncompacted forensic memory** — exact early-turn evidence after a
   long-horizon session — cannot be reconstructed from summaries.
4. **Cache economics** — a growing cached prefix makes the uncompacted harness
   *cheaper per turn* than re-summarizing and re-sending mutated history, and
   cheaper in operator trust because there is no hidden loss to audit.

Every demo in [`DEMOS.md`](DEMOS.md) is a question the baseline cannot answer,
not just a question the baseline answers worse.

## Inverted design principles (from the compaction plan)

The `cortex-mk3` compaction plan defined P1–P8 for lossy context. Contextmax
mode keeps the *honesty* and inverts the *defaults*:

| # | Compaction-era invariant | Contextmax-mode invariant |
|---|---|---|
| P1 | Nothing disappears silently | Nothing disappears at all; elision only on explicit operator command |
| P2 | Everything removed is recoverable | Nothing removed; original bytes remain in the request |
| P3 | Action/result pairs contiguous | Same; and pairs are never evicted |
| P4 | User/parent instructions inviolable | Same; plus harness/persona/schemas are part of the stable cached prefix |
| P5 | Policy is declarative and validated | Mode is declarative (`context: contextmax`); misconfiguration fails loudly |
| P6 | Trim/compaction share semantics | One prompt-assembly path; trim and compaction are disabled/off by default in this mode |
| P7 | Every claim is measured | Measure prompt/cached tokens, latency, cost, cache hit rate, per turn and per run |
| P8 | Deterministic | Same + repeatable cache layout (stable prefix → append-only history → new turn) |

## Non-claims

- Not a new model, and not an anti-compaction manifesto: lowest-cost short
  sessions should still compact when the operator wants that. Contextmax is a
  first-class mode, not the erasure of the old one.
- Not "RAG is dead": retrieval is still the right tool for corpora larger than
  4M tokens. The claim is about what changes when the working set *fits*.
- Not a claim to win every category — the demos deliberately target
  **Best Agent Workflow**, **Best Coding Application**, and **Best Document
  Intelligence**, with the Grand Prize as the combined bet.
