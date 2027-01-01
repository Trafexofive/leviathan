#!/usr/bin/env bash
df -PTh -x tmpfs -x devtmpfs -x overlay -x squashfs -x efivarfs 2>/dev/null | awk 'NR>1 && !seen[$1]++ {
  p=$6+0; printf "%s\"%s\":\"%s free of %s%s\"", (n++?",":"{"), $7, $5, $3, (p>=90?" NEARLY FULL":"") } END { print (n?"}":"{}") }'
