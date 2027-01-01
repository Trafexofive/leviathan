#!/usr/bin/env python3
"""A module repository over the manifest roots."""
from __future__ import annotations

import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


HERE = Path(__file__).resolve().parents[3]
FILES = {"command.yml": "command", "tool.yml": "tool", "feed.yml": "feed", "relic.yml": "relic", "agent.yml": "agent", "SKILL.md": "skill"}
START = {
    "tool": ("tool.yml", """kind: Tool
name: {name}
version: "1.0"
summary: "What it gives back, in one line"
implementation:
  runtime: python3
  entrypoint: ./src/main.py
  timeout: 30
input_schema:
  type: object
  required: [path]
  properties:
    path: {{ type: string, description: "What to read." }}
""", "src/main.py", """#!/usr/bin/env python3
import json
import sys

params = json.load(open(sys.argv[1]))
print(json.dumps({{"success": True, "path": params["path"]}}))
"""),
    "feed": ("feed.yml", """kind: Feed
name: {name}
version: "1.0"
summary: "What is true right now, in one line"
runtime: bash
entrypoint: ./poll.sh
interval_secs: 60
""", "poll.sh", """#!/usr/bin/env bash
printf '{{"now": "%s"}}\\n' "$(date -Is)"
"""),
    "workflow": ("{name}.yml", """kind: Workflow
name: {name}
version: "1.0"
summary: "What it does, in one line"
input_schema:
  type: object
  required: [target]
  properties:
    target: {{ type: string }}
steps:
  - id: look
    type: tool
    tool: exec
    params:
      command: "ls -la '${{input.target}}'"
"""),
    "skill": ("SKILL.md", """---
name: {name}
description: When to use this, in one line
---
One rule a line. Only the first 900 characters reach the model.
"""),
    "agent": ("agent.yml", """kind: Agent
name: {name}
version: "1.0"
summary: "What it is for, in one line"
cognitive_engine:
  primary:
    provider: llamacpp
    model: local
context:
  system: ./system.md
runtime:
  max_iterations: 30
import:
  tools:
    - fs_read
""", "system.md", "What you do, and when you are done.\n"),
}
START["relic"] = ("relic.yml", """kind: Relic
name: {name}
version: "1.0"
summary: "What the service is for, in one line"
mode: managed
port: 8899
health_path: /health
compose_file: docker-compose.yml
project_name: leviathan-{name}
endpoints:
  ping:
    method: GET
    path: /health
    description: "Is it up"
""")
START["prompt"] = ("{name}.md", "What to do, in the order to do it.\n")


def top(text: str) -> dict:
    return {m[1]: m[2].strip().strip("\"'") for m in re.finditer(r"^(\w+):[ \t]*(.*)$", text, re.M)}


def modules() -> list[dict]:
    roots = [HERE, *[Path(p) for p in re.split("[:;]", os.environ.get("LEVIATHAN_MANIFEST_DIRS", "")) if p]]
    rows = []
    for root in roots:
        for at, dirs, names in os.walk(root):
            dirs[:] = sorted(d for d in dirs if d not in ("_shared", "_session", "__pycache__", "archive", "versions", "src", "build", "bench"))
            for n in sorted(names):
                f = Path(at) / n
                kind = FILES.get(n) or ("workflow" if f.parent.name == "workflows" and f.suffix == ".yml" else "prompt" if f.parent.name == "prompts" and f.suffix == ".md" and n != "README.md" else None)
                if kind:
                    t = top(f.read_text(errors="replace"))
                    name = t.get("name") or (f.parent.name if n in FILES else f.stem)
                    about = t.get("summary") or t.get("description") or ""
                    if about in ("", ">", "|") and kind in ("prompt", "skill"):
                        about = next((l.strip("# ") for l in f.read_text(errors="replace").splitlines() if l.strip() and not l.startswith(("---", "name:", "description:"))), "")
                    rows.append({"kind": kind, "name": name, "summary": about[:160], "path": str(f)})
    return rows


def imports(text: str) -> dict[str, list[str]]:
    out: dict[str, list[str]] = {}
    block = re.search(r"^import:[ \t]*\n((?:[ \t]+.*\n|[ \t]*\n|#.*\n)*)", text + "\n", re.M)
    key = ""
    for line in (block[1] if block else "").splitlines():
        line = re.sub(r"(^|\s)#.*$", "", line)
        if m := re.match(r"^\s+(\w+):\s*(\[(.*)\])?\s*$", line):
            key = m[1]
            out[key] = [v.strip().strip("\"'") for v in (m[3] or "").split(",") if v.strip()]
        elif key and (m := re.match(r"^\s+- (.+)$", line)):
            use = re.match(r"\{?\s*use:\s*([^,}\s]+)", m[1])  # a feed with its setup
            out[key].append((use[1] if use else m[1]).strip().strip("\"'"))
    return out


