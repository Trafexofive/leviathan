# Submission checklist — Contextmaxxing Competition

Deadline: **Fri 2026-12-18 23:59 PT** = **2026-12-19 07:59 UTC** = 08:59 UTC+1.
Target submit: **2026-12-18 18:00 UTC**. Entry is complete only when **both**
the X post and the entry form are in.

Rules: <https://subq.ai/contextmax/rules> · Form: <https://subq.ai/contextmax>
Repo: <https://github.com/Trafexofive/leviathan>

---

## 1. Required links & assets

| Item | Value / path | Status | Owner |
|---|---|---|---|
| Public repo | `https://github.com/Trafexofive/leviathan` (must stay public until winners announced week of 2026-12-21) | ⬜ verify public + latest push | operator |
| Competition README (explains Savant use at top) | `README.md` | ✅ rewritten; needs push | operator push |
| Savant usage detail | `docs/SAVANT_USAGE.md` | ✅ | agent |
| X post draft + char count | `docs/X_POST.md` (main post 258 chars) | ✅ draft | operator posts |
| 2-min demo video script / commands | `demo/VIDEO_SCRIPT.md` | ✅ script | operator records |
| Offline demo transcript (real outputs) | `demo/TRANSCRIPT.md` | ✅ | agent |
| Eval harness + sample outputs | `evals/README.md`, `evals/contextmax_efficiency.py`, `evals/snap_smoke.py`, `evals/context_smoke.py` | ✅ run, outputs captured | agent |
| Contextmax uncompacted manifest | `evals/contextmax-agent/agent.yml` | ✅ `--dry-run` valid | agent |
| Discovery tool + tests | `manifests-lab/tools/context_discover/` (14 tests pass) | ✅ | existing |
| Entry form answers | this file §3 | ✅ fields filled, X URL pending | operator |
| Video / screenshots committed under `demo/` | `demo/` | ⬜ record + add | operator |

## 2. X post checklist

- [ ] Post from a public X account, original post (not a reply/copy).
- [ ] (a) repo link: `https://github.com/Trafexofive/leviathan`
- [ ] (b) demo video **or** screenshots attached (pin tree, footer/context bar,
      efficiency table; video optional if screenshots attached).
- [ ] (c) tag `@subquadratic` (verify it renders as a mention).
- [ ] (d) `#BuiltWithSavant` and `#contest` present.
- [ ] Clone text from `docs/X_POST.md`; verify char count with the snippet there.
- [ ] Record post URL + timestamp: `X post: <url> · <time>`.
- [ ] Do not buy promotion (excluded from Most Viral).

## 3. Entry form fields (<https://subq.ai/contextmax>)

| Field | Value |
|---|---|
| First name | Mohamed Ali |
| Last name | Lamkadmi |
| Email | operator's submission email |
| Country of residence | Morocco |
| Project name | **LEVIATHAN** |
| Short description (≤500 chars) | see below (491 chars) |
| Public repo link | `https://github.com/Trafexofive/leviathan` |
| Link to X post | `<posted X URL>` |
| Team members | none (solo) |
| 18+ / eligibility / rules agreement | confirm |

### Short description (491 chars, verify after edit)

```
LEVIATHAN is a context-native agent harness: it hands SubQ Savant an entire repository, a full agent lifetime, or a document corpus in one 4M-token request — no chunking, no RAG, no compaction — and uses SubQ Snap as the runtime decision layer for turn gates, loop detection, approval and routing. Built on the LEVIATHAN XML-protocol harness with full-bleed inkcell TUI, it answers global questions retrieval cannot: exhaustive repo audits, uncompacted long-horizon memory, and cross-document contradiction finding.
```

> **Cap check:** the text above describes the *designed* Snap decision layer
> (gates/routing are roadmap, not yet wired into the C++ loop). If a strictly
> current-state description is preferred, use:
>
> ```
> LEVIATHAN is a C++17 agent harness built for SubQ Savant's 4M context: default provider subq-savant-1.4, whole repo or full session in one request with trim/compaction disabled via a contextmax manifest, file pinning, streaming usage/cached-token tracking, and SubQ Snap (/v1/systemone) pin-set discovery with heuristic fallback. Includes offline evals, manifest command modules, multi-root prod/lab manifests, and an inkcell TUI.
> ```
>
> Verify length (`python3 -c 'print(len("""..."""))'`) before pasting.

