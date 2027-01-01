# Context modes

The prompt can be built in two ways. Which one is right depends on who pays for a cache miss.

| | `append` (default) | `rewrite` |
|---|---|---|
| History | sent as it happened, oldest first | a view, rebuilt before every generation |
| Provider cache | the start of the prompt stays the same, so most of it is a hit | the prompt changes in the middle, so less of it is a hit |
| Old tool output | stays until compaction | one line and an excerpt, full text on request |
| Files | every read is another copy | one copy each, with the text on disk now |
| Made for | paid APIs with a cache discount | models on your own machine |

```yaml
runtime:
  context:
    mode: rewrite          # append | rewrite
    window_tokens: 32768   # size of the model's window; the view fits itself to 3/4 of it
```

`--context-mode append|rewrite` overrides the manifest for one session.

## What a rewritten prompt looks like

1. The system prompt, the same bytes every time.
2. The user's message, never shortened.
3. `<work_log>`: finished steps, one line each. The newest eight keep an excerpt. A check that ran again
   says which later step replaced it.
4. The last two generations and their results, verbatim.
5. `<open_files>`: each file the agent read or wrote, once, read from disk at that moment. A file unused
   for 12 generations closes.
6. Pinned and peeked files, then the note that asks for the next step.

If that is still too big, excerpts shrink first, then open files, then log lines.

Nothing is lost: the session keeps the full log, and `context_peek` with path `ctx://step/<id>` returns
any step as it was. The view is a pure function of the log, the files and the settings, so the same
state always gives the same prompt.

## Knobs

Under `runtime.context`, with the defaults:

| Key | Default | Meaning |
|---|---|---|
| `keep_generations` | 2 | newest generations sent verbatim |
| `detailed_steps` | 8 | finished generations that keep an excerpt |
| `step_chars` | 400 | excerpt of a finished result |
| `error_chars` | 1200 | excerpt of a failure |
| `thought_chars` | 240 | reasoning kept per finished generation |
| `open_files_bytes` | 24576 | budget of `<open_files>` |
| `open_files_idle` | 12 | generations without a touch before a file closes |
| `window_tokens` | 0 | the model's window; 0 means do not fit to one |

## Overflow inside one turn, in append mode

Compaction used to run only between user turns, so one long turn could outgrow a 32K window.
`compaction.trigger.mid_turn: true` also checks between generations. It is off by default, because it
breaks the cache where it fires.

## Is it better?

That is a measurement, not a principle: a local miss has no price, but the GPU still has to reread the
prompt. [`evals/local-race`](../evals/local-race/README.md) compares the two modes on your model.
