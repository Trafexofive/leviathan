---
name: claim-verification
description: Verifying research claims against independent sources — confirmed / single-source / contradicted / stale verdicts, derivative-source detection.
---

# Claim Verification

## Verdicts

- **confirmed**: same fact from 2+ independent origins (different publisher/origin).
- **single-source**: one origin only. Labeled, never upgraded by repetition.
- **contradicted**: credible sources disagree. Both sides quoted.
- **stale**: superseded or outdated for the topic velocity.

## Derivative-source trap

Mirrors, scrapers, and reprints of one primary origin count ONCE. Two pages
quoting the same press release are one source. When origins share a
publisher (blog + GitHub release of the same project), say so explicitly.

## Nuance over contradiction

A claim that is true-but-misleading (opt-in vs default, version-scoped)
gets a nuance note, not a contradiction flag. Quote the qualifying text.

## Output

Verdict table only: claim | verdict | sources | notes. No prose answer here —
the synthesizer writes from your table.
