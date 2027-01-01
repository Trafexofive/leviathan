#!/usr/bin/env python3
"""docker, read-only."""
from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tail, tool  # noqa: E402


FIELDS = {"images": ("image", "ls"), "compose": ("compose", "ls", "-a"), "disk": ("system", "df")}


@tool
def main(show: str = "ps", name: str = "", lines: int = 80, since: str = "", all_: bool = True):
    rows = lambda text: [json.loads(l) for l in text.splitlines() if l.startswith("{")]
    if show in ("logs", "inspect"):
        if not name or name.startswith("-"):
            raise Fail(f"{show} needs the name of a container")
    if show == "logs":
        p = run(["docker", "logs", "--timestamps", "--tail", str(lines), *(["--since", since] if since else []), name])
        return {"name": name, "log": tail("\n".join(sorted((p.stdout + p.stderr).splitlines())), 24000)}
    if show == "inspect":
        c = json.loads(run(["docker", "container", "inspect", name]).stdout)[0]
        conf, host, state = c["Config"], c["HostConfig"], c["State"]
        return {"name": c["Name"].lstrip("/"), "image": conf["Image"], "state": {k: state.get(k) for k in ("Status", "ExitCode", "OOMKilled", "Error", "StartedAt", "FinishedAt")},
                "health": (state.get("Health") or {}).get("Status"), "restarts": c["RestartCount"], "restart_policy": host["RestartPolicy"]["Name"],
                "command": (conf.get("Entrypoint") or []) + (conf.get("Cmd") or []), "user": conf.get("User") or "root", "env_names": sorted(e.split("=", 1)[0] for e in conf.get("Env") or []),
                "mounts": [f"{m.get('Source') or m.get('Name')} -> {m['Destination']}{'' if m['RW'] else ' (ro)'}" for m in c["Mounts"]],
                "ports": {k: [f"{b['HostIp']}:{b['HostPort']}" for b in v or []] for k, v in (c["NetworkSettings"]["Ports"] or {}).items()},
                "networks": list(c["NetworkSettings"]["Networks"]), "memory_limit": host["Memory"] or None, "cpus": host["NanoCpus"] / 1e9 or None, "privileged": host["Privileged"]}
    if show != "ps":
        text = run(["docker", *FIELDS[show], "--format", "json"]).stdout
        return {show: json.loads(text) if text.startswith("[") else [{k: v for k, v in r.items() if v not in ("", "N/A")} for r in rows(text)]}
    use = {r["Name"]: r for r in rows(run(["docker", "stats", "--no-stream", "--format", "json"], ok=None).stdout)}
    return {"containers": [{"name": r["Names"], "image": r["Image"], "state": r["State"], "status": r["Status"], "ports": r["Ports"],
                            "memory": use.get(r["Names"], {}).get("MemUsage"), "cpu": use.get(r["Names"], {}).get("CPUPerc")}
                           for r in rows(run(["docker", "ps", *(["-a"] if all_ else []), "--format", "json"]).stdout)]}
