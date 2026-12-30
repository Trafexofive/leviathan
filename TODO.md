# TODO — live backlog (entry point)

Single entry point. If you are picking this repo back up after a context reset,
read this, then follow the pointers. Do not re-derive facts that live here.

## Where truth lives

| Question | File |
|----------|------|
| What is the runtime, how do layers separate | `docs/notes/CONTINUATION.md` |
| Current status + session history + open decisions | `docs/notes/AGENDA.md` |
| Compaction/filtering design, invariants, decisions | `docs/plans/COMPACTION_PLAN.md` |
| Idea-level backlog (unscheduled) | `manifests/PLANNED.md` |
| Ticket-level (scheduled, evidence-linked) | `docs/notes/TICKETS.md` |
| Keybinds | `docs/TUI_KEYBINDS.md` |
| Perf notes | `docs/LEVIATHAN_PERFORMANCE.md` |

## Verify before you claim anything

```
make all -j$(nproc) && make install
make test-compaction && make test-pill && make eval
```

`make install` is mandatory — the operator runs `cortex-mk3` from PATH, not the
repo binary. "My change did nothing" has been the install step every time.

---

## 1. Compaction trust (active plan) — COMPLETE 2026-12-12

All 57 subtasks landed (A1-A8, B1-B4, C1-C3, D1-D3, E1/E2, F1-F3); gate:
`make test-compaction` (invariants + 10k fuzz). Live eval:
`make eval-compaction` (planted fact elides to archive; ledger ctx:// +
context_peek recovers it; archive_first/balanced verified live, aggressive
honestly loses). Elided originals archive too (A8.1); fail-closed gates.
Design/decisions: `docs/plans/COMPACTION_PLAN.md`.

## 2. TUI / chat

- [ ] **Chat alt/WIP view** — clone the main chat view, iterate on the copy.
      Not started.
- [ ] Sessions page: shipped the redesign (ordering, columns, armed rows, hints);
      still wants an eye pass while live.
- [ ] Manifests page: same treatment as Sessions — not done.
- [x] Drop cost: MEASURED 2026-12-13 — all sections avg 0-2ms draw, max
      <=8ms (tour frame log); first-entry spikes eliminated (discovery-free
      draw + seeded cache + async relic health). Was 12-19ms avg.
- [x] Chat context powers: pop/undo, multi-select, pipe-to-composer, /ask staging (cf73bea; QA chatpowers).
- [x] Artifacts frontend/UX: Ctrl-A browser overlay + preview (b5b0bc6); pi-side diff/export tools.
- [x] Alt views: Ctrl-O stream/compact/alt inspector (615cebf); Ctrl-G infinite 2D context canvas (f946656).
- [ ] Remove remaining box-corner chrome anywhere it still exists (pill and help
      card are already flat).

## 3. Harness / agents

- [x] **exec default timeout raised 30s -> 300s** (948fb3b) — too low for builds. The coder agent hit
      it and diagnosed it as a harness limitation. Raise it or make it warn.
- [x] **Model-switch persistence** (verified 2026-12-11): no code path writes
      provider/model into manifest YAML (grep: no ofstream-to-yml in src/ui).
      `/model` persists to the SESSION file (agent_scene handleModelCommand:
      sm.load/save with provider/model metadata), so --continue keeps the
      switch while manifests stay untouched. Decision: session-scoped.
- [x] `web_search` end-to-end via Brave API transport (deepsearch module
      tools, loud HTTP errors); default agent imports them. SearXNG/DDG
      scrape transports are upstream-dead from this IP (fallback only).
- [ ] Coder agent: shipped as first-class (`manifests/agents/coder`), live model
      ids, scouts on the free tier. Next: real work through it on `sql-master`
      (inkcell example) and fix whatever it trips over.
- [x] Evals: `make eval` (4 live cases) + `make eval-compaction` (3 profiles,
      live). Wider suite (protocol compliance, tool fidelity) still wanted.

## 4. Known-good facts (do not re-derive)

- opencode-go requires `x-opencode-session`; rejects `top_k`; the model window
  is `limit.context`; `OPENCODE_GO_API_KEY` must beat the Zen key.
- Free Go tier: `beam-free` never emits an action (unusable);
  `iceman-contributor-free` works but closes with a thought → needs
  `completion_policy: promote` (now implemented in the stall path).
- Sessions: unnamed bare launches stay file-less; an explicit `--name`
  mints+persists a metadata shell immediately (0 turns until first prompt) —
  named test sessions stay visible in the list. Armed row is synthetic.
