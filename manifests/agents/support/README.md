# support — Harness Support Agent

Top-level operator support agent ("harness's harness"): diagnoses LEVIATHAN
runtime, context, manifests, sessions, and TUI issues. Imports the standard
tool surface plus `context_analyze` (offline stats + SubQ Snap + Savant LLM).

Launch:

```bash
leviathan -m support
```

Typical uses:
- analyse a raw context dump (`/context dump` in chat) via `context_analyze`
- audit session/manifest regressions and protocol failures
- review evals and propose next verification steps
