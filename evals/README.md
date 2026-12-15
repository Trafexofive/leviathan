# evals/ — long-context evaluation scenarios

Protocol: [`../docs/EVALS.md`](../docs/EVALS.md).

Layout (to fill):

```
evals/
├── README.md              ← this file
├── scenarios/
│   └── <scenario-id>/
│       ├── scenario.yml   ← inputs, questions, arms, ground truth, judge
│       ├── ground_truth.json
│       ├── schemas/       ← structured-output JSON schemas
│       └── corpus/        ← small fixtures only; large corpora fetched by hash
└── results/
    └── <scenario-id>.md   ← committed summary tables (raw runs stay in ../runs/)
```

## Rules

- Every scenario defines **ground truth** (hand-labeled, seeded, or
  planted-by-construction). No scenario without ground truth.
- Arms: `full` (Savant 4M, one request) vs `retrieval_k{8,16,32}` (same model,
  top-k chunks) vs `compacted` (same harness, default trim/compaction) where
  applicable.
- Same questions, same judge, same input snapshot (commit SHA / corpus hash)
  across arms.
- Every claim in the README points to a `results/<scenario>.md` table and the
  local `runs/<timestamp>/` artifact. Raw runs are gitignored.

## Scenario backlog

See [`../docs/EVALS.md`](../docs/EVALS.md#scenario-backlog).
