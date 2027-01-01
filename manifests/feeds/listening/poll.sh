#!/usr/bin/env bash
ss -tlnH | awk '{ n=split($4,a,":"); port=a[n]; addr=substr($4,1,length($4)-length(port)-1); key=(addr ~ /^(127\.|\[::1\])/) ? "local" : "public"; if (!seen[key port]++) v[key]=v[key] (v[key]?" ":"") port }
  END { printf "{\"reachable_from_outside\":\"%s\",\"local_only\":\"%s\"}\n", (v["public"]?v["public"]:"none"), (v["local"]?v["local"]:"none") }'
