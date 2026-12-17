---
name: inkcell-gates
description: >
  Build/test/deploy gates for inkcell + the calendar product: make
  test, warning-budget (-Werror), test-examples, always-redeploy-both-
  binaries with hash verification, and live tmux verification against
  scratch stores. Activate before calling any inkcell/calendar change
  done, before committing, and when a test seems to pass suspiciously.
---

# inkcell gates — the ship checklist

## Build + deploy (every calendar change, no exceptions)

```sh
make -C examples/calendar          # builds build/examples/{calendar_demo,calendar}
make -C examples/calendar install  # copies BOTH to ~/.local/bin
md5sum build/examples/calendar_demo ~/.local/bin/calendar_demo  # must match
```

The operator tests in `build/examples/` **and** `~/.local/bin/`.
A stale binary in either place invalidates your verification —
in fact the classic failure is testing the installed copy while the
build copy is stale (or denting the reverse). Hash-check both.

## Repo gates

```sh
make test               # core tests incl. test-notify, test-runtime
make warning-budget     # -Werror build of lib + tests + examples
make test-examples      # every example smoke-runs, no hangs
```

- `warning-budget` builds **all** examples. If it fails inside
  `examples/tower-of-babel` (nested checkout, operator WIP: check
  `git -C examples/tower-of-babel status` for uncommitted work),
  verify the calendar TUs themselves compiled clean in that run and
  say so explicitly — don't "fix" the submodule tree blindly.
- A transient `ar: file format not recognized` on libinkcell.a
  usually means a concurrent make truncated it mid-write; just
  re-run.

## Product verification (live, tmux)

Calendar behavior is proven in a tmux pane against a **scratch**
store, never the operator's real one:

```sh
tmux new-session -d -x 120 -y 38 -s t \
  "env INKCELL_CALENDAR_STORE=/tmp/gateNN/store.json ~/.local/bin/calendar_demo"
```

- Assert on store JSON (`python3 -c json.load(...)`) and CLI output
  (`--store` flag), not on vibes. UI captures are supporting evidence.
- Mouse: inject SGR sequences as hex keys:
  `tmux send-keys -t t -H 1b 5b 3c 30 3b ...` for `ESC[<0;x;yM`
  (press) / `m` (release); wheel buttons 64/65. Coordinates are
  1-based terminal cells matching capture-pane columns.
- Cross-front-end gates: TUI edit visible via CLI within ~2s and
  vice versa; agent mutation undoable via `calendar undo`; sync
  round-trips (fake server or Radicale) with idempotent re-sync.
- Agent live tests: free lane default
  (`OPENCODE_GO_API_KEY`, model `iceman-contributor-free`). A
  missing/expired key must surface as its clear error string, not a
  hang. Never spend paid lanes without asking.

## Commit gate

All of: relevant tests green · both binaries redeployed + hashed ·
live verification captured · explicit file list staged (never
`git add -A`) · commit message states what/why/verified. If any
gate couldn't run, the commit message says which and why.
