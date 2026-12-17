#!/usr/bin/env bash
# live-lab graph check. LLM only when LEVIATHAN_LIVE=1.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
MANIFEST="$ROOT/manifests/agents/live-lab/agent.yml"
BIN="${LEVIATHAN_BIN:-$HOME/.local/bin/leviathan}"
if [[ ! -x "$BIN" ]]; then
  BIN="$ROOT/leviathan"
fi
if [[ ! -x "$BIN" ]]; then
  echo "no leviathan binary (install or set LEVIATHAN_BIN)" >&2
  exit 1
fi

echo "== list --agents (must include live-lab) =="
"$BIN" list --agents 2>/dev/null | grep -E 'live-lab|echo-worker|probe-worker' || {
  echo "WARN: list --agents did not print live-lab (still trying dry-run)" >&2
}

echo "== dry-run load =="
"$BIN" --dry-run -m "$MANIFEST" 2>&1 | tail -20

if [[ "${LEVIATHAN_LIVE:-0}" != "1" ]]; then
  echo "== skip LLM (set LEVIATHAN_LIVE=1 to ping) =="
  exit 0
fi

echo "== live ephemeral present-yourself =="
"$BIN" --headless --ephemeral -m "$MANIFEST" -p "present yourself in one short final. name, engine, children. no tools." 2>&1 | tail -40
