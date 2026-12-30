# Leviathan Issues

## TUI test run 2026-12-17

Tested: `~/.local/bin/leviathan` (112522016 bytes, Dec 17 02:02) via tmux (`tmux -L ltui-test`, 140x42 unless noted).
Isolated env: `XDG_CONFIG_HOME=/tmp/ltui-config LEVIATHAN_HOME=/tmp/ltui-root HOME=/tmp/ltui-home TERM=xterm-256color`, manifests symlinked to repo manifests. Secrets sourced from `~/.config/zsh/secrets.zsh` (not printed). No source edits, no make/install, no commits.

### Summary
- Ring order missing Relics and not matching spec (Chat→Workflows→Tools→Relics→Feeds).
- Slash dropdown does not appear on bare `/`; appears only after further chars.
- Composer state persists across navigation; C-u did not clear; backspace at edge navigates back to Home.
- `?` help is context-sensitive on Home but composer-mode help shows timeline keybinds (not clean composer binds).
- Artifacts panel (Ctrl-A) not closable by Esc (only Ctrl-A/q).
- Home renders; zen toggle works; nav j/k/g/G works. Sessions/Feeds/Workflows/Tools pages render.

## TUI regression 2026-12-17

Tested: `~/.local/bin/leviathan` (121210560 bytes, Dec 17 06:22) via tmux (`tmux -L ltui2-test`, 140x42).
Isolated env: `XDG_CONFIG_HOME=/tmp/ltui2-config LEVIATHAN_HOME=/tmp/ltui2-root HOME=/tmp/ltui2-home TERM=xterm-256color`, manifests symlinked to `/tmp/ltui2-root/manifests -> /home/mlamkadm/repos/active/substrate/projects/leviathan/manifests`. Secrets sourced from `~/.config/zsh/secrets.zsh` (not printed). No source edits/build/commit. Budget limited (~12-15 min); partial coverage.

### Passes (observed)
- **Home renders / field**: Launch into TUI shows centered "No conversation yet / Type a prompt below..." over full-bleed field (background present in live pane; plain capture loses color). Status bar: `default · opencode-go/deepseek-v4.1-flash · ● ready · ctx 4.0k/1.0M`.
- **Slash completion (bare `/`)**: typing `/` in empty composer opens stacked completion immediately with kinds/descriptions (`[cmd] ...`). `Ctrl-J`/`Ctrl-K` traverse selection and update composer (`/agents` ↔ `/artifacts`). Arrow-traverse not separately re-tested but Ctrl-J/K work. `Tab` on bare `/` = LCP only (no cycle; stayed at `/`). `/deb`+`Tab` completes to `/debug`.
- **`/model ` args**: `/model ` shows arg suggestions including history + provider/model entries (`opencode-go/iceman-contributor-free` history, provider/model rows).
- **Commands run**: `/help` rendered (no removed aliases seen: `/cont`, `/commands`, `/exit`, `/cancel`, `/prompts`, `/dump-prompt` absent). `/rename test` → `no active session to rename`. `/describe hello` → `no active session to describe`. `/session show` → `no active session`. `/context` shows window/trim/compact/cost state. `/cost` shows spent/cap/tokens/engine.
- **Composer basics**: `Ctrl-U` clears composer (typed `hello world` then Ctrl-U -> empty). Backspace on empty composer stays (no navigation/crash).
- **`!` shell command**: `!echo hi` + Enter executed; block rendered (`$ echo hi` / `hi`). (Composer retained `!echo hi` text after submit.)
- **Select-mode block ops**: Esc to timeline, `j/k/G` selection works (selected block marked with `▌`). `x` deletes selected block (+ rows changed), `u` restores, `U` re-deletes. `Y` yank-refs executed (no visible notice in plain capture). `J/K` moves block up/down (verified row reorder) and `u` undoes move.
- **Select-mode `?` help**: Esc then `?` opens block-ops help overlay (`HELP · BLOCK`, keys: Enter/j/k/g/G/z/y/Y/x/J/K/u/U/a/p/Space/v/V/P/e/Ctrl-Z/Ctrl-J/K). Dismissed with Esc.
- **Manifest ring reachable**: Ctrl-J/K cycles 5 pages: Chat(1, no header bar) / Workflows(2/5) / Tools(3/5) / Relics(4/5) / Feeds(5/5). All 5 pages rendered (empty states included where applicable). Observed ring order by key was non-sequential (Ctrl-J from Chat -> Feeds; Ctrl-K from Feeds -> Chat -> Workflows -> Tools -> Relics), but all 5 reachable.

### Tickets

