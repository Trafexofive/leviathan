# Submission — entry checklist & form answers

Deadline: **Fri 2026-12-18 23:59 PT** = Sat 2026-12-19 07:59 UTC = 08:59 UTC+1.
**Target submission: Fri 2026-12-18 18:00 UTC (19:00 UTC+1).**
Rules: <https://subq.ai/contextmax/rules> · Form: <https://subq.ai/contextmax>

An entry is complete only when **both** the X post and the entry form are in.

---

## Step 1 — Public repo ready

- [ ] `Trafexofive/leviathan` is public (created 2026-12-15).
- [ ] README explains how the project uses Savant (top section, required).
- [ ] README has the demo (video link or committed screenshots), results, quickstart.
- [ ] Fork carries the harness source (from `agent-lib-cpp`, credited in README); harness commit SHA pinned in README/results.
- [ ] No secrets, no `.env`, no personal data, no confidential material in git history.
- [ ] Repo stays public until winners are announced (week of 2026-12-21).

## Step 2 — X post (public account)

Must include all four:

- [ ] (a) link to the public repo: `https://github.com/Trafexofive/leviathan`
- [ ] (b) demo video **or** screenshots (attach 2–4 images: TUI/footer, results table, one killer finding)
- [ ] (c) tag `@subquadratic`
- [ ] (d) `#BuiltWithSavant` and `#contest`

The post drafts were removed after the entry closed; they are in git history.
Also post on LinkedIn (participation + link to the X post/repo) — not required by
the rules, good for reach/portfolio.

- [ ] Posted. Record URL + timestamp: `X post: <url> · <time>`

## Step 3 — Entry form fields (<https://subq.ai/contextmax>)

| Field | Value |
|---|---|
| First name | Mohamed Ali |
| Last name | Lamkadmi |
| Email | (operator's submission email) |
| Country of residence | Morocco |
| Project name | **LEVIATHAN** |
| Short description (≤500 chars) | see below (491 chars) |
| Public repo link | `https://github.com/Trafexofive/leviathan` |
| Link to X post | `<posted X URL>` |
| Team members | none (solo) |
| 18+ / eligibility / rules agreement | ✅ |

### Short description (491 chars, ready to paste)

```
LEVIATHAN is a context-native agent harness: it hands SubQ Savant an entire repository, a full agent lifetime, or a document corpus in one 4M-token request — no chunking, no RAG, no compaction — and uses SubQ Snap as the runtime decision layer for turn gates, loop detection, approval and routing. Built on the LEVIATHAN XML-containment harness, it answers global questions retrieval cannot: exhaustive repo audits, uncompacted long-horizon memory, and cross-document contradiction finding.
```

> Re-check length after any edit (`python3 -c 'print(len("""..."""))'`).

## Step 4 — Post-submit

- [ ] Record the form submission confirmation (screenshot / timestamp).
- [ ] Do not rewrite/delete history or make the repo private until winners are announced.
- [ ] Monitor email and X DMs week of 2026-12-21 (winner must reply within 5 days).
- [ ] If contacted: eligibility statement, liability release, tax forms within 10 days.

## Status log

| Timestamp (UTC) | Event |
|---|---|
| 2026-12-15 ~23:45 | Scaffold committed; public repo created + pushed |
| — | — |
