#!/usr/bin/env bash
# qa_snapshots.sh — visual QA for leviathan TUI.
# Drives the hub through transitions in tmux, captures pane snapshots, and
# asserts invariants that catch the recurring render-bug classes:
#   - stray fragment lines (leftover glyphs like ^ *go$ / ^ *er$)
#   - raw protocol XML leaking into chat/hub text (<action, <harness)
#   - U+FFFD replacement characters (multibyte truncation)
# Snapshots land in .artifacts/qa/<stamp>/ with a report.txt verdict line
# per scenario. Exit 1 if any assertion fails.
# Usage: scripts/qa_snapshots.sh [scenario ...]   (default: all)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 2
STAMP=$(date +%Y%m%d-%H%M%S)
OUT="$ROOT/.artifacts/qa/$STAMP"
mkdir -p "$OUT"
REPORT="$OUT/report.txt"
: > "$REPORT"
BIN="${QA_BIN:-$ROOT/leviathan}"
fails=0

note() { echo "$*" | tee -a "$REPORT"; }
shot() { # name
  tmux capture-pane -pt qa > "$OUT/$1.txt"
}
check() { # scenario file pattern description
  if grep -qE "$2" "$3"; then
    note "FAIL  $1  $4"; fails=$((fails+1))
  else
    note "ok    $1  $4"
  fi
}
check_present() { # scenario pattern file description — match required
  if grep -qE "$2" "$3"; then
    note "ok    $1  $4"
  else
    note "FAIL  $1  $4"; fails=$((fails+1))
  fi
}
frag_check() { # scenario file — stray fragment lines: only spaces + go/er/pp tokens
  if grep -qE '^ {10,}(go|er|pp|ng|in)$' "$2"; then
    note "FAIL  $1  stray fragment lines"; fails=$((fails+1))
    grep -nE '^ {10,}(go|er|pp|ng|in)$' "$2" | head -4 | sed 's/^/      /' >> "$REPORT"
  else
    note "ok    $1  no stray fragments"
  fi
}

start() { # session-name extra-args...
  tmux kill-session -t qa 2>/dev/null
  mkdir -p "$OUT/xdg"
  tmux new-session -d -s qa -x 200 -y 45 -c "$ROOT" "XDG_CONFIG_HOME=$OUT/xdg LEVIATHAN_BOOT=hub LEVIATHAN_FRAME_LOG=${LEVIATHAN_FRAME_LOG:-} LEVIATHAN_FRAME_LOG_MS=${LEVIATHAN_FRAME_LOG_MS:-4} $BIN --name qa-$1 ${2:-}"
  sleep 7
}
stop() {
  tmux kill-session -t qa 2>/dev/null
  # Reap 0-record qa-* shells minted by --name launches (list stays clean;
  # sessions with real turns are kept).
  python3 - "$ROOT" <<'PYEOF'
import json, pathlib, sys
for root in (pathlib.Path(sys.argv[1]) / '.leviathan' / 'sessions',
             pathlib.Path.home() / '.leviathan' / 'sessions'):
    if not root.exists():
        continue
    for f in root.glob('*.json'):
        try:
            d = json.load(open(f))
        except Exception:
            continue
        name = (d.get('metadata') or {}).get('name', '')
        if name.startswith('qa-') and not (d.get('records') or []):
            f.unlink(missing_ok=True)
PYEOF
}
keys() { sleep "${1:-1}"; shift; for k in "$@"; do tmux send-keys -t qa "$k"; sleep 0.35; done; sleep 1.2; }

sc_hub_tour() {
  start tour
  shot 01-home; frag_check hub-tour "$OUT/01-home.txt"
  keys 1 s; shot 02-sessions; frag_check hub-tour "$OUT/02-sessions.txt"
  keys 1 l; shot 03-relics; frag_check hub-tour "$OUT/03-relics.txt"
  keys 1 o; shot 04-home-again; frag_check hub-tour "$OUT/04-home-again.txt"
  keys 1 a; keys 1 0; shot 05-manifests; frag_check hub-tour "$OUT/05-manifests.txt"
  cut -c110- "$OUT/05-manifests.txt" > "$OUT/05-manifests-detail.txt"
  check_present hub-tour 'launchable|engine' "$OUT/05-manifests-detail.txt" "detail card present on right"
  check hub-tour '╭|╰' "$OUT/05-manifests.txt" "no card outline glyphs"
  keys 1 w; shot 06-workflows; frag_check hub-tour "$OUT/06-workflows.txt"
  check_present hub-tour 'standalone' "$OUT/06-workflows.txt" "standalone workflows labeled"
  check_present hub-tour 'owned|agents/' "$OUT/06-workflows.txt" "owned workflows show owner"
  keys 1 C-p; tmux send-keys -t qa 'Settings'; sleep 1; tmux send-keys -t qa Enter; sleep 2; shot 07-settings; frag_check hub-tour "$OUT/07-settings.txt"
  check_present hub-tour 'Hub Field' "$OUT/07-settings.txt" "settings page actually opened"
  stop
}

