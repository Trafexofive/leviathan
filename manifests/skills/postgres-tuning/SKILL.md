---
name: postgres-tuning
description: A PostgreSQL query or table that is slow or growing.
---
- Measure: EXPLAIN (ANALYZE, BUFFERS) on the real query with real values. Estimates without ANALYZE are guesses.
- Read the plan from the inside out. Look for the node where actual rows are 10x off the estimate; that is the cause, the slow node above it is the effect.
- A sequential scan is right when most rows match. An index helps when few do.
- Composite index: equality columns first, then the range or sort column. INCLUDE the rest for an index-only scan.
- `where f(col) = x` needs an index on f(col). Casts count as functions.
- New index on a live table: CREATE INDEX CONCURRENTLY, outside a transaction.
- Bloat and stale statistics: n_dead_tup and last_autoanalyze in pg_stat_user_tables.
- Waiting, not working: pg_stat_activity where wait_event_type = 'Lock'.