def check(f: Path, known: list[dict]) -> list[str]:
    text = f.read_text(errors="replace")
    t, bad = top(text), []
    kind = FILES.get(f.name) or t.get("kind", "").lower()
    if kind in ("skill", "prompt", ""):
        body = text.split("\n---", 1)[-1].partition("\n")[2] if text.startswith("---") else text
        if kind == "skill" and len(body.strip()) > 900:
            bad.append(f"skill body is {len(body.strip())} characters; the model gets the first 900")
        return bad
    if t.get("kind", "").lower() != kind:
        bad.append(f"kind is {t.get('kind') or 'missing'}, the file name says {kind}")
    if not t.get("name"):
        bad.append("no name")
    if "\t" in re.sub(r"[^\n\t].*", "", text):
        bad.append("tabs in the indentation; the parser counts spaces")
    for n, line in enumerate(text.splitlines(), 1):
        if re.search(r":\s+[|>][-+0-9]+\s*$", line):
            bad.append(f"line {n}: block scalar with an indicator ({line.strip()[-2:]})")
        if re.search(r"[&*]\w+\s*$", line.split("#")[0]) and re.search(r":\s+[&*]\w+\s*$", line.split("#")[0]):
            bad.append(f"line {n}: anchors and aliases are not supported")
    if m := re.search(r"^\s*entrypoint:\s*(\S+)", text, re.M):
        entry = f.parent / m[1].strip("\"'")
        if not entry.exists() and not re.search(r"^\s*build:", text, re.M):
            bad.append(f"entrypoint {m[1]} does not exist")
    kinds = {"tools": "tool", "feeds": "feed", "relics": "relic", "workflows": "workflow", "agents": "agent", "skills": "skill"}
    for key, names in imports(text).items():
        if key == "files":
            for n in names:
                p = f.parent / n
                if not p.is_file():
                    bad.append(f"import.files: {n} does not exist")
                elif p.stat().st_size > 1200:
                    bad.append(f"import.files: {n} is {p.stat().st_size} bytes; the model gets the first 1200")
        for n in names if key in kinds else []:
            bare = n.removeprefix("builtin/")
            path = n.endswith((".yml", ".md")) or n.startswith((".", "/"))
            if path and not (f.parent / n).exists() or not path and not any(k["kind"] == kinds[key] and k["name"].replace("-", "_") == bare.replace("-", "_") for k in known):
                bad.append(f"import.{key}: {n} resolves to nothing")
    return bad


@tool
def main(op: str = "search", query: str = "", kind: str = "", name: str = "", path: str = "", limit: int = 40):
    if op == "new":
        if kind not in START or not re.fullmatch(r"[a-z][a-z0-9_-]*", name):
            raise Fail(f"new needs a kind ({', '.join(START)}) and a name in lower case")
        base = Path(path or ".") / ("" if kind in ("workflow", "prompt") else name)
        parts = START[kind]
        made = []
        for rel, body in zip(parts[::2], parts[1::2]):
            f = base / rel.format(name=name)
            if f.exists():
                raise Fail(f"{f} is already there")
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(body.format(name=name))
            made.append(str(f))
        return {"created": made}
    every = modules()
    if op == "check":
        where = Path(path or HERE)
        files = [where] if where.is_file() else [Path(m["path"]) for m in every if Path(m["path"]).is_relative_to(where.resolve())] or sorted(p for n in FILES for p in where.rglob(n))
        found = [{"file": str(f), "problems": p} for f in files if (p := check(f, every))]
        return {"checked": len(files), "with_problems": len(found), "found": found[:limit]}
    hits = [m for m in every if (not kind or m["kind"] == kind) and (not name or m["name"] == name) and all(w in f"{m['name']} {m['summary']}".lower().replace("_", " ") for w in query.lower().replace("_", " ").split())]
    if op == "show":
        if not name or not hits:
            raise Fail(f"no {kind or 'module'} called {name or '(name is empty)'}")
        return {"module": hits[0], "text": Path(hits[0]["path"]).read_text()[:16000], "others": [h["path"] for h in hits[1:]]}
    counts: dict[str, int] = {}
    for h in hits:
        counts[h["kind"]] = counts.get(h["kind"], 0) + 1
    return {"modules": hits[:limit], "counts": counts}
