# Session substrate-1797539193025 — analysis (2026-12-17)

Test of the context analysis/debug stack (`session_bundle` + `context_analyze`
+ `harness-analyst` manifest) on the live session:

- session: `.leviathan/sessions/substrate-1797539193025.json` (427KB)
- agent/model: `default` · `opencode-go/deepseek-v4.1-flash`
- created 20:26:33Z → updated 20:37:43Z
- 86 records (2 user, 57 system, 27 agent), 114 ui_timeline rows
  (2 user, 6 thought, 1 log, 54 action, 49 result, 2 response)
- actions: exec×24, list×9, fs_read×8, context_peek×5, context_discover×4,
  tree×1, context_status×1, `__auto_action_1/2`×1 each (54 total)
- result failures: 4; tool elapsed sum 138.8s
- harness codes: BARE_TEXT×2, AUTO_CONTINUE×9, CANCEL×1
- detected issues: 6 errors (5 unterminated_action, 1 duplicate id remap),
  12 empty agent records, 9 elided/truncated, 11 harness events, 2 user prompts

## Bundle output (`session_bundle`)

`/tmp/leviathan-session-bundle-substrate-1797539193025/`
- `bundle.json` — metadata, all records, ui_timeline, state subset, stats, issues
- `raw_turns.md` — 220,778 bytes / 4,162 lines / full raw turns (no truncation)
- `rendered_chat.md` — rendered chat snapshot derived from ui_timeline
- `summary.md` — stats + issue index

## SubQ Snap (`subq-snap-1.3`, `/v1/systemone`)

- context_sufficient (noul): 0.9995
- context_contradictory (noul): 0.6061
- context_quality (score 0–4): 2.247 (usable with notable gaps; confidence 0.40)
- next_focus (choice): `compact` 0.476, `continue` 0.422, `pin_more` 0.097
- usage: 67,743 input tokens

## SubQ Savant 4M audit (`subq-savant-1.4`, 32,768 max_tokens)

Initial default `llm_max_tokens=1200` failed: Savant spent all tokens on reasoning
(content null). Fixes shipped: tool default `llm_max_tokens=8192`→`32768`, default
`max_context_chars=4,000,000` (no premature truncation; raw session was 220KB),
Snap view capped at 1M chars, no binary reasoning fallback, explicit note on
reasoning-only output. With 32k budget: 64,285 prompt tokens / 7,770 completion
tokens (6,389 reasoning), returned a full structured audit in ~? seconds.

Key findings from the Savant audit (verified against bundle where possible):
1. **Stalls/AUTO_CONTINUE loop:** 12 empty generations; repeated AUTO_CONTINUE
   injects same mission verbatim without escalation/strategy change; operator
   cancelled. (Operator policy: never stop autonomous on temporary stalls —
   escalate/backoff/strategy shift, don't hard-cap.)
2. **Unterminated actions dropped with poor diagnostics:** peek_manifest /
   peek_agent_yml / peek_agent truncated before `</action>`; runtime emits
   `unterminated_action` with action=? id=... but doesn't feed raw tail/grammar
   back. Root cause likely model cut-off, not protocol parser (timeline shows
   provisional action, error record follows). Candidate: include offending tail
   snippet in error; add parser salvage guidance only when unambiguous.
3. **Huge tool result before stall burst:** `r_cli_head` ≈123KB (~26k tokens)
   right before first big stall cluster; ctx_status showed session_tokens
   252,203 with 30k compaction trigger and **context_window: 0**. Fixed
   context_window fallback to `providerKnownContextWindow` in context_status.
   Candidate: per-result head/tail guidance / prompt tip (already added in
   harness prompt: read narrowly; context_yank/context_peek; raise window in
   manifests or lower compaction trigger; 4M agents disable trim/compaction).
4. **Missing action name became `__auto_action_N`:** auto-inferred names
   dispatched as unavailable tools. Candidate: infer from params (`path`→fs_read?
   or report "missing name" with schema), keep auto id generation.
5. **Duplicate ids remapped** (`peek_agent → peek_agent-2`) then failed; error is
   surfaced; candidate reject duplicate with explicit existing-id error (operator:
   optional metadata lenient; id duplication is semantic conflict).
6. **Thinking/BARE_TEXT:** `thinking=true`, level minimal; untagged/thought-only
   generations trigger BARE_TEXT then AUTO_CONTINUE. Harness prompt now has
   explicit examples and AUTO_CONTINUE rule; candidate: if thinking enabled,
   require an action/final in same generation or inject stronger one-action
   scaffold after consecutive bare turns.
7. **Context economy:** metadata `agent.yml` says Savant 4M primary but actual
   primary is opencode-go/deepseek-v4.1-flash (SubQ block commented) — docs drift;
   all records carried same timestamp (`updated`) in dump (records lack per-turn
   timestamps); `context_discover` manifest defaults mismatch CLI; README path
   references lab path. These are manifest/doc consistency fixes.
8. **CANCEL lost mission state:** operator cancelled; next user prompt replaced
   mission with no resume hint. (Operator cancel is allowed stop; candidate
   checkpoint summary before cancel.)

## Recommended next fixes (harness)
- P0: escalate/strategy-switch AUTO_CONTINUE (backoff + one-action scaffold,
  include last error/tail; optional alt model after N stalls; never stop).
- P0: compact result-size feedback (head/tail or ctx:// address; prompt tips done;
  context_window fallback done; check default manifest trigger vs model window).
- P1: missing-name inference/error quality + duplicate-id policy.
- P1: surface raw tail on unterminated_action when available.
- P2: timestamps per record in session; manifest/doc drift fixes.
