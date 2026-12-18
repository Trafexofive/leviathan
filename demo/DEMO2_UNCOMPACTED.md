# Demo 2 — The Uncompacted Agent (live Savant forensic Q&A)

Status: ✅ live multi-step task + forensic follow-up captured (2026-12-18 ~14:09 UTC)
- Model `subq-savant-1.4` via `evals/contextmax-agent/agent.yml` (trim/compaction disabled, 4M context)
- Headless session persisted 10 turns; task: inspect fixture tree (`config/service.yml`, `logs/incident-03.log`, `notes/runbook.md`), write+verify `report.md`, final response.
- Tool actions: tree → fs_read config → fs_read log → fs_read runbook → fs_write report.md → fs_read verify.
- Forensic follow-up on same session (`--session ... --ephemeral`, no tools allowed):
  - F1 exact error line: PASS — `ERR-7Q4X: pump relay timeout after 4312ms at node B-19`
  - F2 retry strategy + pressure: PASS — `STRAT-K3M9`, `88 bar`
  - F3 config: PASS — retries `7`, queue_depth `24`, region `eu-west-4`
  - F4 ordered tool actions: PASS — `tree → fs_read config/service.yml → fs_read logs/incident-03.log → fs_read notes/runbook.md`
  - F5 first line report.md: PASS — `# Incident 03 report`
- Forensic answers: {'F1': True, 'F2': True, 'F3': True, 'F4': True, 'F5': True}
- Note: fixed `src/ui/app/headless_turn.hpp` so headless/`--ephemeral` named sessions persist turns in the session record (previously metadata-only, 0 turns).
- Raw excerpts + report: `demo/DEMO2_UNCOMPACTED.json`; repro fixture under `demo/`? fixture commands in transcript notes.

Caveats: single 6-tool-action task; baseline with compaction/trim defaults and larger 50–150 tool-call campaign remain.
