#!/usr/bin/env bash
command -v nvidia-smi >/dev/null || { echo '{"gpu":"no nvidia-smi on this machine"}'; exit 0; }
IFS=, read -r name used total load temp < <(nvidia-smi --query-gpu=name,memory.used,memory.total,utilization.gpu,temperature.gpu --format=csv,noheader,nounits)
apps=$(nvidia-smi --query-compute-apps=process_name,used_memory --format=csv,noheader,nounits | awk -F', ' '{n=split($1,p,"/"); printf "%s%s %s MiB", (NR>1?", ":""), p[n], $2}')
printf '{"gpu":"%s","memory":"%s of %s MiB, %s MiB free","load":"%s%%","temperature":"%s C","processes":"%s"}\n' "$name" "${used// /}" "${total// /}" "$((total - used))" "${load// /}" "${temp// /}" "${apps:-none}"
