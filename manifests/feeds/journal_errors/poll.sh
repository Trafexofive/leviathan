#!/usr/bin/env bash
[ -d /run/systemd/system ] || { echo '{"systemd":"not running here"}'; exit 0; }
journalctl -q --no-pager -p err --since '1 hour ago' -o json --output-fields=SYSLOG_IDENTIFIER 2>/dev/null | grep -o '"SYSLOG_IDENTIFIER":"[^"]*"' | cut -d'"' -f4 | sort | uniq -c | sort -rn |
  awk '{ t+=$1; if (NR<=6) s=s (s?", ":"") $2 " " $1 } END { printf "{\"errors_last_hour\":\"%d\",\"from\":\"%s\"}\n", t, (s?s:"nobody") }'
