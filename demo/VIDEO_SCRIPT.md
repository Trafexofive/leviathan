# 2-minute demo video script — LEVIATHAN (Contextmaxxing)

Format: screen recording of a terminal (140×42 tmux) on the operator machine.
Keep keys/secrets off-screen; never show `env`, shell history, or secrets zsh.
Aim for crisp cuts; every claim below is backed by shipped code/tests.

| Time | Shot | Action / narration |
|---|---|---|
| 0:00–0:12 | Hub · Home | `leviathan` boots to the Home command bridge: identity strip (`LEVIATHAN · default · subq/subq-savant-1.4`), NOW stage with ready agents/recents, ctx↵/spend meter cluster, pulse rail (registry kinds, workflows, feeds), and full-bleed field backdrop. |
| 0:12–0:30 | Manifest pages | `a` Manifests → `110 manifests · all · tree on`; tree groups owner → owned (`↳`), `?` shows `v` toggles tree (on by default), `e` exports a module to `./exported-manifests/`, `d`+`d` archives to `.trash` (recoverable). `t` Tools and `l` Relics share the same chrome; `a` returns to all. `w` Workflows hub; `/` search. |
| 0:30–0:55 | Chat · starting a turn | Esc to composer. Type `/` → stacked completion rows (kind tag + description); Ctrl-J/Ctrl-K traverse; Tab completes longest common prefix; type `/mod` Tab → `/model ` (arg menu shows provider/model suggestions with descriptions). `/debug` shows dev commands grouped; `/help` keys sheet animates open (`?`). |
| 0:55–1:15 | Chat · streaming + context power | Send a short prompt to `subq-savant-1.4` (default agent). Narration: SSE text streams, provisional `<action>` bodies and partial `<result>` tool rows stream into the timeline (partial event replaced by final). Footer: `ctx 4.0k/4.0M · 0.1%` + tail/compact profile + `$0.0000`; `/cost`, `/context`, `/budget 5`, `/refs`. `Esc` selects a block: `?` lists block operators only; `Y` yanks stable refs; `/ask --refs` attaches selected refs; `x` delete / `J/K` move / `u/U` undo/redo. `q`-free; `T` toggles Neon/Graphite. |
| 1:15–1:38 | Uncompacted context (4M) | Run with `--manifest evals/contextmax-agent/agent.yml` (trim/compaction disabled) or show the manifest; `/context` reports full lifetime history. Show `leviathan --manifest evals/contextmax-agent/agent.yml --dry-run run -p "audit this repo"` resolving provider `subq/subq-savant-1.4`. |
| 1:38–1:52 | Snap pin-set discovery | In a second pane: `python3 manifests-lab/tools/context_discover/subq_discover.py --offline --task "fix slash completion arg parsing" --path . --format tree --budget-tokens 60000` → pin tree; `python3 evals/contextmax_efficiency.py` → full-repo ~1.36M est tokens vs ~60k budget pin set (~95% reduction estimate). Offline fallback is intentional when no live Snap call is used. |
| 1:52–2:00 | CLI / server / voice + close | `leviathan manifest list` (prod + lab origins), `leviathan sessions tree`, `leviathan serve` → `GET /health`, `GET /api/v1/self` (local bearer token); `leviathan voice status`; close on Home. |

## Exact prereq commands

```bash
source ~/.config/zsh/secrets.zsh        # key stays in env; never echoed on camera
cd ~/repos/active/substrate/projects/leviathan
make -j"$(nproc)" install
python3 -m unittest discover -s manifests-lab/tools/context_discover -q
python3 evals/snap_smoke.py && python3 evals/context_smoke.py && python3 evals/contextmax_efficiency.py
```

## Safety checks before recording

- `env | grep -i key` is cleared/not shown; do not `cat ~/.config/zsh/secrets.zsh`.
- Start an isolated session home for clean state if desired:
  `LEVIATHAN_HOME=/tmp/leviathan-demo-home leviathan` (with manifests symlinked).
- Do not show real API keys in terminal prompts or output; `/cost` shows `$0.0000`
  for SubQ (no pricing row yet) and token counts, no secret material.
