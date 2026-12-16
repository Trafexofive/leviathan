#!/usr/bin/env bash
# Headless harness evals. Real turns against a live provider, assertion-based.
#
#   scripts/eval.sh                 # all cases, model from cases.json
#   scripts/eval.sh plain_reply     # one case
#   MODEL=deepseek-v4-pro scripts/eval.sh   # override (costs more; be sparing)
#
# Exit: 0 all passed, 1 any failure. Designed to be cheap enough to run often.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CASES="$ROOT/evals/cases.json"
BIN="$ROOT/cortex-mk3"
ONLY="${1:-}"

command -v jq >/dev/null || { echo "eval: jq is required" >&2; exit 2; }
[[ -x "$BIN" ]] || { echo "eval: $BIN not built (run make)" >&2; exit 2; }

MODEL="${MODEL:-$(jq -r .model "$CASES")}"
PROVIDER="${PROVIDER:-$(jq -r .provider "$CASES")}"
TMO="$(jq -r .timeout_sec "$CASES")"
OUT="$(mktemp -d)"
pass=0; fail=0

printf '\n evals — %s/%s\n\n' "$PROVIDER" "$MODEL"

for id in $(jq -r '.cases[].id' "$CASES"); do
  [[ -n "$ONLY" && "$ONLY" != "$id" ]] && continue
  prompt="$(jq -r --arg id "$id" '.cases[] | select(.id==$id) | .prompt' "$CASES")"
  log="$OUT/$id.log"

  timeout "$TMO" "$BIN" --provider "$PROVIDER" --model "$MODEL" \
      --no-session --ephemeral --no-ansi run -p "$prompt" >"$log" 2>&1
  rc=$?

  problems=()
  [[ $rc -ne 0 ]] && problems+=("exit=$rc")
  while read -r want; do
    [[ -z "$want" ]] && continue
    grep -qF -- "$want" "$log" || problems+=("missing:$want")
  done < <(jq -r --arg id "$id" '.cases[] | select(.id==$id) | .expect[]?' "$CASES")
  while read -r bad; do
    [[ -z "$bad" ]] && continue
    grep -qiF -- "$bad" "$log" && problems+=("forbidden:$bad")
  done < <(jq -r --arg id "$id" '.cases[] | select(.id==$id) | .forbid[]?' "$CASES")

  if [[ ${#problems[@]} -eq 0 ]]; then
    printf ' ok    %-24s\n' "$id"
    pass=$((pass+1))
  else
    printf ' FAIL  %-24s %s\n' "$id" "${problems[*]}"
    printf '       log: %s\n' "$log"
    fail=$((fail+1))
  fi
done

printf '\n %d passed, %d failed\n\n' "$pass" "$fail"
[[ $fail -eq 0 ]] || { echo " run logs kept in $OUT"; exit 1; }