**REG-001 (medium, setup/default) — Isolated launch did not default to `subq/subq-savant-1.4`; subq missing from provider picker**
- Steps: launch with instructed isolated env (`source ~/.config/zsh/secrets.zsh; XDG_CONFIG_HOME=/tmp/ltui2-config LEVIATHAN_HOME=/tmp/ltui2-root HOME=/tmp/ltui2-home TERM=xterm-256color ~/.local/bin/leviathan`).
- Observed: provider picker shown (17 items: deepseek..llamacpp) with no `subq` entry; no default resolution to subq/subq-savant-1.4. Had to manually select opencode-go then `/model opencode-go/iceman-contributor-free`.
- Expected: per task, default agent resolves to `subq/subq-savant-1.4` using `SUBQ_API_KEY`; subq available.
- Evidence: provider picker list ended at `llamacpp — llama.cpp (local, fast)  ─ 17 items`; model picker showed opencode-go models only after manual provider choice.
- Suspected: isolated XDG/HOME config has no default provider/model; subq provider not registered in this binary/build or not exposed in picker; secrets not mapped to expected env name.

**REG-002 (low, slash/args) — `/debug ` shows no arg suggestions**
- Steps: type `/debug` (Tab completes) then type space.
- Observed: composer shows `/debug  ` with no completion/arg suggestion list.
- Expected: arg suggestions for `/debug` (per checklist).
- Evidence: capture shows only composer line `/debug  █` and status bar; no suggestion rows.
- Suspected: debug command has no arg completer registered, or completer not triggered for space.

**REG-003 (low, help/commands) — `cp-all` not visible in `/help` output (task expects it exists)**
- Steps: run `/help`, grep output.
- Observed: no `cp-all` match in `/help` text; also no removed aliases (`/cont /commands /exit /cancel /prompts /dump-prompt`) found.
- Expected: removed aliases absent; `cp-all` exists (per checklist note).
- Evidence: `grep -nE "(/cont |/commands|/exit|/cancel|/prompts|/dump-prompt|cp-all)"` returned no matches.
- Suspected: command renamed/not exposed in help, or checklist expectation outdated.

**REG-004 (medium, UX/help) — `?` in empty composer inserts literal `?` instead of opening composer help**
- Steps: empty composer, press `?`.
- Observed: `?` character inserted into composer (`?█`); no help overlay.
- Expected: "`?` composer help clean key groups + animated" (while select-mode `?` opens block-ops help).
- Evidence: composer line became `?█` after keypress.
- Suspected: composer-mode `?` binding missing/misrouted; select-mode binding works.

**REG-005 (low, shell) — `!echo hi` executes but composer retains command text after submit**
- Steps: type `!echo hi`, press Enter/C-m.
- Observed: command executed and output block appended (`$ echo hi` / `hi`), but composer still showed `!echo hi` after execution.
- Expected: command submits cleanly; composer likely should clear (or clearly indicate submitted state).
- Evidence: post-submit capture shows output block plus composer still containing `!echo hi`.
- Suspected: shell-command submit path not clearing composer buffer.

### Not fully covered / partial
- **Manifest ring details**: did not verify Enter opens instance, context_discover origin `manifests-lab · lab`, Manifests page CMD/lab agents, filter (f/facet digits) persistence across Sessions (`r`/home then back `m`), or relaunch persistence (ran out of time after accidental detail-open navigation).
- **Settings**: not verified (Layout Auto/Sidebar/Stacked/Compact/Arcade live apply, KEYS section, theme Graphite/Neon, Extra Manifest Dirs, money cap, ui.json persistence).
- **Sessions page**: not verified (r rename / i describe prompts, d,d delete confirmation, delete live session kills+deletes, `?` help, no static legends).
- **Streaming**: not verified (no model prompt sent; provider/key situation uncertain in isolated env).
- **Zen retracts header with pill**: not explicitly toggled/verified.
- **`?` composer help animation/clean key groups**: not verifiable because composer `?` did not open help (REG-004).


### Triage / resolutions (2026-12-17 autonomous)
- **REG-001 fixed**: provider picker now lists `subq` (SubQ Savant 4M · Snap) first and appends any unlisted available provider; bare no-config launch resolves the default agent manifest before picker, so isolated launch boots chat as `subq/subq-savant-1.4` without picker (verified).
- **REG-002 fixed**: completing a command with Tab now refreshes live completion immediately, so `/debug ` + `/model ` arg suggestions appear without another key (test-chat-scene passes).
- **REG-003 not a bug**: `/cp-all` is present in `/help` lines (`copy transcript (file fallback)`); earlier grep likely ran against a truncated notice capture.
- **REG-004 fixed**: `?` on an empty composer opens the animated help sheet; with text present it inserts a literal `?`.
- **REG-005 fixed**: `!cmd` clears the composer immediately, tick live marking + worker wake hook (`bridge.wakeNow`) makes output land without a key press; `!!cmd` still inserts output into composer.