- FPS counts presents, not smoothness. Idle correctly presents little.
- `make test-pill` exists because pill misalignment is a colour-only difference
  that terminal captures cannot show. Same reasoning for `make test-compaction`.

## 5. Frontend backlog (operator steers — NEVER DROP, verify visually)

- [x] **Chat alt view**: Ctrl-O cycles stream/compact/alt (2-pane inspector), persisted.
- [x] **Chat context powers**: pop (Ctrl-Z), multi-select (Space), pipe (p), /ask staging (a).
- [x] **Artifacts frontend/UX**: Ctrl-A overlay browser/preview in TUI + pi diff/export.
- [x] **Infinite 2D context canvas**: Ctrl-G grid canvas (pan/zoom/cursor, Enter→reader).
- [x] **Per-page composition overhaul** (Manifests unified detail painter, Relics inspector, Workflows inputs/run, Settings rows): Sessions-standard tiers.
      no box-corner chrome. Settings + per-page composition done (see above).
- [x] **Relics deep inspector**: structured endpoints + live curl probe (p/P), config rows (7f2b720).
- [x] **Workflows power**: in-place run (r), last-run status, editable inputs panel (i).
- [ ] **Selection animation everywhere**: landed for manifest/session/kind
      lists (120ms bg ease); extend to any remaining list surfaces.

## 6. Platform backlog

- [x] **Pi harness Phases 1–10**: landed in ~/.pi/agent (OVERHAUL_PLAN.md
      synced; residuals: ask-cards native-select layout limits by pi design).
- [x] **DeepSearch**: --deepsearch entry; diagram-in-answer verified live
      (dsex11: mandate v6 two-column layout, overlap guardrail, clean
      4-row render); renderer: shorthand, multiline labels, overlap errors.
- [x] **Compaction B1/B2/B3/B4, C3, D, F**: complete (plan steps 11-15).
- [ ] **Coder on sql-master**: real improvement pass via coder agent on
      inkcell/examples/sql-master (diagnostics done previously; edits pending).
- [x] **Draw first-entry spikes**: eliminated (see §2 measurement).
- [ ] **Terminal management / spawn TUIs from within** (deferred by operator
      2026-12-12): shared terminal surface where LLM and operator can run
      interactive TUIs in the same terminal. Decide before building (builds
      in now vs later); bang shell escape is the stepping stone.

## Operator TODO (2026-12-17)

- [x] **Custom git graph view v1** — hub `Ctrl-G` / palette "Git Graph" opens
      read-only full-screen graph overlay: working tree status, HEAD, branches
      with upstream tracking, recent graph all refs, stashes/remotes; scrollable
      (j/k/PgUp/PgDn/g/G), r refresh, y yank report. Deeper canvas integration
      with Workflows remains optional.

- [x] **Sessions page yank session reference** (operator 2026-12-17 19:06) —
      `y` on Sessions copies selected session id to clipboard/fallback and sets
      yankBuffer; session refs usable in prompt/context. TODO stale, verified in
      `hub_keys.hpp` Sessions `y` branch.
- [ ] **Agent loop audit remediation** — see docs/audits/AGENT_RUNTIME_AUDIT.md:
      P0s: SIGPIPE ignore, streamed finalResponseSeen_, sandbox normalization/
      realpath/aliases/argv, workflow parallel_race detached UAF, server
      shared_ptr/locking; P1s: waitForActions cancellation, retry reset wiping
      protocol/idempotency, async action races, dedup scoping, stoi guards,
      flush EOF. Add tests per finding.

- [x] **Built-in self-manifest CRUD tools** (operator 2026-12-17 22:50) — v1 shipped: `manifest_self` (list/read/write/delete→trash/patch/validate, module-scoped, path traversal rejected, YAML/agent validate, atomic write, auto VCS backup), `manifest_vcs` (status/checkpoint/log/restore snapshots+entries), `manifest_reload` (validate-first hot reload config/prompts/tools/feeds/relics/subagents/model; invalid keeps previous state; optional backup). Followups: git-backed commit/branch UI, configurable scope/allow-lists, ManifestConfig UI hooks. Original ask:
      give agents first-class builtins to CRUD their OWN manifest module
      (agent.yml, tools/workflows/feeds/relics/agents, prompts/harness/persona,
      module-local files) — not just global path edits. Configurable/safe:
      scoped to own module (or explicit allow-list), write-mode/sandbox gates,
      schema validation before write, atomic backup/rollback, clear diff/
      preview, no silent overwrite. Include builtin **reload / hot-reload**
      tool so manifest edits can validate + apply live (agent config, imports,
      tools/agents/catalog) without restarting the process; report what
      reloaded/failed and keep previous state on validation failure.

