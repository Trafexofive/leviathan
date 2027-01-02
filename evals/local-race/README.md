# local-race: append against rewrite on a local model

Same model, tasks, sampling, limits and seeds. Only `--context-mode` differs
([docs/CONTEXT_MODES.md](../../docs/CONTEXT_MODES.md)).

```bash
make race                                        # fetch the model, start it, run everything
make race RACE_ARGS="--repeats 1 --tasks bugs"   # a quick look
make race LOCAL_MODEL_REPO=… LOCAL_MODEL=….gguf  # another model
make race-clean                                  # stop and remove the containers
```

Needs docker with the NVIDIA CDI devices (`sudo nvidia-ctk cdi generate --output=/etc/cdi/nvidia.yaml`,
again after a driver update). The agent runs in a container that can reach the model and nothing else. Results land in `runs/local-race/<time>/`:
`report.md`, `results.jsonl`, and every prompt and answer. An interrupted race continues with
`--out runs/local-race/<time>`.

## Without a GPU

```bash
make race-cloud                                       # NVIDIA NIM, key from NVIDIA_API_KEY
make race-cloud RACE_ARGS="--repeats 1 --tasks bugs"  # a quick look
RELAY_KEY=$OTHER_KEY make race-cloud RELAY_URL=https://…/v1 RELAY_MODEL=… RELAY_EXTRA={}   # another API
```

`relay.py` takes llama-server's place, in a container of its own, so the agent never sees the key and still
reaches nothing else. `RELAY_RPM` paces the requests (default 30) and refused ones are retried. One tiny request is sent first, so
a bad key or model stops the race before it starts. If the API gives up halfway, that run is not counted and
`--out` continues.

A shared endpoint cannot show local speed or a local prompt cache, so this answers a smaller question:

- **Rule, fixed before the first run:** does rewrite solve at least as many runs as append?
- **Reported beside it:** steps, tokens, and how much of each prompt's text did not repeat the prompt
  before it, which is what a local server would have to read again.
- **Not claimed:** anything about time.

## Fixed before the first run

- **Rule:** rewrite wins if it solves at least as many runs as append and spends less wall time over all
  paired runs.
- **Runs:** 8 tasks, 5 repeats, both modes on each, so 40 pairs. The mode that goes first alternates, and
  each run starts with an empty prompt cache.
- **Append is not a strawman:** same slim agent and prompts, and it compacts in the middle of a turn when
  the prompt passes 22k tokens. Without that it could overflow the window.
- **Judging** happens outside the agent's workspace, against a fresh copy of the check.
- **Timings** come from llama-server, through a proxy that also sets the seed.

## Tasks

| Task | What it asks | Leans towards |
|---|---|---|
| bugs | four modules, one bug each | |
| spec | write a parser to a spec until its tests pass | |
| rename | rename a function across a package | |
| edits | many small edits in one long file | rewrite |
| signature | change a signature and every caller | |
| logs | find an answer in verbose command output | rewrite |
| trail | follow clues from file to file | append |
| facts | collect facts from many files, then combine them | append |

The last two reward remembering old output, which an append-only context does for free.
