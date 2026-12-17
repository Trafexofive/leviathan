# X post drafts (Contextmaxxing Competition)

Required on the X post: **(a)** public repo link, **(b)** demo video or
screenshots attached, **(c)** `@subquadratic` mention, **(d)** `#BuiltWithSavant`
and `#contest`. Only the original entry post counts. Post from a public account,
attach media before posting, then record the post URL + timestamp for the entry
form.

Repo link used below: `https://github.com/Trafexofive/leviathan`

---

## Main post (short, ≤280 characters — verify count after edits)

```
LEVIATHAN — C++17 agent harness for @subquadratic Savant's 4M context. Whole repo + full agent session in one request; no RAG, no compaction. SubQ Snap ranks files to pin via /v1/systemone.

https://github.com/Trafexofive/leviathan

#BuiltWithSavant #contest
```

Character count: **258** (X weighted length 242 with URL counted as 23) (verify with the Python snippet below before posting;
URL counts as 23 on X but the text length is what is checked here).

### Media to attach (2–4 items)

1. Terminal screenshot: discovery pin tree (`context_discover` output on this
   repo, ~60k-token budget) — see `demo/TRANSCRIPT.md`.
2. Terminal screenshot: `leviathan` hub/chat with the live footer context
   instrument (capture during the 2-min demo recording).
3. Screenshot or frame of the offline efficiency table from
   `evals/contextmax_efficiency.py` (full repo ~1.36M token estimate vs
   ~60k-token pin set; labelled estimates).
4. Optional: 2-minute demo video link / native upload.

---

## Longer variant (for LinkedIn or an X thread post, grounded claims only)

```
Agent harnesses were built for 100K-token windows: chunk, retrieve, summarize,
compact, evict.

LEVIATHAN is a C++17 agent harness built for @subquadratic Savant's 4M-token
window. The default agent runs subq-savant-1.4. A contextmax manifest disables
trim and compaction so the full session lifetime stays in the request, and
context_pin keeps whole files in view.

SubQ Snap (subq-snap-1.3, /v1/systemone) drives pin-set discovery: one typed
noul decision per candidate, with deterministic heuristic fallback if Snap is
unavailable. The discovery tool emits a directory-grouped pin tree with token
budget and pin order, offline or live.

What is verified in the repo today:
- SubQ provider + 4M context window wired in the runtime
- streaming with usage capture (incl. cached tokens) and 429 backoff
- manifest command module, multi-root prod/lab manifests, inkcell TUI with live
  context/footer instrument, sessions/fork/tree
- offline evals: deterministic pin-set vs full-repo efficiency estimate,
  Snap codec/mock smoke, context/Savant integration smoke
- 14 discovery-tool unit tests

Repo + commands + evals:
https://github.com/Trafexofive/leviathan

#BuiltWithSavant #contest
```

Do not add unmeasured claims (e.g. "found N bugs", "saved X% cost") unless the
run artifact exists under `runs/` and is linked from the README.

---

## Char count check

```bash
python3 - <<'PY'
text = """PASTE POST TEXT HERE"""
print(len(text))
PY
```