- [x] **Built-in manifest version control / disaster recovery** (operator
      2026-12-17 22:50) — v1 shipped via `manifest_vcs` + automatic pre-mutation `.manifest-vcs` entries and snapshot restore; followups: git integration/commit/branch. Original ask: let the harness version-control manifest modules
      straight from tools to prevent data loss/catastrophe. Automatic
      checkpoint/snapshot before mutations, human-readable history/diff, and
      safe restore/rollback; optional git-backed commit/status/branch/restore
      integration on the manifests repo (or module-local VCS), atomic and
      recoverable even if the agent corrupts/deletes files mid-run. Expose
      tools (e.g. manifest_vcs status/diff/checkpoint/log/restore/commit) with
      safety gates and tests for corrupt-manifest recovery.

- [x] **New streaming mode (keep current as option)** (operator 2026-12-17 23:10):
      current streaming is unfinished — action/tool args and many surfaces do
      not stream live; cards stay blank/static until close. Build a real
      progressive streaming mode while keeping the first mode selectable
      (settings/config): stream `<action>` opening + **arguments/params** as
      tokens arrive (raw partial JSON/XML rendered safely, no raw tag leaks),
      live tool cards showing IN args assembling and OUT output tail while
      sync tools run, agent/thought/response segments live-upserted, stable
      row identity, throttle/projection budget, follow-live vs reader-scroll,
      and parity in session/replay/export. Provider streaming must surface
      partial arg deltas through parser → bridge → UI, not just final action.

- [ ] **Sandboxing audit + all modes review incl. full VM mode** (operator
      2026-12-18 01:44) — **initial audit + quick fixes shipped** in
      `docs/audits/SANDBOX_AUDIT.md` (22 findings, mode matrix, VM design proposal/options).
      Fixed: command prefix collision, styled-JSON path bypass, yank dest/source
      sandbox guards, patch move target validation, tree/squeezer gating, no
      arbitrary absolute symlink writes. Remaining: policy jsoncpp parsing,
      docker hardening, process OS confinement (bwrap/landlock), chroot honesty,
      VM mode implementation after operator alignment. Original ask: every
      mode/type (`process`, `docker`, `chroot`, path binds, env scrubbing,
      network policy, resource limits, command/argv/metachar checks, sandbox
      policy validation + live path rewriting), what is actually enforced vs
      advisory, escape/regression tests, and gaps. Write an audit doc with
      threat model + findings. Discuss and design a **full VM mode** (e.g.
      microVM/QEMU/firecracker-class or lightweight virtiofs/9p workspace bind,
      network policy, snapshot/restore, resource caps, boot latency) and how it
      fits the sandbox config/manifest + dispatcher; implement only after
      operator alignment + tests.

- [x] **Sessions page archiving** (operator 2026-12-18 03:01) — shipped:
      SessionManager::archive/restore/isArchived/listArchived; moves session JSON
      + state checkpoint to `<data>/archive/{sessions,state}` (existing archive
      backups `.bak-<epoch>`); archived hidden from active list; archived view
      toggle `v`, two-step confirm archive `V,V`, restore `V` in archived view;
      export works via load fallback; live running session refuses archive until
      stopped; active idle archive clears live state; help + session test pass
      (5/5). Original ask: archive instead of only delete/kill, archived filter/
      view, restore/export, confirmation safety, no hard delete by default.

- [ ] **ask_tool contract + tests remediation** (from session
      substrate-1797560849269-0001 critique, 2026-12-18) — DONE S0-S5: schema
      truth (`timeout_sec` 120 default + aliases, title optional default, card
      bounds/default/required); unified askResult/askFailure canonical shape on
      all dispatch paths + handler exception/headless; timeout publishes
      AskDialogResult + DialogState.timed_out; TTY stdin fallback deadline
      (open-pipe test); prompt S4 example + timeout/no-partial rule; S5 tests
      multi_choice/ranker/key_value/optional-empty/required-empty/secret +
      answered/count semantics; helper tests 22/22; README rewritten. Live TUI
      smoke covered by scene/chat tests.
- [ ] **Chat page finalization + polish overhaul** (operator 2026-12-18 07:32):
      plan written `docs/plans/CHAT_PAGE_POLISH.md`; immediate fixes: remove duplicate
      command preview from action header, fix `z to expand` and truncation footer
      hint. REMAIN slices C1 header/meta grammar + result lead summary, C2
      truncation/expand UX, C3 rail/selection/Alt inspector polish, C4 footer/
      prompt finalization, C5 agent debug layout v2, C6 tmux before/after +
      performance tests. Original ask: chat is sloppy info dump; needs same
      pizzaz/dynamic polish as Home overhaul.
