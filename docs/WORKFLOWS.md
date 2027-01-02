# Workflows

A workflow is a file that says what has to happen, in what order, with which model, and what
each step owes the next. Scripts, tools, agents, plain model calls, services, people and other
workflows are all steps. The page, an agent and the command line run it through one runner.

```yaml
kind: Workflow
name: fix-until-green
summary: "Run the tests, let a small model fix what is red, stop when it is green or the limits are"

models:
  small: nvidia/qwen/qwen3.8-27b
  big: gemini/gemini-3.5-flash

input:
  path: path = .
  test: string = make test
  rounds: integer = 5

limits: { time: 30m, tokens: 400k, cost: 0.50 }

steps:
  loop:
    repeat: { until: tests.ok, max: "${input.rounds}" }
    steps:
      tests:
        run: ${input.test|raw}
        cwd: ${input.path}
        timeout: 10m
        on_fail: continue            # red is an answer here, not the end

      fix:
        when: not tests.ok
        agent: coder-worker
        model: [small, big]          # the big one only gets what the small one failed
        session: fixer               # remembers what it tried last round
        prompt: |
          Round ${round}. `${input.test}` fails in ${input.path}. Work there. Fix the cause, never the test.
          ${tests.output|tail:120}
        returns:
          cause: string
          files: string[]

output:
  rounds: ${loop.rounds}
  causes: ${loop.history|pluck:fix.cause}
```

## Five rules

1. **A step is its name and one verb.** `tests: { run: make test }`. The verb says what the step
   does, every other key changes how it is done.
2. **Top to bottom.** A step waits for the one above it. `needs: [a, b]` waits for those instead,
   `needs: []` for nothing, and steps under `parallel:` all start at once. Reading a step's result
   also waits for it.
3. **Every step answers.** `${tests.ok}`, `.error`, `.ms`, and its own fields. `${tests}` alone is
   its main value: what a script printed, what a model said, what a person chose.
4. **Nothing is ignored.** An unknown key, step, tool, field or type stops the file from loading,
   with the line and the nearest name that exists. A key that is accepted does something.
5. **Every run is kept.** Inputs, answers, attempts, tokens and files. A run can be reopened,
   compared, resumed at the step that failed, or replayed without calling anything.

## Verbs

| Verb | Does | Main value |
|---|---|---|
| `run: script` | Runs it in bash (`shell: python3`, `node`, `sh` for others), stopping at the first failing line. `env:`, `cwd:`, `stdin:` | what it printed |
| `tool: name` | Calls a tool from `import.tools` with `with:` | the tool's answer |
| `agent: name` | Gives `prompt:` to an agent from `import.agents`, tools and all | its final answer |
| `llm: prompt` | One model call, no tools, no harness. The cheap way to sort, judge, extract or write. `system:` | the text |
| `ask: question` | Asks a person. `options:`, or `returns:` for a form | the choice |
| `workflow: name` | Runs another workflow with `with:` | its output |
| `relic: name.endpoint` | Calls a service with `with:` | its data |
| `feed: name` | Reads a feed now | its data |
| `emit: event.name` | Announces an event with `with:`. Other workflows can start on it | the payload |
| `wait: 30s` | Waits. `wait: { event: deploy.done, when: trigger.commit == input.commit }` waits for an event | the event |
| `set: { a: … }` | Works values out | the values |
| `steps:` `parallel:` `race:` | A group: in order, all at once, or the first that succeeds wins and stops the rest | the last answer, all answers, the winner |
| `if: cond` with `then:` `else:` | Picks a branch | the branch's answer |
| `switch: value` with `cases:` `else:` | Picks a case. `"a \| b":` matches either | the case's answer |
| `return: value` | Ends the run well, from any depth. The value is the run's output | |
| `fail: message` | Ends the block badly | |

## Values

`${ }` holds an expression, anywhere a value goes.

```yaml
with: { runs: "${input.runs * 2}", note: "${review.blockers|len} blockers in ${input.commit}" }
when: tests.ok and review.verdict != hold
```

