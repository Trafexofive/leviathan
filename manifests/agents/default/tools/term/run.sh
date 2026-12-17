#!/usr/bin/env bash
# term — shared tmux terminals (docs/TERMINAL.md step A).
# Params JSON on stdin. Sessions: leviathan-term-<name> (sanitized).
set -euo pipefail
PARAMS=$(cat || true)
export PARAMS
python3 - <<'PYEOF'
import json, os, re, subprocess, sys

raw = os.environ.get("PARAMS", "")
try:
    d = json.loads(raw or "{}")
except Exception:
    d = {}

def emit(success, output="", error=None, **kw):
    body = {"success": success, "output": output, "error": error}
    body.update(kw)
    print(json.dumps(body, ensure_ascii=False))
    sys.exit(0)

def tmux(*args):
    return subprocess.run(["tmux", *args], capture_output=True, text=True, timeout=20)

action = str(d.get("action", "")).strip()
name = re.sub(r"[^A-Za-z0-9_.-]", "-", str(d.get("name", "")).strip()).strip("-.")
sess = f"leviathan-term-{name}" if name else ""

if action == "list":
    r = tmux("list-sessions", "-F", "#{session_name}\t#{session_windows}\t#{session_created}")
    if r.returncode != 0:
        emit(True, "(no tmux server / no sessions)")
    lines = [ln for ln in r.stdout.splitlines() if ln.startswith("leviathan-term-")]
    emit(True, "\n".join(lines) if lines else "(no leviathan-term sessions)")

if not name or name.count("-") == 0 and action != "create":
    if not name:
        emit(False, error="name required for create/send/capture/kill")
if not sess:
    emit(False, error="name required")

def exists():
    return tmux("has-session", "-t", sess).returncode == 0

if action == "create":
    if exists():
        emit(False, error=f"session exists: {sess} (kill it first or reuse)")
    args = ["new-session", "-d", "-s", sess]
    cwd = str(d.get("cwd", "")).strip()
    if cwd:
        args += ["-c", cwd]
    cmd = str(d.get("command", "")).strip()
    if cmd:
        args += [cmd]
    r = tmux(*args)
    if r.returncode != 0:
        emit(False, error=f"tmux new-session failed: {r.stderr.strip()}")
    out = f"created {sess}" + (f" running: {cmd}" if cmd else "")
    out += "\noperator attach: tmux attach -t " + sess
    emit(True, out, session=sess)

elif action == "send":
    if not exists():
        emit(False, error=f"no such session: {sess}")
    text = str(d.get("text", ""))
    _keys0 = d.get("keys") or []
    if not text and not _keys0 and not d.get("enter", True):
        emit(False, error="text required for send")
    args = ["send-keys", "-t", sess, "-l", text] if text else ["send-keys", "-t", sess]
    if text:
        r = tmux(*args)
        if r.returncode != 0:
            emit(False, error=f"send-keys failed: {r.stderr.strip()}")
    if d.get("enter", True):
        r = tmux("send-keys", "-t", sess, "Enter")
        if r.returncode != 0:
            emit(False, error=f"send Enter failed: {r.stderr.strip()}")
    keys = d.get("keys") or []
    if isinstance(keys, list):
        for k in keys:
            k = str(k).strip()
            if not k:
                continue
            r = tmux("send-keys", "-t", sess, k)
            if r.returncode != 0:
                emit(False, error=f"send key {k!r} failed: {r.stderr.strip()}")
    emit(True, f"sent to {sess}: {text[:120]!r}", session=sess)

elif action == "capture":
    if not exists():
        emit(False, error=f"no such session: {sess}")
    try:
        lines = int(d.get("lines", 60) or 60)
    except Exception:
        lines = 60
    lines = max(1, min(400, lines))
    r = tmux("capture-pane", "-t", sess, "-p", "-J", "-S", f"-{lines}")
    if r.returncode != 0:
        emit(False, error=f"capture-pane failed: {r.stderr.strip()}")
    _ls = r.stdout.splitlines()
    while _ls and not _ls[-1].strip():
        _ls.pop()
    body = "\n".join(_ls[-lines:])
    emit(True, body, session=sess)

elif action == "kill":
    if not exists():
        emit(False, error=f"no such session: {sess}")
    r = tmux("kill-session", "-t", sess)
    if r.returncode != 0:
        emit(False, error=f"kill-session failed: {r.stderr.strip()}")
    emit(True, f"killed {sess}", session=sess)

else:
    emit(False, error=f"unknown action: {action!r} (create|send|capture|list|kill)")
PYEOF
