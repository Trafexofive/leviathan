---
name: evidence-first
description: Evidence discipline for research stages — atomic claims, verbatim quotes, source URLs, no invented citations. Use in every DeepSearch stage.
---

# Evidence First

## Atomic claim format

Every claim is one falsifiable sentence plus its evidence:

    claim | source URL | "verbatim quote (max 280 chars)"

## Rules

- Quotes are verbatim substrings of fetched text. Paraphrase never goes in quotes.
- One claim per bullet. Compound claims hide weak halves.
- A URL you did not fetch is not a source. Search snippets count as scout evidence only, never as fetcher evidence.
- Record failures (HTTP errors, paywalls, CAPTCHAs) in the artifact. Silence looks like coverage.
- Dates matter: note publication/update date when the page shows one; flag stale sources for fast-moving topics (>2 years unless foundational).

## Return discipline

At most 10 lines back to the parent: headline, artifact slug, counts, blockers.
Details live in the artifact, not in chat.
