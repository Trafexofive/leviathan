# Command manifests

Declarative slash commands, discovered from `manifests/commands/**/command.yml`
(and `*.yaml`). Builtins stay in code when they bind directly to runtime state
(sessions, tools, model, UI); manifest commands are prompt/macro commands that
expand into composer text or agent prompts.

## Schema

```yaml
kind: command
name: plan                  # optional; defaults to parent dir name
description: Turn a goal into a concrete plan
argument_hint: <goal>       # shown in completion dropdown
args: [goal]                # named args for ${goal} placeholders (optional)
prompt: |                   # body/template accepted too
  Break the following goal into a concrete plan: ${goal}
  Raw arguments: $ARGUMENTS
```

Placeholders: `$ARGUMENTS`, `${ARGUMENTS}`, `{{args}}`, positional `${1}..${N}`,
named `${argname}` when `args:` declares names. Completion shows `[command]`
kind; argument history and static suggestions work like builtins.

## Validation rules

- Must have a non-empty `prompt`/`body`/`template`.
- `kind` if present must be `command`.
- Name must not collide with builtin slash commands (builtin executes first).
