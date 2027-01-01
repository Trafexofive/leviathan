---
name: bash-scripts
description: Writing or reviewing a Bash script that will run unattended.
---
- Start with `set -euo pipefail`. Know its holes: it is off inside `if`, `&&` and `||`, and `local x=$(cmd)` hides the failure.
- Quote every expansion. Arrays for argument lists, never a string you split later.
- `rm`, `mv`, `cp` take `--` before a variable. Never `rm -rf "$x/..."` without `${x:?}`.
- Temporary files: `mktemp`, and a trap on EXIT that removes them.
- Write a file through a temporary one beside it, then `mv`: readers never see half of it.
- One instance: `exec 9>lock; flock -n 9 || exit 0`.
- Read lines with `while IFS= read -r`; from find with `-print0` and `-d ''`.
- No `ls` parsing, no `eval`, no backticks, no `cat file | grep`.
- Errors go to stderr and end in a non-zero exit. Check with `bash -n`, then run it on a copy of the data.
