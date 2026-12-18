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

---

# Round 2 eval tickets (2026-12-18 later)

Reports: `/tmp/eval2-{pages-debug,streaming-render,server-sandbox,sessions-cli}.md`.

## Chat/streaming/pages
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| EVAL2-STREAM-001 | P1 | FIXED | Classic mode only changed formatting; now classic truly suppresses partial ACTION/RESULT updates (TurnState.classicStream from ShellModel.streamingMode); progressive keeps live partials. ui-model tests. |
| EVAL2-STREAM-003 | P2 | FIXED | sameProtocolEvent assumed >96B same-size payloads equal; now full compares same-size thought/response/action/result rewrites. |
| EVAL2-STREAM-002/004 | P1/P2 | FIXED | `· streaming`/`· live` badges + footer stall covered; footer truth row now surfaces RETRY/ALT/PRIMARY/FALLBACK/TIMEOUT/CANCEL status over stale results (agent_scene statusHint + chat_footer), retry attempt/failover visible live. Countdown/frozen-tool variant remains optional polish. |
| EVAL2-STREAM-005/006/007 | — | VERIFIED | Status doesn't demote running (positive); V/V-line, z/Z, delete X/nearest-down present in timeline; field capture 0 `▀`. |
| EVAL2-PAGES-001 | P0 | FIXED | chat_view.hpp includes markdown_spans.hpp; test-ui-view compiles and passes. |
| EVAL2-PAGES-002 | P1 | FIXED | Agent debug scalar formatting (no toStyledString newlines). |
| EVAL2-PAGES-003 | P1 | FIXED | Agent debug scroll state + j/k/PgUp/PgDn/g/G + position header + writeback; ui-view test. |
| EVAL2-PAGES-004/005 | P2 | FIXED | Duplicate Ctrl-O help removed; stale comment fixed; self-hint removed. |
| EVAL2-PAGES-011/012 | P2 | FIXED | Ledger case in chat_body_views; block_reader line buffer 8→16 (warning). |
| EVAL2-PAGES-006/009/010 | P1/P2 | PARTIAL | sectionHead intentionally hides static legends (`? keys`); accurate keys in sectionHelp; Sessions header now has dim key-hint row + ARCHIVED VIEW status; Workflows/Sessions deeper chrome remain in overhaul plan. |
| EVAL2-PAGES-007 | P1 | FIXED | Dedicated Feeds hub page shipped: 9-slot pill (Feeds left of Home), f jump on non-context pages, manifestFilter=feed facet, Enter→FeedScene, export/import/archive/tree/all, action strip + feed empty state, section help/palette NAV, ui-model tests updated; all-tests PASS. |
| EVAL2-PAGES-008 | P2 | ACCEPTED | `a` leaves Tools/Relics to Manifests all; documented in help/overhaul. |

## Server / sandbox
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| EVAL2-SERVER-001 | P2 | FIXED | Wildcard CORS `*` ignored unless `LEVIATHAN_CORS_ALLOW_WILDCARD=1`; warning logged; smoke env includes `*` and evil origin still 403. |
| EVAL2-SERVER-002 | P2 | VERIFIED | serve precheck already returns 1 before banner on non-loopback without token. |
| EVAL2-SERVER-003/004/007 | P1/P2 | VERIFIED/FIXED | Constant-time auth, busy claim atomic, body/frame caps smoke PASS. |
| EVAL2-SERVER-005 | P1 | FIXED | SSE + OpenAI-compat streams now use SseStream queue + httplib chunked content provider (real-time chunks, 4MB queue cap, 8MB fullResponse cap); disconnect aborts + requestStop; verified local mock streaming test: 8 token events arriving ~0.35s apart over 2.14s, PASS. |
| EVAL2-SERVER-006 | P1 | FIXED | WsTurnTracker tracks active WS agent turns + disconnect flag; handler close sets disconnected, requestStop active agents (also aborts provider via Agent::requestStop), clears queued prompts for socket-driven sessions, worker exits busy=false. Verified local mock streaming WS: token received, close WS → session busy=false within 0.0s; PASS. |
| EVAL2-SERVER-008/009 | P2 | FIXED/DOC | unique chatcmpl id implemented (`chatcmpl-lev-<ms>-<seq>`); SSE chunked implemented; TLS/rate-limit remains local-first docs/reverse-proxy accepted. |
| EVAL2-SANDBOX-001 | P1 | FIXED | Policy params parsed with jsoncpp (parseJsonObject; string/bool/argv/rewrite); malformed JSON fails closed; tests added. Residual deep nested rewrite/TOCTOU noted. |
| EVAL2-SANDBOX-006 | P1 | PARTIAL/FIXED | Generic unknown/script tool validation for path keys + URL host keys + non-string path fail-closed; tests. Residual guest-bind rewriting for script tools + TOCTOU. |
| EVAL2-SANDBOX-002/007/008 | P0/P1 | PARTIAL/FIXED | Process-mode exec OS-confined via bubblewrap (ro root, rw workspace/allowed/binds, private /tmp, unshare-pid/net=none, die-with-parent; policy-only fallback). Read-only now fails closed for fs mutators beyond fs_write: apply_patch/patch/fs_append/fs_delete/fs_remove/fs_mkdir/fs_rmdir/fs_move/fs_copy/rename/delete + manifest_self/reload/vcs mutating actions (read/list/status/log/validate allowed). Tests 11/11. Residual: docker daemon root, chroot warn-only, non-fs arbitrary scripts not isolated without bwrap. |
| EVAL2-SANDBOX-003/004/005 | P1/P2 | PARTIAL/FIXED | Docker hardened flags + temp cleanup (audit S11/S19 refreshed); chroot warnings present; yank/patch path checks fixed for reported cases but manual parse/TOCTOU residual. |

## Sessions / CLI
| ID | Sev | Status | Finding / resolution |
|---|---|---|---|
| EVAL2-SESSION-001 | P1 | FIXED | `-c`/`-r` scoped lookup now falls back to all stored sessions if project scope empty, with notice; `-r` picker too. |
| EVAL2-SESSION-002 | P1 | FIXED | `--no-session` combined with `-c/-r/--session/--fork` now errors clearly (exit 1). |
| EVAL2-SESSION-004 | P1 | FIXED | explicit `--session <missing>` now errors (`--session target not found`) instead of silently fresh. |
| EVAL2-SESSION-003 | P1 | FIXED | SessionManager mutating ops (save/remove/rename/archive/restore) take cross-process flock on `<baseDir>/.lock` in addition to process mutex. |
| EVAL2-SESSION-005 | P2 | PARTIAL | stale manifest_path banner vs runtime resolution; applySessionMetadata resolves runtime but banner still shows stale; backlog. |
| EVAL2-SESSION-006 | P2 | FIXED | exportToFile/importFromFile now faithful: metadata, records (metadata), context_feeds, rendered_history, ui_timeline; portable messages retained. |
| EVAL2-SESSION-007 | P2 | FIXED | compactions address parse handles whitespace after colon and falls back to data-root compact dir; archive body read works. |
| EVAL2-SESSION-008 | P2 | FIXED | CLI `sessions archive <id>`, `sessions restore <id>`, `sessions archived` added + usage updated. |
| EVAL2-SESSION-009 | P3 | PARTIAL | list project scope vs tree/show; fallback for resume fixed; list inconsistent by design/document; backlog. |
