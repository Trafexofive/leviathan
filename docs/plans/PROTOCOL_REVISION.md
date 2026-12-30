# Protocol Revision — input model, leniency, long-horizon autonomy

Status: working contract (2026-12-17). Backwards compatible by default.

## Goals

1. **Never stoppage** on long-horizon autonomous runs. A model mistake or
   malformed optional arg must not end the mission; the harness either repairs
   it, reports a normal result, or refires the mission.
2. **One input model, three shapes** — accept what models naturally emit
   (attributes, JSON, XML params, plain text) and render it cleanly.
3. **No raw protocol noise in the UI** — action cards show YAML/JSON/text, not
   `<command>`/`<parameter>` tags (Raw mode remains opt-in).
4. **Granular engineer visibility** — session IDs, iteration/mode/thinking,
   model params, context pressure, schema provenance.

## Action input shapes (precedence)

1. **Opening-tag attributes (preferred for scalar args)**
   ```xml
   <action type="tool" name="tree" id="t1" path="." max_depth="3" gitignore="true"/>
   ```
   Non-reserved attributes become scalar params (bool/int/float/string).
   Prefer this over embedding a body when args are flat scalars.
2. **Structured body** — JSON object, or XML parameter forms:
   - `<parameter name="command">ls -la</parameter>` (preferred explicit XML)
   - `<param name="command">…</param>` (legacy)
   - natural tags `<command>…</command>`, `<cmd>…</cmd>`, `<cwd>…</cwd>`,
     `<path>…</path>`, `<recursive>true</recursive>` (any `<key>v</key>`)
3. **Text-only body** — `input_type: text` on tool/feed/relic manifests
   (with optional `text_param`, default `input`): body is raw input, no
   JSON/YAML wrapper. Agents use text body as instruction; `<response>` is the
   same text-body concept.

Mixed bodies merge attrs with body params (attrs win only when key absent).

## Leniency rules (optional metadata never stops the turn)

- `id`: missing/empty → auto-generated unique id.
- `name`: missing/empty → infer from body (`tool`/`action`/`name` param, or
  `command`/`cmd`/`argv` → `exec`), else generated `__auto_action_N`.
  Dispatch reports a normal result if unknown — never a protocol_error.
- `type` → default `tool`; `mode` → default `sync`; `timeout` malformed →
  ignored; unknown attrs → scalar params; missing `depends_on` → none.
- Streamed `<response final="true">` closes; later actions are blocked.
- EOF truncation: response tail stays RESPONSE; unterminated action emits
  `unterminated_action` error and unlatches state.

## Autonomous mode (`runtime.mode: autonomous`)

- `max_iterations` is a **per-cycle checkpoint**, not a stop: inject
  `AUTO_CONTINUE`, refire original mission with protocol reminder, keep tools on.
- Thought-only/bare-text close: BARE_TEXT correction once + `AUTO_CONTINUE`
  refire; no PROMOTED/FINALIZE_ON_STALL/THOUGHT_STALL stop.
- Empty upstream response: auto-retry with backoff.
- Stops only on explicit `<response final="true">`, operator cancel/stop, or
  `max_cost_usd` budget cap.

## Success criteria / verification

- Parser: XML params, attrs-only self-closing actions, missing name/id leniency,
  post-final blocking, EOF truncation, safe timeout parse (31 tests).
- Long-horizon: completion-policy test with 4 bare generations past `cap=2`
  still reaches explicit final and refires original mission (28 tests).
- Rendering: XML param bodies format to YAML/key:value in Yaml+PrettyJson;
  partial streamed tags stripped; chips decoded; Raw mode preserves original.
- Live fake-provider e2e: XML `<command>` action parsed+executed; bare
  generation past cap auto-continued to final.
- Manifest schema: tools/feeds/relics input_schema/output_schema parse and
  prompt/catalog tests (18-19 tests).

## Open questions for operator

- Name/alias for the second input type (`text` vs `easy` vs `raw`).
- Should text-only mode apply to workflows too (pending) and what is the
  default text_param per action type?
- Should agent/workflow actions also accept named XML parameters as structured
  step inputs, or keep agent body strictly text?
