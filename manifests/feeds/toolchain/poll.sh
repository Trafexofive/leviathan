#!/usr/bin/env bash
# One line each, so the model stops guessing which flags exist.
v() { command -v "$1" >/dev/null && "$@" 2>&1 | grep -oE '[0-9]+\.[0-9]+(\.[0-9]+)?' | head -1; }
printf '{'
sep=''
for t in 'gcc --version' 'clang --version' 'make --version' 'cmake --version' 'gdb --version' 'python3 --version' 'bash --version' 'go version' 'cargo --version' 'node --version' 'docker --version' 'git --version' 'psql --version' 'sqlite3 --version'; do
  # shellcheck disable=SC2086
  n=$(v $t) && [ -n "$n" ] && { printf '%s"%s":"%s"' "$sep" "${t%% *}" "$n"; sep=','; }
done
printf '}\n'
