# Demo 4 — Snap as the decision layer (live `context_discover` capture)

Status: ✅ live Snap decision capture (2026-12-18 ~14:20 UTC)
- Tool: `manifests-lab/tools/context_discover/subq_discover.py --live`
- Model: **subq-snap-1.3** (`POST /v1/systemone`), mode `live` · fallback_reason `None`
- Task: "Fix manifest debug overlay and hub page selection state"
- Root: `/home/mlamkadm/repos/active/substrate/projects/leviathan/src/ui` · budget 12000 tokens · threshold 0.5
- Candidates examined: 2 · total candidate tokens ~8764
- HIGH/Snap-selected set (2 files, ~8764 tokens):
  - `model/manifest_debug_model.hpp` — Snap probability **0.9716**, 2847 tok, `snap`
  - `scenes/main_scene.hpp` — Snap probability **0.9034**, 5917 tok, `snap`

- Decision probabilities from live Snap: `0.9716, 0.9034`
- Repro: `python3 manifests-lab/tools/context_discover/subq_discover.py --task "Fix manifest debug overlay and hub page selection state" --path src/ui --live --budget-tokens 12000 --max-candidates 24 --format json`
- Raw JSON: `demo/DEMO4_SNAP.json`
- Runtime integration: `context_discover` uses Snap when `live=true` and falls back to deterministic heuristics on Snap failure (`evals/snap_smoke.py` covers codec + mock + fallback). This capture covers the **context_discover** decision layer; full turn-gate/loop-gate runtime transcript capture remains pending (gate hooks are not yet wired into the core loop).