- [x] **Context discover agnostic/reusable** (operator 2026-12-18 07:29): reframed
      tool/README/renderers as task→context discovery/selection; added generic
      `selected_set`/`selection` aliases; `pin_set`/`pin_tree` legacy aliases.
- [x] **Feeds dedicated hub page** (overlooked pages): DashboardSection::Feeds
      (9-slot pill: Manifests·Tools·Relics·Feeds·Home·Sessions·Workflows·Evals·
      Settings), `f` jump on non-context pages, manifestFilter=feed, Enter→
      FeedScene, export/import/archive/tree/all, action strip + feed empty state,
      help registry, palette NAV entry, ui-model tests updated; all-tests PASS.
- [ ] **Manifest debug views + page overhaul plan** (operator 2026-12-18 05:40):
      plan written `docs/plans/MANIFEST_VIEWS_OVERHAUL.md`. **A0 done**: Agent debug
      page v1 inside chat Ctrl-O cycle (stream→compact→alt→agent debug) showing
      identity/runtime/failover ring/context/tools/subagents/manifest/prompts/
      sandbox/pages; footer tags+help+settings enum updated. REMAIN: A1 shared
      ManifestDebugModel + scrolling/filter; decision-model usage trace, VCS/
      validation panel, actions; then W1 Workflows / T1 Tools / R1 Relics /
      F1 Feeds page rewrites + C1 shared chrome/help rewrite per plan.
- [ ] **Provider failover ring audit** (operator 2026-12-18 05:40): required
      flow primary fail/timeout/rate-limit → alt → primary revisit → alt second
      (sticky) → fallback; both fail → fallback; autonomous never stops/ready on
      error. Implemented ring state + tests 97/97; remaining: live/mock e2e
      provider test, avoid double AUTO_CONTINUE injection, eval tickets.
- [ ] **UI field compositing slop** (operator 2026-12-18 05:30): screenshot
      showed `▀` glyphs in UI spaces/every border; fixed inkcell Surface space
      overlay to paint real space + averaged field-tinted bg (no ▀ in UI text).
      Verify live visual/copy + inkcell tests; commit inkcell change.
- [ ] **Sessions page archiving** already listed above; yank session ref shipped
      (`y` on Sessions); update TODO when verified.

- [x] **Command palette (Ctrl-P) customization overhaul** (operator 2026-12-18 07:37) —
      shipped Settings·PALETTE section + ui.json persistence: Palette Width (40-85%),
      Height (40-80%), Max Visible Rows (8-24/Auto), Density (Comfortable/Compact),
      Match Mode (Fuzzy/Prefix/Substring), Group Headers, Key Hints, Descriptions,
      Detail Strip, History Hint, Animations (instant/scrim). Draw/refilter read
      prefs live; ui-view tests cover keys-off hints, group toggle, Prefix vs Fuzzy.
      Original ask preserved above (more options can layer on this).
- [x] **Ambitious Alt chat view (Ctrl-O bodyMode 2) overhaul** (operator 2026-12-18 07:37) —
      shipped "Session Observatory": responsive 3-zone (wide) / 2-zone+compact (medium) /
      stacked (narrow): left 2-line block timeline with kind-colored rails/badges, snippets,
      live/streaming/collapsed markers, scrollbar/position; right rich Inspector showing
      tool INPUT always for Action or selected Result (linked by action id) + OUTPUT,
      metadata chips, pending/streaming status, action hints; bottom Session Telemetry with
      context gauge, live/state/iter/cost/stream/action/result chips and tool-activity bars;
      Enter reader/y/p/a/z/F hints already wired via timeline keys. ui-view tests cover
      zones, linked INPUT+OUTPUT, telemetry, narrow layout. Remaining nice-to-have:
      inspector scroll for huge bodies + mouse, per-kind filter/search (tracked in
      CHAT_PAGE_POLISH C3/C5). Original ask preserved above.

## Bench note (2026-12-18)
- [x] cmus-reinvent bench executed end-to-end: 149 turns / ~22m42s,
  `tmp/cmus-inkcell` built warning-free, 8 views, real mpv playback, persistence,
  snapshot sha256 `526d556e…` deterministic, selftest 16/16; evidence
  `demo/BENCH_CMUS.md` + `demo/BENCH_CMUS_NOTES.md`, session
  `leviathan-1797605546947`.
