# Serious Eval Tickets — 2026-12-18 campaign (round 1)

Source reports: `/tmp/eval-chat-live.md`, `/tmp/eval-failover.md`,
`/tmp/eval-manifest-context.md`, `/tmp/eval-protocol.md`.
Statuses: FIXED (verified by tests/build), ACCEPTED (by design/risk noted),
OPEN (backlog). Round 2 eval fleet launched after this triage.

## Chat / TUI (EVAL-CHAT)
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| CHAT-001 | P2 | OPEN | Thought streaming/no-slurp not live-verified (Savant run emitted no thought block). Unit/code paths fixed earlier (publishCleanThought preserves raw published thought); add a scripted/thought-producing live test. |
| CHAT-002 | P2 | ACCEPTED+UNIT | Stalled/frozen indicator live path not triggered in eval; `footer_test` covers stalled at 45s/silent, `chat_view` top rule uses `footerStalled`; silence now updated by status/protocol. |
| CHAT-003 | P2 | FIXED+UNIT | Delete landing ambiguous in live capture; `ui_model_test` covers delete-middle lands nearest-down; scene test Home/delete could be added. |
| CHAT-004 | P2 | FIXED | `Z` collapse-all was not undoable; `toggleCollapseAllOfSelectedKind` now `recordBlockOpSnapshot`, `u` restores; flash says `u undo`; ui-model test passes. |

## Failover ring (EVAL-FAILOVER)
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| FAILOVER-001 | P1 | FIXED | Broken/unconstructable tier wedged autonomous loop. Stream failover branch now skips broken tiers locally (`altBroken/fbBroken/primaryBroken`), loops ring transitions, emits FAILOVER_ERROR for each skipped tier, advances until usable tier or TerminalFail→AUTO_CONTINUE. |
| FAILOVER-002 | P1 | FIXED | Primary sampling leaked into alt/fallback omitting overrides. Capture fresh provider defaults, then apply tier-owned temp/max_tokens; primary revisit re-applies primary policy/temp/max. |
| FAILOVER-003 | P2 | FIXED-DOC | Stale 2-tier `decideTransportCatch` contract; comment now defines `hasFallback` as “further ring transition available”; stream re-derives exact ring target. |
| FAILOVER-004 | P2 | FIXED | Added `setFailoverProviderFactory` test seam + scripted end-to-end stream/runLoop test across primary→alt→primary revisit→sticky alt→fallback; also caught and fixed primary revisit targeting mutated `config_.provider` (must use saved original primary names). Broken-tier skip e2e covered. completion-policy 101/101. |
| FAILOVER-005 | P2 | FIXED | Autonomous TerminalFail on no-next-tier left dead current tier. Any non-primary/swapped dead-end now resets ring to primary + emits FAILOVER_RING_RESET before AUTO_CONTINUE. |

## Manifest / context / ask_tool (EVAL-MANIFEST)
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| MANIFEST-001 | P1 | FIXED | ask_tool TTY stdin fallback ignored `timeout_sec` and blocked on getline. `readLineWithTimeout` polls/reads with shared deadline (default 120s), keeps buffered-cin test compatibility and default-on-Enter; timeout returns canonical `timed_out` shape. |
| MANIFEST-002 | P1 | FIXED | ask_tool bypassed sandbox + manifest import gate. Dispatch moved after sandbox validation and manifest opt-in gate; empty-tool-map embedded/scripted agents exempt (production manifests gate normally). |
| MANIFEST-003 | P2 | FIXED | context_discover prefix/directory exclude didn't match. `_is_excluded` now matches `path.startswith(ex+"/")`; test added; live delta verified. |
| MANIFEST-004 | P2 | FIXED | Duplicate `path`/`format` keys in tool.yml delta example; cleaned; yaml valid. |
| MANIFEST-005 | P2 | FIXED | ask_tool README stale; rewritten to current schema/types/timeout/canonical result/timeout UI behavior. |

## Protocol / harness (EVAL-PROTO)
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| PROTO-001 | P1 | FIXED | Duplicate id after failed/non-real result remapped+re-executed side effects. Now duplicate id with no retained real success is rejected with protocol_error (no re-exec); preflight-rejected records (`preflight_rejected:true`: hollow body/empty agent/invalid JSON/depends_on mode) still retry with same id since nothing executed. Parser 31/31. |
| PROTO-002 | P2 | ACCEPTED | Missing action name inference can misroute side-effect tool. Operator explicitly requested optional-metadata leniency + missing-name inference; keep, note risk and consider narrowing side-effect guesses later. |
| PROTO-003 | P1 | FIXED | Same as MANIFEST-001; `timeout_sec<=0` still clamps to 120 by design (ask_tool never waits forever). |
| PROTO-004 | P2 | ACCEPTED | Autonomous no-stoppage can loop indefinitely by design; governed by mission budgets/watchdog/cost caps; operator explicitly forbids stoppage. |
| PROTO-005 | P2 | OPEN | `final=true` validation occurs post-exec for async/multiple bad final; preflight could reject before side effects. |
| PROTO-006 | P2 | OPEN | No input_schema pre-dispatch validation; tool-specific errors only. |
| PROTO-007 | P2 | ACCEPTED | Bare/thought recovery heuristics/salvage; behavior intentional, stall escalation exists. |
| PROTO-008 | P2 | ACCEPTED | Compaction drops by policy; structured refs/ctx:// available; note not a bug. |

## Round-1 verification
- `test-completion-policy` 97/97, `test-parser` 31/31, `test-ask-cards` 20/20,
  `test-chat-scene` all pass, `test-ui-model` all pass, `test-session` 5/5,
  context_discover unittest 17/17; build + install OK; tmux field capture 0 `▀`.
