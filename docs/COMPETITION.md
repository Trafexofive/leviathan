# Competition brief — The Contextmaxxing Competition

Snapshot taken 2026-12-15 from <https://subq.ai/contextmax> and the official
rules at <https://subq.ai/contextmax/rules>. Check both pages before submitting;
this file is the working brief, not the authority.

---

## Dates

| Event | When |
|---|---|
| Contest period opened | Wed 2026-12-09, 08:00 PT |
| **Submission deadline** | **Fri 2026-12-18, 23:59 PT** |
| In UTC | Sat 2026-12-19, 07:59 UTC |
| In local time (UTC+1) | **Sat 2026-12-19, 08:59** |
| Winners announced | Week of Mon 2026-12-21 (email + X DM) |
| Winners must reply | Within 5 days; paperwork within 10 |

Sponsor's clock is the official time. Target our submission by **Dec 18 ~18:00 UTC
(19:00 local)** — a 14-hour safety margin, not a scramble.

## Prizes

| Prize | Wins it | Total | Split |
|---|---|---|---|
| Grand Prize | Best overall project | $20,000 | $10k cash + $10k SubQ credits |
| Best Coding Application | Repository-scale coding | $5,000 | $2.5k cash + $2.5k credits |
| Best Document Intelligence | Insight across massive information | $5,000 | $2.5k cash + $2.5k credits |
| Best Agent Workflow | New harnesses, multi-agent systems, long-horizon workflows | $5,000 | $2.5k cash + $2.5k credits |
| Most Viral | Best launch post (reach is one factor) | $5,000 | $2.5k cash + $2.5k credits |

Each entry can win only one prize. Up to **3 entries per person/team**, each a
different project with its own X post and its own form.

## Judging criteria (verbatim)

Panel: Subquadratic staff across product research and engineering.

1. **Use of long context.** Does the project depend on Savant seeing a large
   context in one request, in a way a short-context model with retrieval
   couldn't match?
2. **Technical execution.** Does it work, and is it well built?
3. **Usefulness.** Would people actually use it?
4. **Originality.** Is it new?

Category prizes are judged within each category; every entry is considered for
every category it fits. Ties break on use of long context, then judges' vote.
"Sponsor may withhold a judged prize if no entry meets a reasonable quality bar."

**Most Viral** is scored on the entry post itself: clarity of what the project
does, creativity/quality of the post, and reach (views + likes + shares as
shown by X at the deadline). Paid promotion, bought views, bots don't count.
Only the original entry post counts.

## How to enter (all three required)

1. **Build** a project that uses SubQ Savant through the SubQ API
   (`console.subq.ai`), OpenCode, or Vercel. Free-period and paid usage count
   the same.
2. **Post on X** from a public account with:
   - (a) a link to the project's public code repository,
   - (b) a demo video **or** screenshots,
   - (c) a tag of `@subquadratic`,
   - (d) the hashtags `#BuiltWithSavant` and `#contest`.
3. **Submit the entry form** at <https://subq.ai/contextmax> with: full name,
   email, X handle, country of residence, X post link, repo link, team member
   names (if any), confirmation of 18+ and agreement to the rules.

An entry is complete only when **both** the X post and the entry form are in.

## Entry requirements (rules §5)

| Requirement | Our situation |
|---|---|
| Entrant's original work; third-party/OSS allowed if license permits and credited | leviathan is the author's own; third-party deps credited in agent-lib-cpp |
| Code in a **public** repository until winners are announced | `Trafexofive/leviathan` public; `agent-lib-cpp` is already public |
| **README must explain how the project uses Savant** | Top of [`../README.md`](../README.md) — "How this project uses SubQ Savant" |
| Meaningful use of Savant for the project's core long-context work | The entire thesis: one-request 4M context; no chunking/RAG |
| Other models allowed alongside Savant | SubQ Snap (decisions), other models only for non-long-context side work |
| Follow SubQ Terms/Usage Policy, X rules, law; no malware/exploits/harmful content; no confidential/personal data | Eval corpora are public repos / public-domain or synthetic documents |

Eligibility: 18+, not in excluded jurisdictions (Cuba, Iran, North Korea, Russia,
Belarus, Syria, Crimea/DPR/LPR, other sanctioned regions; not resident of
Quebec, Italy, Brazil), not a restricted party, not a Subquadratic
employee/contractor/judge or household member, not barred by government-employment
rules. Morocco is eligible. Teams of any size allowed; lead entrant gets the prize.

Rights: entrants keep their code; Sponsor gets a 12-month, worldwide,
no-payment license to show/describe/link/repost the entry, demo and X post for
the contest and marketing.

## Submission checklist

| # | Item | Owner | Status |
|---|---|---|---|
| 1 | Public repo `Trafexofive/leviathan` exists with README explaining Savant use | agent | ✅ scaffold (push 2026-12-15) |
| 2 | Harness integration: Savant provider + contextmax mode + Snap decisions (`context_discover`, `context_analyze`/Snap + Savant 4M audit) | agent + operator | ✅ implemented; automatic Snap gates in C++ loop remain roadmap |
| 3 | Demo 1 — Whole-Repo X-Ray (Savant 4M vs retrieval baseline) | agent | 🟡 live X-Ray captured (`demo/WHOLE_REPO_XRAY.*`); retrieval baseline pending |
| 4 | Demo 2 — The Uncompacted Agent (full history vs compacted baseline) | agent | 🟡 live 10-turn + forensic 5/5 (`demo/DEMO2_UNCOMPACTED.*`); compaction baseline pending |
| 5 | Demo 3 — Contradiction Finder (multi-doc corpus) | agent | ✅ live 26-doc planted corpus 12/12, recall 1.0/precision 1.0 (`demo/DEMO3_CONTRADICTION.*`) |
| 6 | Demo 4 — Snap decision layer in the live runtime (TUI capture) | agent | 🟡 live `context_discover` Snap capture (`demo/DEMO4_SNAP.*`); core-loop gate hooks pending |
| 7 | README results table + demo video/screenshots committed | agent + operator | 🟡 README/results updated; video/screenshots operator-gated |
| 8 | Launch post drafted ([LAUNCH_POST.md](LAUNCH_POST.md)) and posted on X from public account | operator | 🟡 draft ready; posting pending |
| 9 | Entry form filled with repo link + X post link + ≤500-char description ([SUBMISSION.md](SUBMISSION.md)) | operator | 🟡 fields ready; X URL pending |
| 10 | Post-submission: repo stays public until winners announced; monitor email/X DM | operator | ⬜ |

## Links

- Contest page: <https://subq.ai/contextmax>
- Official rules: <https://subq.ai/contextmax/rules>
- SubQ docs: <https://docs.subq.ai>
- Console / API keys: <https://console.subq.ai/api-keys>
- Savant product page: <https://subq.ai/>
- API model facts: [`RESEARCH.md`](RESEARCH.md)
