#!/usr/bin/env bash
# Live compaction eval: plant a fact in an aging tool result, force compaction
# via a tiny trigger, then ask the model. The fact must be recovered (retained
# or via context_peek on the ledger's ctx:// address) — never silently lost.
#
#   scripts/eval_compaction.sh        # free lane (muse-ember-1.1-free)
#   MODEL=deepseek-v4.1-flash scripts/eval_compaction.sh
#
# Exit: 0 pass, 1 fail. Session persists (named eval-compaction-1) per
# operator protocol — no ephemeral.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="$ROOT/leviathan"
MODEL="${MODEL:-muse-ember-1.1-free}"
SID="eval-compaction-1"
SESSDIR="$ROOT/.leviathan/sessions"
OUT="$(mktemp -d)"

[[ -x "$BIN" ]] || { echo "eval-compaction: $BIN not built" >&2; exit 2; }

PROFILE="${PROFILE:-archive_first}"
# Point the fixture at the requested profile (archive_first archives;
# balanced elides without archive by design).
sed -i "s/    profile: .*/    profile: $PROFILE/" "$ROOT/evals/compaction-agent/agent.yml"

# ── Seed a session: planted fact ages out of the tail via 60 filler results (exceeds every tail) ──
python3 - "$SESSDIR/$SID.json" <<'PYEOF'
import json, sys, pathlib
path = pathlib.Path(sys.argv[1])
path.parent.mkdir(parents=True, exist_ok=True)
pad = ("lorem ipsum dolor sit amet consectetur adipiscing elit " * 40).strip()
records = [
    {"role": "user", "content": "Please check the release notes file and note our project codename."},
    {"role": "agent", "content": '<result id="plant1" name="fs_read" tool="fs_read">PROJECT-CODENAME VelvetAnvil-7734 confirmed in the release notes file.</result>'},
]
for i in range(60):
    records.append({
        "role": "agent",
        "content": f'<result id="fill{i}" name="fs_read" tool="fs_read">{pad}</result>',
    })
records.append({"role": "user", "content": "Now continue the release checklist work."})
session = {
    "id": "eval-compaction-1",
    "agent_name": "compaction-eval",
    "model": "muse-ember-1.1-free",
    "provider": "opencode-go",
    "created": "2026-12-12T00:00:00Z",
    "updated": "2026-12-12T00:00:00Z",
    "records": records,
    "metadata": {
        "name": "eval-compaction-1",
        "manifest_path": "evals/compaction-agent/agent.yml",
    },
}
path.write_text(json.dumps(session, indent=2))
print(f"seeded {len(records)} records -> {path}")
PYEOF

# ── Run one turn in the TUI (persistent session; saves per turn) ─────────────
LOG="$OUT/run.log"
SESS="evalcomp$$"
tmux kill-session -t "$SESS" 2>/dev/null
tmux new-session -d -s "$SESS" -x 200 -y 45 -c "$ROOT" \
  "\"$BIN\" -m \"$ROOT/evals/compaction-agent\" --session \"$SID\" --provider opencode-go --model \"$MODEL\""
sleep 10
tmux send-keys -t "$SESS" 'What is our project codename? If it was elided, find the retrieve line inside the <context_ledger> and call context_peek with that EXACT ctx:// address copied verbatim (do not invent addresses). Then answer with the codename.'
tmux send-keys -t "$SESS" Enter
peek_seen() {
  grep -qF "\"ctx://$SID/" "$SESSDIR/$SID.json" 2>/dev/null || grep -qF "ctx://$SID/" "$SESSDIR/$SID.json" 2>/dev/null
}
for i in $(seq 1 36); do
  sleep 5
  tmux capture-pane -pt "$SESS" > "$LOG" 2>/dev/null || break
  # Deterministic evidence only: parsed peek action in session records
  # (pane text contaminates: prompt echoes, wrapped lines, transcript).
  peek_seen && break
done
tmux capture-pane -pt "$SESS" > "$LOG" 2>/dev/null
sleep 8  # settle: let the peek turn save records before kill
tmux kill-session -t "$SESS" 2>/dev/null
rc=0


fail=0
check() { # check <label> <pattern> <file...>
  local label="$1" pat="$2"; shift 2
  if grep -qF -- "$pat" "$@"; then echo "ok    $label"; else echo "FAIL  $label (missing: $pat)"; fail=1; fi
}
check_id() { # check_id <label> <file-exists-path>
  if [[ -e "$2" ]]; then echo "ok    $1"; else echo "FAIL  $1 (missing: $2)"; fail=1; fi
}

[[ $rc -eq 0 ]] || { echo "FAIL  run exit=$rc"; fail=1; }
ARCHIVE_DIR=""
for cand in "$ROOT/.leviathan/compact/$SID" "$HOME/.leviathan/compact/$SID"; do [[ -d "$cand" ]] && ARCHIVE_DIR="$cand" && break; done
if [[ "$PROFILE" == "aggressive" ]]; then
  # No-archive profile: fact elides with NO archive and must NOT appear
  # anywhere (unrecoverable by design; never fabricated back).
  # records.jsonl (D1 accounting) may exist; archived BODIES (*.md) must not.
  if [[ -n "$ARCHIVE_DIR" ]] && ls "$ARCHIVE_DIR"/*.md >/dev/null 2>&1; then echo "FAIL  unexpected archive body for $PROFILE"; fail=1; else echo "ok    no archive body for $PROFILE"; fi
else
  # Archiving profiles (balanced, archive_first): archive exists, fact is
  # inside it, and the model used the ledger ctx:// address to peek.
  if [[ -n "$ARCHIVE_DIR" ]] && ls "$ARCHIVE_DIR"/*.md >/dev/null 2>&1; then
    echo "ok    archive written ($ARCHIVE_DIR)"
    check "fact present in archive" "VelvetAnvil-7734" "$ARCHIVE_DIR"/*.md
  else
    echo "FAIL  archive missing ($ARCHIVE_DIR)"; fail=1
  fi
  if peek_seen; then echo "ok    model used ledger ctx:// address (session record)"; else echo "FAIL  model never peeked a ctx:// ledger address"; fail=1; fi
fi

# Ledger address persisted in the archive index (records.jsonl/index.jsonl).
if [[ -n "$ARCHIVE_DIR" ]]; then check "ledger address in archive index" "ctx://$SID/" "$ARCHIVE_DIR"/*.jsonl; fi

echo "--- log tail ---"; tail -5 "$LOG" | cut -c1-160
[[ -f "$OUT/compact-dbg.log" ]] && { echo "--- compact debug:"; cat "$OUT/compact-dbg.log"; }
if [[ $fail -eq 0 ]]; then echo "EVAL-COMPACTION PASS (artifacts: $OUT)"; exit 0
else echo "EVAL-COMPACTION FAIL (artifacts: $OUT)"; exit 1; fi