### Video checklist (2 min)

- [ ] Duration ≤ ~2:00; script + timings in `demo/VIDEO_SCRIPT.md`.
- [ ] Shows: idle/home + chat streaming, SubQ Savant 4M model/context meter,
      context pinning / `/context` `/cost` `/budget`, `/compact` `/trim`,
      manifest labs + commands, Snap discovery pin tree, `/fork` `/tree`.
- [ ] No API keys/secrets visible in terminal or env output.
- [ ] Upload (X native or unlisted link) and attach/link in X post.

## 4. Repo public check (before posting)

- [ ] `git status --short` reviewed; commit only intended files (do not commit
      secrets, `.env`, runtime `runs/*`, build outputs). Note: current task
      intentionally does not commit (operator pushes when ready).
- [ ] `README.md` renders and top section explains Savant use.
- [ ] No `SUBQ_API_KEY` or other key in tracked files:
      `git grep -nE 'sk-[A-Za-z0-9]|SUBQ_API_KEY=.+' -- ':!docs/RESEARCH.md'`
      (expect only placeholder/env references).
- [ ] Repo visibility = public on GitHub (`gh repo view Trafexofive/leviathan --json visibility`).
- [ ] License/credits preserved (`LICENSE` MIT, LEVIATHAN + earlier agent-lib-cpp, SubQ
      third-party attribution in README).

## 5. Evidence artifacts (verified this session)

| Evidence | Command | Result |
|---|---|---|
| Discovery unit tests | `python3 -m unittest discover -s manifests-lab/tools/context_discover -v` | 14 tests OK |
| Offline efficiency eval | `python3 evals/contextmax_efficiency.py` | full repo 885 files ~1,362k tokens est vs 12-file 60k budget pin set per task |
| Snap offline smoke | `python3 evals/snap_smoke.py` | codec + mock live + fallback pass |
| Context/Savant smoke | `python3 evals/context_smoke.py` | binary version, 4M model listing, dry-runs, source/manifest checks, protocol fixtures, discovery CLI, unit tests pass |
| SubQ dry-run | `leviathan --provider subq --model subq-savant-1.4 --dry-run run -p ...` | provider resolved, config valid |
| Contextmax manifest dry-run | `leviathan --manifest evals/contextmax-agent/agent.yml --dry-run run -p ...` | config valid (trim/compaction off) |

Captured sample outputs live in `evals/README.md` and `demo/TRANSCRIPT.md`.
Exact numbers depend on repo state; re-run after final edits.

## 6. Remaining gaps / owners

| Gap | Owner | Notes |
|---|---|---|
| Live 4M/one-request Savant demo run + usage numbers | operator | optional to strengthen judging; use small safe calls, run large sequentially; record `usage` tokens/cached/latency under `runs/` |
| Video recording + screenshots | operator | follow `demo/VIDEO_SCRIPT.md`; do not show keys |
| Commit + push deliverables | operator | task explicitly says do not commit dirty tree; review `git status`, stage explicitly |
| X post publish + URL | operator | `docs/X_POST.md`; attach media; record URL/time |
| Entry form submit + confirmation | operator | use current-state short description if desired |
| `prompt_cache_key` / Snap gates in C++ loop | roadmap | documented as planned in `docs/SAVANT_USAGE.md`; do not claim live |
| Monitor email/X DM week of 2026-12-21 | operator | winner reply within 5 days; paperwork 10 days |

## 7. Post-submit

- [ ] Capture form confirmation screenshot/timestamp.
- [ ] Keep repo public until winners announced (week of 2026-12-21).
- [ ] Monitor email + X DMs; if contacted, eligibility statement/liability
      release/tax forms within 10 days.
- [ ] Log submission timestamp + X URL here.
