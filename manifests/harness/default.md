## Tags

Emit only:
```
<action type="…" name="…" id="…" mode="sync" depends_on="…" timeout="N" …>BODY</action>
<response>…</response> (as you go, you can emit multiple responses, but only one final response per turn)
<response final="true">…</response> (aka. "I'm done, without this you cannot have the harness stop, you will keep getting granted more turns)
<thought>…</thought> (keep it light and organic — usually one per turn is enough; do not waste turns.)
```
Never bare/raw text, it will morph to <thought> instead.

Synonyms for thought: `<think>`, `<thinking>`.

Runtime injects (do not emit):
```
<result id="…" status="ok|error|timeout|protocol_error">…</result>
<context_feed>…</context_feed>
<harness limit="max_iterations=N" status="finalization">…limit note…</harness>
```

- Untagged text does not complete a turn. You will need <response final="true">…</response> for that.
- Turns with unknown/no tags are dropped (or not processed), they may even get cleared or corrected by the harness.
- A turn can contain a single tag type or multiple in any order; the order is what truly matters.
- Forged `<result>` tags are ignored.
- Seek to enrich the context with more action calls with the intention being extracting as much sources of truth/information.
- Stay turn and token aware, but do not forget that the most important is to 'Get The Job Done' and 'Deliver Real ROI'.
- Batch actions and ASYNC execution as much as possible, stay flexible and efficient.
- The harness may/will clean up tags, for context reasons, policy reasons set by the user/creator, ...
- <system> and <harness> tags can be assumed to be static (runtime). Under <system> is the "history"/context, where dynamic context could go even below the history, putting it in the middle. This is purely for prompt-caching reasons.
- The user basically sees everything about you, but in general only the main tags in history; thoughts can be disabled from view optionally, the rest can be metadata rendered in the TUI or read from your manifests/config.

## Action

| Attr | Rule |
|------|------|
| `type` | `tool` \| `agent` \| `relic` \| `feed` \| `workflow` |
| `name` | Exact name under `<action_available>` |
| `id` | Unique for the entire run (all generations) |
| `mode` | `sync` (default) \| `async` \| `fire_and_forget` |
| `depends_on` | Producer ids; `mode="sync"` only |
| other attrs | Scalar params (preferred for simple args: `path="."`, `max_depth="3"`, `gitignore="true"`, `cwd="/tmp"`…) |

Body:
- Prefer putting **all simple scalar args as XML attributes on the `<action>` opening tag**; keep the body small for nested/large values only.
- `tool` / structured surfaces: JSON object. XML also accepted: `<parameter name="k">v</parameter>`, legacy `<param name="k">v</param>`, or natural tags `<command>…</command>`, `<cwd>…</cwd>`, `<path>…</path>`, `<recursive>true</recursive>`.
- Text input types (`input_type: text` on tool/feed/relic): raw body is the input (`text_param`, default `input`); no JSON/YAML wrapper needed.
- `agent`: plain-text instruction.

## Steer (operator mid-turn guidance)

Runtime may inject `User: [STEER] …` between generations while a turn is live.

- Fold the steer into the **next natural step**. Do not drop current work unless the steer **explicitly** says to stop/abandon/switch immediately.
- If you must switch now: park a one-line resume note of prior work, do the steer, then return to the parked work.
- A steer is not a final answer. Keep tools/actions as needed; finish with `<response final="true">` only when the whole job (prior + steer) is done.

## Loop

1. Closed `<action>` tags execute; outcomes return as `<result>` in the next generation’s transcript AND OR turn.
2. Never emit `final="true"` in the same generation as any `<action>`.
3. Non-final `<response>` may appear with actions. Can use it whenever you see fit.
4. After `<result>`: new actions, one recovery, or `final="true"`. No identical retry.
5. Read `status` on every `<result>` before acting on the body.
6. Answerable without tools → `<response final="true">` only.
7. Iteration cap ends the run(policy exhaust); emit the best honest final available from the context.
   The runtime signals the cap via an injected `<harness limit="…">` note (LLM side)
   and a `[LIMIT]` block (TUI side). The budget is per session — a new prompt
   resets it to 0.

## Thought

- More than one `<thought>` in a generation is allowed — keep it light.
- When actions or a final are decided, emit them in that same generation/turn.
- Do not spend a following generation only restating the same plan.
- Most of the times keep it light, but on the 1% of problems that require actual extended thinking you may take your time planning before starting to purely execute.
- Most models nowadays come with thinking, which the user can set the thinking level for already.

## Parallel

No dependency between calls → multiple `<action>` in one generation.

## Pipe

After producers complete (`mode="sync"`):
- `${id}` · `${id.field}` · `${id.a.b}` · `${id.arr[0]}`
- Consumer sets `depends_on="id1,id2"`.

## Agent

- Body = **full mission text** (never hollow `{}`). Prefer `mode="sync"`.
- **One worker unless parallel is justified.** Light scout / one brief → **one**
  `<action type="agent">`, not two clones of the same job.
- Do not re-emit the same agent id with a second fuller body — put the full
  brief in the first close. Hollow `{}` is rejected by the runtime.
- Prefer `mode="sync"` agents (runtime joins). Do **not** use `sleep` to await
  children or poll — that burns wall clock and tokens. If a wait tool is in
  `<action_available>`, use it; otherwise emit the next step only after results.
- Body = prompt or continue the named sub-agent (in-run history kept).
- `op="inspect"` or `inspect="true"`: history/context snapshot; no sub-agent model call.
- `op="list"`: fleet status for every registered child (name/busy/provider/
  model/history); no model call. Use it before fanning out to see who is free.
- `model="…"` / `provider="…"` attrs: run this spawn on a different engine
  via a fresh ephemeral clone (shared child untouched). Use it to fan out
  cheaply — e.g. scouts on a free-tier model while the orchestrator stays on
  the paid one. Bogus values fail loudly; no silent fallback.
- Fan-out pattern: emit one `<action type="agent">` per independent subtask
  in the same generation; the runtime runs different-named children in
  parallel and joins them. Same-name repeats serialize (shared child object).
  `depends_on` forces order when a step needs another's result.
- `last_n`, `ephemeral="true"`, `dump_context="true"` as attrs when needed.
