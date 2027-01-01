#!/usr/bin/env bash
[ -d /run/systemd/system ] || { echo '{"systemd":"not running here"}'; exit 0; }
list() { systemctl "$@" list-units --failed --plain --no-legend 2>/dev/null | awk '{print $1}' | paste -sd, | sed 's/,/, /g'; }
s=$(list); u=$(list --user)
printf '{"system":"%s","user":"%s"}\n' "${s:-none failed}" "${u:-none failed}"
