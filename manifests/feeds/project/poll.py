#!/usr/bin/env python3
"""What kind of project this is, from file names and the Makefile."""
import json
import os
import re
from collections import Counter

LANG = {".c": "C", ".h": "C/C++", ".cpp": "C++", ".cc": "C++", ".hpp": "C++", ".py": "Python", ".sh": "Bash", ".go": "Go", ".rs": "Rust", ".ts": "TypeScript", ".js": "JavaScript", ".lua": "Lua", ".kt": "Kotlin", ".java": "Java", ".sql": "SQL"}
SKIP = {".git", "node_modules", "build", "target", "dist", "vendor", ".venv", "venv", "__pycache__"}
sizes, seen = Counter(), 0
for at, dirs, names in os.walk("."):
    dirs[:] = [d for d in dirs if d not in SKIP and not d.startswith(".")]
    for n in names:
        seen += 1
        lang = LANG.get(os.path.splitext(n)[1])
        if lang:
            try:
                sizes[lang] += os.path.getsize(os.path.join(at, n))
            except OSError:
                pass
    if seen > 20000:
        break
total = sum(sizes.values()) or 1
builds = [name for f, name in {"Makefile": "make", "CMakeLists.txt": "cmake", "meson.build": "meson", "Cargo.toml": "cargo", "go.mod": "go", "package.json": "npm", "pyproject.toml": "pyproject", "docker-compose.yml": "compose", "compose.yml": "compose", "Dockerfile": "docker"}.items() if os.path.exists(f)]
out = {"languages": ", ".join(f"{k} {100 * v // total}%" for k, v in sizes.most_common(5)) or "no source files", "build": ", ".join(dict.fromkeys(builds)) or "none found"}
if os.path.exists("Makefile"):
    targets = re.findall(r"^([a-zA-Z][\w-]*)\s*:(?!=)", open("Makefile", errors="replace").read(), re.M)
    out["make_targets"] = ", ".join(list(dict.fromkeys(targets))[:25])
docs = [f for f in ("AGENTS.md", "CLAUDE.md", "README.md", "CONTRIBUTING.md", "TODO.md") if os.path.exists(f)]
if docs:
    out["read_first"] = ", ".join(docs)
print(json.dumps(out))
