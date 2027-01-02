# ask_tool

**Type:** tool · **Runtime:** builtin C++ (`src/tools/builtins/ask_tool.cpp`,
`src/core/agent_tool_dispatch.cpp`, TUI bridge/dialog) · **Status:** stable

## Purpose
Ask the operator structured questions through the only interactive channel.
The agent action blocks until the operator completes/cancels the card chain or
`timeout_sec` elapses. Plain-prose questions are not an interface.

## Usage
```xml
<action type="tool" name="ask_tool" id="a1" mode="sync">
  {"title":"Confirm deployment","message":"Deploy to production?","timeout_sec":120,
   "cards":[
     {"id":"env","type":"choice","title":"Target environment",
      "options":[{"label":"staging","value":"staging"},{"label":"production","value":"production"}]},
     {"id":"backup","type":"confirm","title":"Take a backup first?","defaultValue":"true"},
     {"id":"confirm","type":"type_confirm","title":"Type DEPLOY","confirmWord":"DEPLOY"}
   ]}
</action>
```

Cards: `text`, `textarea`, `secret`, `number` (numberMin/numberMax), `confirm`,
`type_confirm` (confirmWord), `choice`, `multi_choice` (minSelect/maxSelect),
`ranker`, `key_value`, and non-interactive `note`/`info`/`section_header`.
Card `id` keys `results`; `defaultValue` (alias `default`) pre-fills;
`required` defaults true for text/textarea/secret. Legacy top-level aliases:
`question`/`prompt` → title, `options` (no cards) → single choice card id
`response`, `default` → defaultValue, `timeout` → timeout_sec.

A `secret` answer comes back as `{{secret:ID}}`, never as typed. Write that in
`exec`, `web_fetch` or a relic call and the value is filled in while it runs; in
a shell it is the variable `$LEVIATHAN_SECRET_ID`. Other tools refuse it.

Legacy stdin fallback (TTY, no TUI bridge) implements the same timeout deadline.

## Parameters
| Param | Type | Default | Description |
|---|---|---|---|
| `title` | string | `"Agent asks"` | Main question/dialog title |
| `message` | string | — | Why you are asking / context |
| `cards` | array | one text card | Ordered card chain |
| `timeout_sec` | integer | `120` | Wait limit; `<=0`/missing normalizes to 120 |

Manifest opt-in applies: `ask_tool` must be imported by the active manifest
(standalone embedded agents with an empty tool map excepted). Sandbox
validation runs before dispatch.

## Result shape (always all keys)
```json
{"success":true,"cancelled":false,"timed_out":false,
 "results":{"env":"staging","backup":true},
 "answered":["backup","env"],"count":2}
```
- `success`: all cards answered without cancel/timeout.
- `cancelled`: operator Esc/cancel (`timed_out` false). Do not re-ask same ids.
- `timed_out`: deadline elapsed (`success` false, `cancelled` false, `results`
  `{}`, `error` explains). Proceed on the most reasonable assumption and say so.
- `error`: present on failures/timeouts (handler exception, headless non-TTY,
  invalid stdin JSON, missing handler all return this canonical shape).

No partial results are returned on cancel/timeout. A timeout also publishes an
`AskDialogResult` UI event so the TUI drops the stale overlay and records
`DialogState.timed_out` + `ask timed-out` notice.

## Dependencies
TUI `AgentBridge` ask handler (normal) or TTY stdin fallback; headless/non-TTY
without a handler returns `success:false` with `error`.
