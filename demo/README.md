# demo/ — recordings, screenshots and repro commands

Empty scaffold. Each demo (`docs/DEMOS.md`) gets an entry here when measured:

| Demo | Capture | Repro command |
|---|---|---|
| 1 — Whole-Repo X-Ray | ⬜ screenshot/report | ⬜ |
| 2 — The Uncompacted Agent | ⬜ TUI recording / footer growth | ⬜ |
| 3 — Contradiction Finder | ⬜ report table | ⬜ |
| 4 — Snap Control Plane | ⬜ transcript with decisions | ⬜ |

Naming: `<demo#>-<slug>-<YYYYMMDD>.<ext>` (`.png` / `.gif` / `.mp4` / `.md`).
Every capture must reference the `runs/` directory + harness commit SHA it was
taken from. Large videos: keep under `demo/` only if < ~20 MB, otherwise link
from the README and keep the file local.
