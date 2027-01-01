#!/usr/bin/env python3
"""A terminal the agent can look at: tmux on a socket of its own."""
from __future__ import annotations

import os
import re
import time
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402

SOCKET = f"leviathan-{os.getuid()}"


def tmux(*a: str, ok=(0,)):
    return run(["tmux", "-L", SOCKET, "-f", "/dev/null", *a], ok=ok)


def screen(name: str, styles: bool, history: int) -> dict:
    here = tmux("display", "-p", "-t", name, "#{cursor_y} #{cursor_x} #{pane_width} #{pane_height} #{pane_dead} #{pane_dead_status} #{alternate_on}").stdout.split(" ")
    text = tmux("capture-pane", "-p", "-t", name, *(["-e"] if styles else []), *(["-S", str(-history)] if history else [])).stdout
    dead = here[4] == "1"
    return {"screen": "\n".join(l.rstrip() for l in text.rstrip("\n").split("\n")), "cursor": {"line": int(here[0]) + 1, "column": int(here[1]) + 1},
            "size": f"{here[2]}x{here[3]}", "full_screen_app": here[6].strip() == "1", "running": not dead, **({"ended_with": int(here[5] or 0)} if dead else {})}


def settled(name: str, limit: float, until: str) -> bool:
    """Until the text is there, or until the screen has stopped changing."""
    end, last, since = time.monotonic() + limit, None, time.monotonic()
    want = re.compile(until) if until else None
    while time.monotonic() < end:
        now = tmux("capture-pane", "-p", "-t", name, ok=None).stdout
        if want and want.search(now):
            return True
        if now != last:
            last, since = now, time.monotonic()
        elif not want and time.monotonic() - since > 0.25:
            return True
        time.sleep(0.04)
    return not want


@tool
def main(op: str = "screen", name: str = "main", command: str = "", text: str = "", keys: list = (), wait_for: str = "", cwd: str = "", size: str = "100x30", styles: bool = False, history: int = 0, timeout: int = 10):
    if re.search(r"[^\w-]", name):
        raise Fail("a name is letters, digits, _ and -")
    live = tmux("list-sessions", "-F", "#{session_name}", ok=None).stdout.split()
    if op == "list":
        return {"terminals": live}
    if op == "start":
        if name in live:
            raise Fail(f"{name} is already running; stop it first or pick another name")
        width, _, height = size.partition("x")
        if not (width.isdigit() and height.isdigit()):
            raise Fail("size looks like 100x30")
        # remain-on-exit keeps the last screen of a program that ends
        tmux("new-session", "-d", "-s", name, "-x", width, "-y", height, *(["-c", cwd] if cwd else []), "sleep 0.05; " + (command or "exec bash --norc"), ";", "set", "-t", name, "remain-on-exit", "on", ";", "set", "-s", "default-terminal", "tmux-256color", ";", "set", "-t", name, "status", "off", ";", "resize-window", "-t", name, "-x", width, "-y", height)
    elif name not in live:
        raise Fail(f"no terminal {name}", known=live)
    elif op == "stop":
        tmux("kill-session", "-t", name)
        return {"stopped": name}
    elif op == "send":
        if text:
            tmux("send-keys", "-t", name, "-l", "--", text)
        if keys:
            tmux("send-keys", "-t", name, "--", *[str(k) for k in keys])
        if not text and not keys:
            raise Fail("send needs text or keys, such as [\"Enter\"], [\"C-c\"], [\"Down\", \"Down\"]")
    elif op != "screen":
        raise Fail(f"no op {op}; known: start, send, screen, stop, list")
    there = settled(name, timeout if wait_for else min(timeout, 3), wait_for)
    out = screen(name, styles, history)
    return out if there else {"success": False, "error": f"{wait_for} did not show up in {timeout}s", **out}
