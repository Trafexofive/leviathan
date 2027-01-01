#!/usr/bin/env python3
"""Keys and passwords about to leave, or already in the history. Values stay masked."""
from __future__ import annotations

import math
import re
import subprocess
from collections import Counter
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402

RULES = {k: re.compile(v) for k, v in {
    "private key": r"-----BEGIN (?:[A-Z]+ )?PRIVATE KEY-----", "AWS key id": r"\b(?:AKIA|ASIA)[A-Z0-9]{16}\b", "GitHub token": r"\b(?:gh[pousr]_[A-Za-z0-9]{36,}|github_pat_\w{60,})\b",
    "GitLab token": r"\bglpat-[\w-]{20,}", "Anthropic key": r"\bsk-ant-[\w-]{20,}", "OpenAI key": r"\bsk-(?:proj-|svcacct-)?[A-Za-z0-9_-]{32,}\b", "OpenRouter key": r"\bsk-or-v1-[a-f0-9]{40,}",
    "Groq key": r"\bgsk_[A-Za-z0-9]{40,}\b", "NVIDIA key": r"\bnvapi-[\w-]{40,}", "Google key": r"\bAIza[\w-]{35}\b", "Hugging Face token": r"\bhf_[A-Za-z0-9]{30,}\b", "Slack token": r"\bxox[abprs]-[\w-]{10,}",
    "Slack webhook": r"https://hooks\.slack\.com/services/[\w/]+", "Discord webhook": r"https://discord(?:app)?\.com/api/webhooks/\d+/[\w-]+", "Telegram bot token": r"\b\d{8,10}:AA[\w-]{33}\b", "Stripe key": r"\b[sr]k_live_[A-Za-z0-9]{20,}",
    "npm token": r"\bnpm_[A-Za-z0-9]{36}\b", "PyPI token": r"\bpypi-AgE[\w-]{50,}", "Apify token": r"\bapify_api_[A-Za-z0-9]{30,}", "Cloudflare token": r"(?i)cloudflare\S{0,20}['\"=: ]+[\w-]{40}\b", "JWT": r"\beyJ[\w-]{10,}\.eyJ[\w-]{10,}\.[\w-]{10,}",
    "password in a URL": r"\b[a-z][a-z0-9+]*://[^\s:/@'\"]+:([^\s@'\"${}<]{6,})@[\w.-]+",
}.items()}
ASSIGNED = re.compile(r"""(?i)\b[\w.-]*(?:secret|token|passw(?:or)?d|api[_-]?key|private[_-]?key|credential)[\w-]*["']?\s*[:=]\s*["']?([^\s"'#,;]{12,})""")
NOT_ONE = re.compile(r"(?i)example|placeholder|change.?me|your[_-]|xxxx|dummy|redacted|^\$|\$\{|\{\{|^<|getenv|environ|process\.env|[(){}\[\]]|^(?:true|false|none|null)$|^[a-z_.-]+$|^/|^\*+$|(.)\1{7}")


def entropy(s: str) -> float:
    return -sum(n / len(s) * math.log2(n / len(s)) for n in Counter(s).values())


def mask(s: str) -> str:
    return f"{s[:4]}…{s[-2:]} ({len(s)} characters)"


def look(text: str):
    if len(text) > 5000:
        text = text[:5000]
    hit = False
    for kind, rule in RULES.items():
        for m in rule.finditer(text):
            value = m[m.lastindex or 0]
            if not NOT_ONE.search(value) or kind == "private key":
                hit = True
                yield kind, value
    if not hit and (m := ASSIGNED.search(text)) and not NOT_ONE.search(m[1]) and entropy(m[1]) > 3.3 and re.search(r"\d", m[1]):
        yield "assigned secret", m[1]


@tool
def main(scope: str = "changes", path: str = ".", max_commits: int = 2000, limit: int = 60):
    git = ["git", "-c", "core.quotePath=false", "-C", path]
    plain = ["--no-color", "--no-ext-diff", "-U0", "--no-prefix"]
    ways = {"staged": [*git, "diff", "--cached", *plain], "changes": [*git, "diff", "HEAD", *plain], "history": [*git, "log", "--all", f"-{max_commits}", "-p", "--format=commit %h %an %cs", *plain]}
    found: dict[tuple, dict] = {}

    def note(kind, value, file, line, commit=""):
        row = found.setdefault((kind, value), {"kind": kind, "value": mask(value), "file": file, "line": line, "times": 0, **({"commit": commit} if commit else {})})
        row["times"] += 1
        if commit:
            row["commit"] = commit  # the log runs backwards: the last one seen brought it in
            row["file"], row["line"] = file, line

    looked = 0
    if scope in ways:
        p = subprocess.Popen(ways[scope], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
        file, line, commit = "", 0, ""
        for raw in p.stdout:
            if raw.startswith("commit "):
                commit = raw[7:].strip()
            elif raw.startswith("+++ "):
                file = raw[4:].strip()
            elif raw.startswith("@@"):
                line = int(re.search(r"\+(\d+)", raw)[1]) - 1
            elif raw.startswith("+"):
                line += 1
                looked += 1
                for kind, value in look(raw[1:]):
                    note(kind, value, file, line, commit)
        if p.wait():
            raise Fail(p.stderr.read().strip()[-500:] or "git failed")
    if scope in ("files", "changes"):
        args = ["--others", "--exclude-standard"] + (["--cached"] if scope == "files" else [])
        for f in filter(None, run([*git, "ls-files", "-z", *args]).stdout.split("\0")):
            at = Path(path, f)
            if at.is_file() and at.stat().st_size < 2_000_000 and b"\0" not in (data := at.read_bytes())[:4096]:
                for n, l in enumerate(data.decode(errors="replace").splitlines(), 1):
                    looked += 1
                    for kind, value in look(l):
                        note(kind, value, f, n)
    elif scope not in ways:
        raise Fail(f"no scope {scope}; known: staged, changes, files, history")
    rows = sorted(found.values(), key=lambda r: (r["kind"] == "assigned secret", r["file"]))
    return {"scope": scope, "lines_looked_at": looked, "clean": not rows, "count": len(rows), "found": rows[:limit], **({"next": "revoke the key first: taking it out of the history does not unpublish it"} if rows and scope == "history" else {})}
