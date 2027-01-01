#!/usr/bin/env bash
docker info >/dev/null 2>&1 || { echo '{"docker":"not reachable"}'; exit 0; }
up=$(docker ps --format '{{.Names}}' | paste -sd, | sed 's/,/, /g')
bad=$(docker ps -a --filter health=unhealthy --filter status=restarting --format '{{.Names}} {{.Status}}' | paste -sd, | tr -d '"')
printf '{"running":"%s","trouble":"%s"}\n' "${up:-none}" "${bad:-none}"
