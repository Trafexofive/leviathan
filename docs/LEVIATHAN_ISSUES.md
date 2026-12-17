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

