# Launch post drafts (X + LinkedIn)

Rules reminder: the X post must contain **(a)** repo link, **(b)** a demo video
or screenshots, **(c)** `@subquadratic` tag, **(d)** `#BuiltWithSavant` and
`#contest`. Only the original entry post counts (not reposts/copies).

Fill the `<>` placeholders once results exist. Keep claims to measured facts.

---

## X — main post (recommended)

```
Pointed @subquadratic Savant (4M context) at <WHAT>: <N> files / <N> docs / <N>
turns, ~<N>M tokens, ONE request. No chunking. No RAG. No compaction.

Result: <one killer line — e.g. "found all <N> auth paths and <N> unguarded
routes; retrieval baseline missed <N> and could not prove completeness.">

The harness is LEVIATHAN: an uncompacted agent runtime on cortex-mk3, with
SubQ Snap (the decision model) steering turn gates, loop detection and
routing via typed probabilities — no heuristics.

Repo: github.com/Trafexofive/leviathan

#BuiltWithSavant #contest
```

Attachments: 1 terminal screenshot/GIF showing the run (context meter /
result), 1 results table, 1 "killer finding" quote. Alt text on each.

## X — variant A (harness angle / agent workflow)

```
Most agent harnesses compact, summarize and evict the context they were just
given. I inverted mine.

LEVIATHAN sends the whole agent lifetime — every tool call, every full result,
every thought — to @subquadratic Savant in one growing 4M-token request.
Nothing is dropped. Exact evidence from turn 3 is still there at turn 100.

SubQ Snap makes the runtime decisions: finished or continue? stuck or working?
which worker? — typed probabilities, logged every time.

Repo + numbers: github.com/Trafexofive/leviathan

#BuiltWithSavant #contest
```

## X — variant B (short + screenshot-forward)

```
<WHAT> — <N> files, ~<N>M tokens — into ONE @subquadratic Savant request.

No chunks. No retrieval. No summary. And it answered questions a top-k
retriever cannot even express: "prove there is no other <X>."

LEVIATHAN · the uncompacted agent harness (cortex-mk3 + SubQ Savant + Snap)
github.com/Trafexofive/leviathan

#BuiltWithSavant #contest
```

## Posting checklist

- [ ] Attach demo screenshots/video **before** posting (required).
- [ ] Verify `@subquadratic` renders as a mention.
- [ ] Verify `#BuiltWithSavant` and `#contest` are in the text.
- [ ] Public account; post is not a reply to an older post (must be a fresh entry post in the contest period).
- [ ] Screenshot the post + record URL/time for the entry form.
- [ ] Do not buy promotion — paid reach is excluded for Most Viral.

---

## LinkedIn — participation post

```
I'm entering The Contextmaxxing Competition (@Subquadratic, deadline Dec 18).

My entry: LEVIATHAN — an uncompacted agent harness built on my C++17 runtime
cortex-mk3.

Thesis: agent harnesses were designed for 100K-token windows — compaction,
summarization, eviction, RAG. With SubQ Savant's 4M-token window the bottleneck
moves. LEVIATHAN keeps a whole repository, a whole agent lifetime or a whole
document corpus in one request — nothing dropped — and uses the SubQ Snap
decision model as the runtime's reflex layer (turn gates, loop detection,
routing) with typed probabilities instead of heuristics.

What I measured:
- <result 1 — demo 1, full vs retrieval>
- <result 2 — demo 2, uncompacted vs compacted>
- <result 3 — demo 3, contradictions, if run>
- <tokens / cached / latency / cost notes>

Code: github.com/Trafexofive/leviathan
Harness: github.com/Trafexofive/agent-lib-cpp

#BuiltWithSavant #contest
```
