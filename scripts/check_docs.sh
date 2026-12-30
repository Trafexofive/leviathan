#!/usr/bin/env bash
# Doc integrity gate. Living docs must not point at files that no longer exist,
# and must not pin absolute test counts (those rot). Only unambiguous repo paths
# are checked: a token beginning with a known top-level directory. Bare basenames
# ("tool.yml") and planned-but-unwritten files are ignored on purpose.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 2

DOCS=(TODO.md docs/notes/AGENDA.md docs/notes/CONTINUATION.md docs/plans/COMPACTION_PLAN.md manifests/PLANNED.md)
TOPS="src|docs|manifests|scripts|evals|config|include|tests|share|infra"
missing=0
checked=0

for doc in "${DOCS[@]}"; do
  if [[ ! -f "$doc" ]]; then echo "FAIL  missing doc: $doc"; missing=$((missing+1)); continue; fi
  while read -r ref; do
    [[ -z "$ref" ]] && continue
    case "$ref" in http*|~*) continue ;; esac
    checked=$((checked+1))
    if [[ ! -e "$ref" ]]; then
      echo "FAIL  $doc -> $ref (no such path)"
      missing=$((missing+1))
    fi
  done < <(grep -oE "($TOPS)/[A-Za-z0-9_./-]+\.[a-z]+" "$doc" | sort -u)
done

stale=0
for doc in "${DOCS[@]}"; do
  if grep -qE "test-(parser|protocol).*\([0-9]+/[0-9]+" "$doc" 2>/dev/null; then
    echo "FAIL  $doc pins an absolute test count (say: must report 0 failed)"
    stale=$((stale+1))
  fi
done

echo
echo " docs: $checked references checked, $missing missing, $stale stale counts"
[[ $missing -eq 0 && $stale -eq 0 ]]