sc_help() {
  start help
  keys 1 s; keys 1 '?'; shot 10-help-sessions
  check_present help-card 'HELP.*Sessions.*Keys' "$OUT/10-help-sessions.txt" "help sheet header present"
  check help-card '<action|<harness' "$OUT/10-help-sessions.txt" "no raw XML in help"
  stop
}

sc_nested() {
  local sid
  sid=$(ls -t .leviathan/state/*.json 2>/dev/null | grep -v subagent | head -1 | xargs -r basename | sed 's/\.json$//')
  if [ -z "$sid" ]; then note "skip  nested (no root session found)"; return; fi
  tmux kill-session -t qa 2>/dev/null
  tmux new-session -d -s qa -x 140 -y 40 -c "$ROOT" "$BIN --session $sid"
  sleep 7; keys 1 Escape; tmux send-keys -t qa g; sleep 0.3; tmux send-keys -t qa g; sleep 0.8
  keys 1 j; keys 0 j; tmux send-keys -t qa Enter; sleep 2; shot 20-nested
  check nested '<action|<harness|</you_must>' "$OUT/20-nested.txt" "no raw protocol XML in drilled view"
  check nested '�' "$OUT/20-nested.txt" "no replacement chars"
  stop
}

sc_sessions() {
  start sess
  keys 1 s; shot 30-sessions-default
  check_present sessions 'SESSIONS' "$OUT/30-sessions-default.txt" "sessions header rendered"
  keys 1 u; shot 31-sessions-subs-on
  check sessions '<action|<harness' "$OUT/31-sessions-subs-on.txt" "no raw XML in sessions list"
  # Rename (N): prompt renders, typed name lands in list + file; restore after.
  # Filter first so the target row is deterministic (not whatever is on top).
  tmux send-keys -t qa '/'; sleep 0.6; tmux send-keys -t qa 'Ping'; sleep 1; tmux send-keys -t qa Enter; sleep 0.8
  tmux send-keys -t qa N; sleep 1; shot 32-rename-prompt
  check_present sessions 'rename>' "$OUT/32-rename-prompt.txt" "rename prompt rendered"
  tmux send-keys -t qa C-u; sleep 0.5
  tmux send-keys -t qa 'qa-rename-check'; sleep 0.5; tmux send-keys -t qa Enter; sleep 1; shot 33-renamed
  # Assert via the session file (list may still be filtered): name persisted?
  python3 - "$ROOT" >> "$OUT/33-renamed.txt" <<'PYEOF'
import json, pathlib, sys
got = ''
for f in (pathlib.Path(sys.argv[1]) / '.leviathan' / 'sessions').glob('*.json'):
    try:
        n = (json.load(open(f)).get('metadata') or {}).get('name')
    except Exception:
        continue
    if n == 'qa-rename-check':
        got = n
        break
print(got)
PYEOF
  check_present sessions 'qa-rename-check' "$OUT/33-renamed.txt" "renamed session persisted to file"
  python3 - "$ROOT" <<'PYEOF'
import json, pathlib, sys
root = pathlib.Path(sys.argv[1]) / '.leviathan' / 'sessions'
for f in root.glob('*.json'):
    try:
        d = json.load(open(f))
    except Exception:
        continue
    md = d.get('metadata') or {}
    if md.get('name') == 'qa-rename-check':
        md.pop('name', None)
        d['metadata'] = md
        f.write_text(json.dumps(d))
PYEOF
  tmux send-keys -t qa Escape; sleep 0.6
  # Nav: g = top, G = bottom, j/k move by one (vim list semantics).
  sel_line() { grep -E '▌(◉|·)' "$1" | head -1; }
  FIRST="$(sel_line "$OUT/33-renamed.txt")"
  tmux send-keys -t qa G; sleep 1; shot 34-nav-bottom
  BOTTOM="$(sel_line "$OUT/34-nav-bottom.txt")"
  tmux send-keys -t qa g; sleep 1; shot 35-nav-top
  TOP="$(sel_line "$OUT/35-nav-top.txt")"
  if [[ -n "$BOTTOM" && "$BOTTOM" != "$TOP" ]]; then echo "ok    sessions  G/g jump to distinct ends"; else echo "FAIL  sessions  G/g jumps (top='$TOP' bottom='$BOTTOM')"; fails=$((fails+1)); fi
  tmux send-keys -t qa j; sleep 0.8; shot 36-nav-down
  DOWN="$(sel_line "$OUT/36-nav-down.txt")"
  if [[ "$DOWN" != "$TOP" && -n "$DOWN" ]]; then echo "ok    sessions  j moves selection down"; else echo "FAIL  sessions  j did not move (down='$DOWN')"; fails=$((fails+1)); fi
  stop
}

sc_header() {
  start hdr
  keys 1 s; shot 40-hdr-sessions
  check_present header 'LEVIATHAN LEVIATHAN.*Sessions' "$OUT/40-hdr-sessions.txt" "appbar shows section name"
  check_present header '[0-9]+ sessions' "$OUT/40-hdr-sessions.txt" "right block counts sessions"
  check_present header 'sub-agents' "$OUT/40-hdr-sessions.txt" "subline states sub-agent nesting"
  keys 1 a; shot 41-hdr-manifests
  check_present header 'manifests' "$OUT/41-hdr-manifests.txt" "right block counts manifests"
  keys 1 C-p; tmux send-keys -t qa 'Settings'; sleep 1; tmux send-keys -t qa Enter; sleep 2
  tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Header'; sleep 1.2
  tmux send-keys -t qa Enter; sleep 1; shot 42-settings-probe
  check_present header 'Header Bar' "$OUT/42-settings-probe.txt" "Header Bar toggle row exists"
  tmux send-keys -t qa Space; sleep 1.5; shot 43-header-off
  check header 'LEVIATHAN LEVIATHAN' "$OUT/43-header-off.txt" "header hidden after toggle"
  tmux send-keys -t qa Space; sleep 1.5; shot 44-header-on
  check_present header 'LEVIATHAN LEVIATHAN' "$OUT/44-header-on.txt" "header restored after second toggle"
  stop
}

sc_settings_audit() {
  start setaudit
  keys 1 C-p; tmux send-keys -t qa 'Settings'; sleep 1; tmux send-keys -t qa Enter; sleep 2
  tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Sub-Agents'; sleep 1.2; shot 50-set-subagents
  check_present settings-audit 'Sub-Agents Shown' "$OUT/50-set-subagents.txt" "Sub-Agents toggle row exists"
  tmux send-keys -t qa Escape; sleep 0.8; tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Start Page'; sleep 1.2; shot 51-set-startpage
  check_present settings-audit 'Start Page' "$OUT/51-set-startpage.txt" "Start Page enum row exists"
  tmux send-keys -t qa Escape; sleep 0.8; tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Build'; sleep 1.2; shot 52-set-build
  check_present settings-audit 'Build' "$OUT/52-set-build.txt" "Build info row exists"
  tmux send-keys -t qa Escape; sleep 0.8; tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Default Provider'; sleep 1.2; shot 53-set-engine
  check_present settings-audit 'Default Provider' "$OUT/53-set-engine.txt" "ENGINE provider row exists"
  tmux send-keys -t qa Escape; sleep 0.8; tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Frame Log Path'; sleep 1.2; shot 54-set-dev
  check_present settings-audit 'Frame Log Path' "$OUT/54-set-dev.txt" "DEV frame log row exists"
  tmux send-keys -t qa Escape; sleep 0.8; tmux send-keys -t qa '/'; sleep 0.8; tmux send-keys -t qa 'Key Log Path'; sleep 1.2; shot 55-set-keylog
  check_present settings-audit 'Key Log Path' "$OUT/55-set-keylog.txt" "DEV key log row exists"
  stop
}

sc_chatcompletion() {
  start completion "-m default"
  # Agent chat -> live slash menu. Up/Down must cycle options, not
  # fall through to prompt history; Enter must commit the selected command.
  sleep 2
  tmux send-keys -t qa '/'; sleep 0.4; tmux send-keys -t qa 'c'; sleep 0.8; shot 66-slash-menu
  check_present chat-completion '/cancel|/clear|/commands' "$OUT/66-slash-menu.txt" "slash completion menu renders"
  tmux send-keys -t qa Down; sleep 0.5; shot 67-slash-down
  check_present chat-completion '/clear|/commands' "$OUT/67-slash-down.txt" "Down cycles slash options"
  tmux send-keys -t qa Up; sleep 0.5; shot 68-slash-up
  check_present chat-completion '/cancel' "$OUT/68-slash-up.txt" "Up cycles slash options"
  tmux send-keys -t qa Enter; sleep 0.8; shot 69-slash-commit
  if grep -qE '› /' "$OUT/69-slash-commit.txt"; then
    note "FAIL  chat-completion  Enter left raw slash text (skip/commit bug)"; fails=$((fails+1))
  else
    note "ok    chat-completion  Enter commits selected slash command"
  fi
  stop
}

sc_chatstream() {
  start stream "-m default --model subq-savant-1.4-free"
  # Live paint: long-form answer must appear incrementally, not pop at end.
  tmux send-keys -t qa 'Write a numbered list from 1 to 30, each line: item N - one short fact about tailscale. No preamble.'; tmux send-keys -t qa Enter
  local seen="" i
  for i in $(seq 1 24); do
    sleep 5; shot "7${i}-stream-poll"
    if grep -q 'item 30' "$OUT/7${i}-stream-poll.txt" 2>/dev/null; then seen="$i"; break; fi
  done
  if [[ -n "$seen" ]]; then
    note "ok    chat-stream  long answer painted (item 30 by poll $seen)"
  else
    note "FAIL  chat-stream  item 30 never painted"; fails=$((fails+1))
  fi
  # Growth evidence: an intermediate capture must show partial items.
  if grep -lq 'item 5' "$OUT"/7*-stream-poll.txt 2>/dev/null; then
    note "ok    chat-stream  intermediate items painted live"
  else
    note "FAIL  chat-stream  no intermediate paint captured"; fails=$((fails+1))
  fi
  check_present chat-stream 'turn 1/100' "$OUT/7${i}-stream-poll.txt" "turn completed"
  stop
}

sc_manifestpages() {
  start pages "-m default --model subq-savant-1.4-free"
  sleep 3
  tmux send-keys -t qa C-k; sleep 2.2; shot 70-page-workflow
  check_present manifestpages 'deep-dive' "$OUT/70-page-workflow.txt" "ctrl-k lands on owned workflow page"
  tmux send-keys -t qa C-k; sleep 2.2; shot 71-page-tool
  check_present manifestpages 'TOOL' "$OUT/71-page-tool.txt" "ctrl-k lands on tool page"
  tmux send-keys -t qa C-j; sleep 2.2; shot 72-page-back
  check_present manifestpages 'deep-dive' "$OUT/72-page-back.txt" "ctrl-j cycles back to workflow"
  stop
}

sc_chatops() {
  start chatops "-m default --model subq-savant-1.4-free"
  sleep 3
  tmux send-keys -t qa 'Reply with OK only.'; tmux send-keys -t qa Enter
  for i in $(seq 1 20); do sleep 3; tmux capture-pane -pt qa > "$OUT/80-chatops-turn.txt" 2>/dev/null; grep -q 'OK' "$OUT/80-chatops-turn.txt" && break; done
  tmux send-keys -t qa Escape; sleep 1
  tmux send-keys -t qa V; sleep 0.8
  tmux send-keys -t qa j; sleep 0.6; tmux send-keys -t qa j; sleep 0.8
  tmux send-keys -t qa p; sleep 1.2; shot 83-piped
  check_present chat-ops 'OK' "$OUT/83-piped.txt" "V range pipe fills composer"
  stop
  # Fresh session for /explain (composer staging is assertable pre-submit).
  start chatopsb "-m default --model subq-savant-1.4-free"
  sleep 3
  tmux send-keys -t qa 'Reply with OK only.'; tmux send-keys -t qa Enter
  for i in $(seq 1 20); do sleep 3; tmux capture-pane -pt qa > "$OUT/84-explain-turn.txt" 2>/dev/null; grep -q 'OK' "$OUT/84-explain-turn.txt" && break; done
  for i in $(seq 1 20); do sleep 2; tmux capture-pane -pt qa > "$OUT/84-explain-turn.txt" 2>/dev/null; grep -q 'idle' "$OUT/84-explain-turn.txt" && break; done
  tmux send-keys -t qa Escape; sleep 1
  tmux send-keys -t qa '/explain'; tmux send-keys -t qa Enter; sleep 1.2; shot 85-explain
  check_present chat-ops 'Explain the following block' "$OUT/85-explain.txt" "/explain stages explanation ask"
  stop
}

sc_chatpowers() {
  # Resumes the operator DeepSearch session read-mostly: back it up so pop/test
  # turns never persist damage into it.
  local dsfile="$ROOT/.leviathan/sessions/agent-lib-cpp-1796927543443.json"
  [ -f "$dsfile" ] && cp "$dsfile" "$OUT/deepsearch-session-backup.json"
  tmux kill-session -t qa 2>/dev/null
  mkdir -p "$OUT/xdg"
  tmux new-session -d -s qa -x 200 -y 45 -c "$ROOT" "XDG_CONFIG_HOME=$OUT/xdg $BIN --session agent-lib-cpp-1796927543443"
  sleep 9
  tmux send-keys -t qa Escape; sleep 1
  tmux send-keys -t qa Space; sleep 1
  tmux send-keys -t qa p; sleep 1.2; shot 60-pipe-composer
  check_present chat-powers 'Research question' "$OUT/60-pipe-composer.txt" "pipe fills composer with block text"
  tmux send-keys -t qa Escape; sleep 1
  tmux send-keys -t qa C-z; sleep 1.5; shot 61-pop
  check_present chat-powers 'hist ' "$OUT/61-pop.txt" "after pop footer renders"
  tmux send-keys -t qa C-o; sleep 0.8; tmux send-keys -t qa C-o; sleep 1.5; shot 62-altview
  check_present chat-powers 'BLOCK INSPECTOR' "$OUT/62-altview.txt" "alt two-pane inspector renders"
  tmux send-keys -t qa C-o; sleep 0.6
  tmux send-keys -t qa C-g; sleep 1.5; shot 63-canvas
  check_present chat-powers 'CONTEXT CANVAS' "$OUT/63-canvas.txt" "context canvas renders"
  tmux send-keys -t qa q; sleep 0.8
  tmux send-keys -t qa C-a; sleep 1.5; shot 64-artifacts
  check_present chat-powers 'ARTIFACTS' "$OUT/64-artifacts.txt" "artifacts browser renders"
  tmux send-keys -t qa Enter; sleep 1.2; shot 65-artifact-preview
  check_present chat-powers 'ARTIFACTS' "$OUT/65-artifact-preview.txt" "artifact preview renders"
  check_present chat-powers '.artifacts/|compact/' "$OUT/65-artifact-preview.txt" "preview shows artifact path"
  stop
  [ -f "$OUT/deepsearch-session-backup.json" ] && cp "$OUT/deepsearch-session-backup.json" "$ROOT/.leviathan/sessions/agent-lib-cpp-1796927543443.json"
}

ran=0
for sc in ${@:-hub-tour help nested sessions header settings-audit chatcompletion chatstream manifestpages chatops chatpowers}; do
  case "$sc" in
    hub-tour) sc_hub_tour ;;
    help) sc_help ;;
    nested) sc_nested ;;
    sessions) sc_sessions ;;
    header) sc_header ;;
    settings-audit) sc_settings_audit ;;
    chatcompletion) sc_chatcompletion ;;
    chatstream) sc_chatstream ;;
    manifestpages) sc_manifestpages ;;
    chatops) sc_chatops ;;
    chatpowers) sc_chatpowers ;;
    *) note "unknown scenario: $sc"; fails=$((fails+1)) ;;
  esac
  ran=$((ran+1))
done

note ""
if [ "$fails" -eq 0 ]; then note "QA PASS ($ran scenarios) — snapshots in .artifacts/qa/$STAMP"; else note "QA FAIL: $fails assertion(s) — snapshots in .artifacts/qa/$STAMP"; fi
exit $((fails > 0))