- **Names:** every step, `input`, `vars`, `secrets`, `state`, `env`, `run` (`id`, `dir`, `date`,
  `time`, `here` (the workflow's folder), `started_by`), `trigger`, and inside a loop `round`, `matrix` or the name given by `as`.
- **Paths:** `a.b.c`, `a.0.b`, and `a.*.b` for that field of every item.
- **Words:** to the right of a comparison, and in a filter's arguments, a bare word is text:
  `env == staging`. Write `${name}` there for a value: `|where:model,${m}`. `-`, `/` and `%` need
  spaces, because `build-dir` is a name.
- **Operators:** `== != < <= > >=`, `and or not` (also `&& || !`), `+ - * / %`, `in`, `?? fallback`,
  `cond ? a : b`.
- **Filters:** `|name:arg,arg`, left to right.

| | |
|---|---|
| Text | `trim` `lower` `upper` `lines` `split:','` `join:','` `head:n` `tail:n` `cut:n` `indent:n` `replace:a,b` `match:re` `find:re` |
| Lists | `len` `first` `last` `take:n` `skip:n` `sort` `sort:field` `uniq` `reverse` `flat` `pluck:field` `where:field,value` `without:field,value` `group:field` `count:field` `sum` `min` `max` `majority` |
| Shape | `json` `parse` `keys` `values` `default:x` `basename` `dirname` `ext` `hash` `sh` `raw` |

A value that is one `${ }` keeps its type. `null` prints as nothing.

**Shell text is quoted for you.** In `run:` a reference is escaped for the place it stands in:
bare, inside `'…'`, inside `"…"`, inside `$(…)`, or in a here-document. In a python or node script
it arrives as a literal. `rm -- ${input.file}` is safe with any file name. `|raw` pastes text as
it is, and the checker lists every `raw` that a caller can reach.

`${HOME}` in a script is left to the shell. But `${commit}` is an error when `commit` is an input, a
var, a secret or a step's field: it says to write `${input.commit}`. A script that sets `commit`
itself (`commit=`, `read commit`, `for commit in`, `env:`) keeps it. Reading a field that a step does not
have is an error too, and it lists the ones it has.

## Contracts

`input:`, `output:` and `returns:` use one notation.

```yaml
input:
  commit: string                         # required
  env: staging | production = staging    # one of these, with a default
  runs: integer = 10
  tag: string?                           # may be left out
  files: path[]                          # a list; path means it has to exist
  notify:                                # an object
    topic: string
    loud: boolean = false
  port:                                  # the long form, when a type is not enough
    { type: integer, min: 1, max: 65535, description: "Where it listens" }
```

Types: `string integer number boolean object any path`, `T[]`, `a | b`, a nested map, and `[{ … }]` for
a list of those. Long form keys: `type enum default description min max pattern items secret`.

- **Input** is checked before the first step. `"5"` becomes `5` where an integer is wanted. The
  page builds its form from it, and an agent sees it on the workflow's card.
- **Returns** is what a step owes. An `llm` or `agent` step is told the shape, its answer is read
  out of whatever it wrapped it in, and a wrong one goes back to it with what is wrong, up to
  `repair:` times (default 2). A `run` step prints JSON. An `ask` step becomes a form.
- **Output** maps names to values. Give it a type to have it checked:
  `verdict: { type: ship | hold, value: "${judge.verdict}" }`.

## When, how often, how many

| Key | |
|---|---|
| `when: cond` | Skips the step. A skipped step reads as null. A step that names it in `needs:` is skipped too, unless it has its own `when` |
| `each: list`, `as: name` | Runs the step once per item, in order. A number counts from 1. `at_once: 4` runs four at a time. The step's value is the list of answers |
| `matrix: { cc: [gcc, clang], opt: [O0, O2] }` | Once per combination, read as `${matrix.cc}`. A number counts from 1. `except: [{ cc: clang, opt: O0 }]` |
| `repeat: { until: cond, max: 10, every: 5s }` | Again until it holds. A round that fails counts as not yet. `repeat: 3` is a fixed number. `.rounds` and `.history` say how it went |

They go on any step, so a group can be repeated and a whole branch can run per item.

## When it goes wrong

| Key | |
|---|---|
| `retry: 3` or `{ max: 3, wait: 2s, backoff: 2, when: cond }` | Tries again. `${attempt}` counts |
| `timeout: 5m` | For one attempt. What it started is stopped |
| `on_fail: continue` | Notes the failure and goes on |
| `catch:` | Steps that handle the failure, with `${error.step}` and `${error.message}`. The run goes on, unless they `fail` |
| `finally:` | Steps that run either way, also after a stop |
| `undo:` | Steps that take this one back. When a block fails, what had finished in it is undone, newest first |

`catch:` and `finally:` also go at the top level, for the whole run.

## Models, context and permissions

- **`model:`** is `provider/model`, a name from `models:`, or a list to climb: the next one runs
  only when the one before failed or could not meet `returns:`. `--model small=groq/…` swaps one
  for a run. `{ provider, model, temperature, max_tokens, thinking }` when a name is not enough.
- **`session:`** names a conversation inside the run. Steps with the same name continue it.
  Without it, a step starts clean.
- **`files: [a.cpp, "src/**/*.h"]`** puts them in front of the prompt.
- **`tools: [grep, fs_read]`** is all an agent may use in this step.
- **`limits:`** on the workflow or a step: `time`, `tokens`, `cost`, `turns`, `at_once`. What is
  left of the run's limits caps every step, and the run stops when it is spent.
- **`sandbox:`** is the block agents have (`readonly`, `network`, `allowed_commands`,
  `allowed_paths`, `allowed_hosts`). A step can only tighten it.
- **`secrets: [NTFY_TOKEN]`** come from the environment, or `{ NAME: { command: pass show x } }`.
  They go into `env:` and `with:` and nowhere else: a prompt, a script's text or an output that
  names one does not load. Their values are masked in everything that is saved.

`defaults:` gives every step a `model`, `timeout`, `retry`, `shell`, `cwd` or `sandbox`.

## People

```yaml
approve:
  ask: "Ship ${input.commit} to ${input.env}?"
  show: ${review.summary}                 # what they need to see to decide
  options: [ship, hold]                   # yes and no when left out
  timeout: 2h
  default: hold                           # the answer when nobody gives one
  escalate:
    after: 15m
    steps: { ping: { relic: ntfy.send, with: { text: "ship is waiting on you" } } }
```

With a screen it is the ask card. Without one the run saves itself as `waiting`, and
`leviathan workflow answer <run> ship` takes it from there, also after a reboot. A step never
answers itself: no `default` and a timeout means the step failed.

## Kept work

| Key | |
|---|---|
| `cache: true` or `{ files: [src/**, Makefile], for: 7d }` | Reuses the last good answer while the step, its values and those files are the same |
| `artifacts: [build/*.log]` | Copies what the step made into the run |
| `write: notes/${input.topic}.md` | Saves the step's main value to a file, no shell involved |
| `remember: { last: "${head}" }` | Keeps a value for the next run of this workflow, read as `${state.last}`. Written when the run succeeds |
| `lock: gpu` or `{ name: gpu, wait: 2h }` | One step at a time holds it, across every leviathan on the machine |

`concurrency: { key: "deploy-${input.env}", busy: wait }` does it for whole runs (`wait`, `skip`,
`cancel`).

## Starting by itself

```yaml
on:
  - every: 30m
  - cron: "0 9 * * 1-5"
  - feed: failed_units
    changes: units                        # only when this part of its data is different
    when: trigger.units|len > 0
  - event: deploy.failed
  - workflow: ship                        # when a run of it ends
    when: trigger.status == failed
  - files: [src/**/*.cpp]
    input: { path: "${trigger.file}" }
```

**Not built yet:** `on:` is read and checked, and nothing listens to it. `leviathan workflow watch`
will be the process that does.

## Reuse

- **`workflow:`** calls another one. It has its own inputs, limits and place in the run.
- **`templates:`** are steps to start from: `use: cc` takes its keys, and the step's own win.
- **`extends: ship`** takes another workflow and changes it: same names merge, new steps go at the
  end, `drop: [approve]` removes.
- **`import:`** is the workflow's own: `tools`, `agents`, `relics`, `feeds`, `workflows`. An agent
  that may call the workflow does not need to have them.

## Tests

```yaml
tests:
  a blocker holds it:
    input: { commit: abc123 }
    mock:
      review: { verdict: hold, blockers: ["leaks a handle"] }
      tests: ok
      approve: hold
    expect:
      status: succeeded
      output: { verdict: hold }
      ran: [review, approve]
      skipped: [deploy]
  a broken deploy is rolled back:
    input: { commit: abc123 }
    mock: { review: { verdict: ship, blockers: [] }, tests: ok, approve: ship, deploy: { fail: "timed out" } }
    expect: { status: failed, undone: [tag] }
```

`leviathan workflow test ship` runs them in milliseconds and calls nothing: a step that would act
and has no mock fails the test. `workflow mock <run>` turns a real run into a test.

## Command line

```
leviathan workflow list                     every workflow, with its inputs
leviathan workflow check [name…]            load, and say what is wrong and where
leviathan workflow plan ship commit=abc     what would run, in which order, calling nothing
leviathan workflow run ship commit=abc      run it here (--json, --model small=…, --answer approve=yes)
leviathan workflow test [name…]
leviathan workflow runs [name]              past runs
leviathan workflow show <run> [step]        one of them
leviathan workflow diff <run> <run>
leviathan workflow resume <run> [--from step]
leviathan workflow answer <run> [step=]value
leviathan workflow stop <run>                one that runs in another terminal
leviathan workflow mock <run>                a run, printed as a test
leviathan workflow migrate <file>            an older file, printed in this form
```

A run is named by its id, its last four letters, or `last`. They are in
`~/.leviathan/workflows/runs/<run>/`: `run.json`, `workflow.yml` (the file as it was), `steps.jsonl`
(what every step was sent and answered, times, tokens and cost) and `files/`. `LEVIATHAN_WORKFLOWS_DIR` moves the folder. Exit codes:
0 good, 1 failed, 2 not run, 3 stopped, 4 waits for an answer.

Resuming keeps every step that finished. A step that was cut off, by a stop or by `kill -9`, runs
again from its start, and what its script left running is stopped first. So a step that must not
happen twice (a payment, a mail) checks for itself whether it already did.

## The page

`w`, then a workflow: its runs, its steps, and what the selected step was sent and answered. `r`
asks for the inputs and runs it, `d` shows what would happen without calling anything. A run
belongs to no page: leave it, start others, come back. A question you close unanswered leaves the
run waiting, and the page answers it later. Save the file and the page draws it again. `?` has every
key. Settings · WORKFLOWS picks the layout (Flow, Timeline, Outline) and whether the form is shown
when every input already has a value.

## Older files

A file whose `steps:` is a list of `id:` and `type:` still loads and runs the way it did, through
the same runner. `leviathan workflow migrate file.yml` prints it in this form.

| Was | Is |
|---|---|
| `type: tool`, `tool: exec`, `params.command` | `run:` |
| `type: condition`, `condition/then/else` | `if/then/else`, or `when:` on the step |
| `type: map`, `over/as/step` | `each:` and `as:` on the step |
| `type: reduce` | a filter, or `repeat:` with `set:` |
| `type: loop`, `condition/body/max_iterations` | `repeat:` |
| `type: try_catch` | `catch:` and `finally:` on a group |
| `type: parallel_join`, `parallel_race` | `parallel:`, `race:` |
| `type: human`, `response_var` | `ask:` |
| `on_error: abort, skip, continue` | `on_fail: stop, continue` |
| `max_retries` | `retry` |
| `input_schema`, `output_schema` | `input`, `output`. The old output schema is checked now |
| `type: checkpoint`, `auto_checkpoint` | nothing: every step is saved |
| `triggers: [feed]` | `on: [{ feed: … }]` |

## Left out, and why

- **`reduce`, `break`, `continue`.** Filters and `until` cover every use in the files we have.
- **Steps that write steps.** A plan that changes itself cannot be checked, drawn or resumed. An
  agent is the place for that.
- **Loops in text templates.** `each` and filters build the text. A second language inside
  strings is where prompts stop being readable.
- **Remote runners.** `ssh_run` is a tool. A cluster scheduler is a different program.
- **Trace export.** `steps.jsonl` has every step with its parent, times, tokens and cost. A
  converter can come when something reads it.
- **Worktrees as a key.** Agents' tools share the process's directory, so two agents cannot be in
  two trees yet. `run: git worktree add` covers scripts.
