#!/usr/bin/env bash
# qa_cli.sh — CLI surface QA: golden help captures + drift assertions.
#   QA_BLESS=1 scripts/qa_cli.sh   # (re)write goldens from current binary
#   scripts/qa_cli.sh              # diff against goldens + drift checks
# Goldens live in scripts/qa_cli_golden/ and are committed. Any intentional
# CLI surface change must re-bless in the same commit.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 2
BIN="${QA_BIN:-$ROOT/leviathan}"
GOLD="$ROOT/scripts/qa_cli_golden"
fails=0
mkdir -p "$GOLD"

golden() { # name args...
  local name="$1"; shift
  local f="$GOLD/$name.txt"
  if [ "${QA_BLESS:-0}" = 1 ]; then
    "$BIN" "$@" 2>&1 | sed "s#$BIN:#leviathan:#" > "$f"
    echo "blessed $name"
    return 0
  fi
  if [ ! -f "$f" ]; then echo "FAIL  $name (no golden; run QA_BLESS=1)"; fails=$((fails+1)); return 0; fi
  if ! diff -u "$f" <("$BIN" "$@" 2>&1 | sed "s#$BIN:#leviathan:#") > /tmp/qa_cli_diff.txt; then
    echo "FAIL  $name (golden drift; re-bless only if intentional)"; fails=$((fails+1))
    head -20 /tmp/qa_cli_diff.txt | sed 's/^/      /'
  else
    echo "ok    $name"
  fi
}

# Drift: every provider list --providers reports must appear in --help.
drift_check() {
  local listed helpList missing=0
  listed=$("${BIN}" list --providers 2>/dev/null | awk 'NR>2 && $1!="" {print $1}')
  helpList=$("${BIN}" --help 2>/dev/null | sed -n 's/.*LLM provider (\([^)]*\)).*/\1/p' | tr ',' ' ')
  for p in $listed; do
    case " $helpList " in
      *" $p "*) ;;
      *) echo "FAIL  drift: provider '$p' missing from --help list"; missing=$((missing+1)) ;;
    esac
  done
  [ "$missing" -eq 0 ] && echo "ok    drift: help covers all providers"
  fails=$((fails+missing))
  return 0
}

# Registry drift: every long flag in cli_flags.hpp must appear in some
# help surface (general/run/serve/config/list). Registry is the source.
registry_check() {
  local helpall f missing=0
  helpall=$({ "$BIN" --help 2>/dev/null; "$BIN" help run 2>/dev/null; "$BIN" help serve 2>/dev/null; "$BIN" help config 2>/dev/null; "$BIN" help list 2>/dev/null; })
  for f in $(grep -oE '"[a-z][a-z0-9-]*"' src/cli/cli_flags.hpp | tr -d '"' | sort -u); do
    if ! grep -q -- "--$f" <<< "$helpall"; then
      echo "FAIL  registry: flag '--$f' missing from all help surfaces"; missing=$((missing+1))
    fi
  done
  [ "$missing" -eq 0 ] && echo "ok    registry: all flags documented"
  fails=$((fails+missing))
  return 0
}

golden help-general --help
golden help-list list --help
golden version --version
drift_check
registry_check

if [ "$fails" -eq 0 ]; then echo "QA CLI PASS"; else echo "QA CLI FAIL: $fails"; fi
exit $((fails > 0))
