# Offline demo transcript — captured outputs (no fabricated model output)

Environment: `~/.local/bin/leviathan`, build from `projects/leviathan` main
(tree around commit `b83ca1e`/`2c3017a`). Commands below are reproducible;
values are from actual runs on this machine. Where the TUI is represented,
spaces painted by the half-block field are normalised to spaces for legibility.

## 1. Hub → Manifests (tree on, prod + lab origins)

```text
LEVIATHAN  ·  Manifests                                 109 manifests  ·  all  ·  tree on  ·  idle 3ms
▾ agent  (61)
▌  AGT    brainstormer  ↵ launch            #agent #ideation
     AGT    ↳ discovery                     #sub-agent #nested
       TOL    ↳ get_data_source             #discovery #readonly
...
▾ discovery  (8)
     TOL    context_discover                #discovery #readonly
```
Commands: `leviathan manifest list`, `leviathan manifest validate
manifests/agents/default/agent.yml` → `✓ valid agent manifest`. Origin labels
`prod`/`lab` come from multi-root discovery (`manifests/` + `manifests-lab/`).

## 2. Snap / discovery offline

```bash
python3 manifests-lab/tools/context_discover/subq_discover.py \
  --offline --task "fix slash completion arg parsing" --path . --format tree --budget-tokens 60000
```
Emits a pin tree (`selected_by: heuristic` in offline mode) with priorities,
probabilities and token estimates; live Snap path uses `POST /v1/systemone`
typed `noul` questions (`pin_f{i}`), with deterministic fallback.

```text
$ python3 evals/snap_smoke.py
...
ok    fallback selections marked selected_by=heuristic
SNAP SMOKE PASS
$ python3 evals/context_smoke.py
ok    context_discover unit tests pass — OK
CONTEXT SMOKE PASS
```

## 3. Slash completion (live TUI capture, 140×42, field paint stripped)

Bare `/` opens stacked rows with kind + description; `Ctrl-J`/`Ctrl-K` move
selection; `Tab` only extends the longest common prefix (never cycles):

```text
   ▸ /agents                    [cmd] list sub-agents or launch <name>
     /artifacts                 [cmd] fullscreen artifact manager
     /ask                       [cmd] ask with pending/selected block context (submits)
```
`/comp` + Tab → `/compact `; `/compact ` arg menu:

```text
   ▸ /compact light       [profile] minimal drop · keep most context
     /compact balanced    [profile] default compaction profile
     /compact aggressive  [profile] drop most old context
     /compact status      [profile] show compaction state
```

## 4. Voice abstraction (offline command providers — no cloud quota)

```text
$ leviathan voice status
  STT  openai  ·  base (local command)  ·  model whisper-large-v3-turbo  ·  key not set
  TTS  espeak  ·  base (local command)  ·  model playai-tts  ·  voice Fritz-PlayAI  ·  key not set
$ LEVIATHAN_STT_PROVIDER=command LEVIATHAN_STT_CMD="printf '{\"text\":\"hello voice\"}'" \
    leviathan voice transcribe /etc/hosts
hello voice
$ LEVIATHAN_TTS_PROVIDER=command LEVIATHAN_TTS_CMD="printf 'audio' > {out}" \
    leviathan voice speak "hello world" --out /tmp/voice_test.mp3
/tmp/voice_test.mp3
```

## 5. Server REST S1 subset (local 127.0.0.1, token auth)

```text
GET  /health                          -> 200 {"status":"ok","version":"leviathan-1.0"}
GET  /api/v1/self (no auth)           -> 401
GET  /api/v1/self (Bearer)            -> methods: [rest, sse, openai-compat, session-api], providers...
POST /api/v1/sessions {"name":"qa","provider":"subq","model":"subq-savant-1.4"}
                                       -> {"id":"qa-1", ...}
GET  /api/v1/sessions                 -> [{id, name, busy, provider, model}]
POST /v1/chat/completions (no auth)   -> 401
DELETE /api/v1/sessions/qa-1          -> {"status":"deleted"}
```
`leviathan serve` is folded into the main binary and stops cleanly on
SIGINT/SIGTERM. No inference request was sent in this verification.

## 6. Verification gates run offline

```text
make -j"$(nproc)" test-ui-model test-chat-scene test-footer
  all passed
  all passed
  all passed
python3 evals/snap_smoke.py         -> SNAP SMOKE PASS
python3 evals/context_smoke.py      -> CONTEXT SMOKE PASS
```
