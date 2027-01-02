#!/usr/bin/env python3
"""Drive the chat's cards in the real TUI, by key and by mouse.

    cards.py                every case
    cards.py failed         only cases whose name contains this
    cards.py --show         print the last screen of each case
    cards.py --try          use it yourself, in a throwaway home and folder
    LEVIATHAN_BIN=path      try another binary

With --try, type [[cards]] for one card of every builtin, and [[question:ranker]]
for a question of that type; slow_model.py lists the types.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import sessions as s  # noqa: E402
from slow_model import SlowModel  # noqa: E402

s.CASES.clear()
s.TOOLS[:] = ["ask_tool", "exec", "exec_output", "exec_kill", "exec_sessions", "fs_read", "fs_write", "grep", "list",
              "tree", "squeezer", "json", "sleep", "web_fetch", "artifact"]


def mouse(t: s.Tui, x: int, y: int, button: int = 0) -> None:
    for end in "Mm" if button < 64 else "M":
        s.tmux("send-keys", "-t", t.name, "-l", f"\x1b[<{button};{x};{y}{end}")
    time.sleep(.3)


def click(t: s.Tui, card: str, button: int = 0) -> None:
    """Scroll until the card's result is on screen, then click it."""
    for _ in range(40):
        rows = [i + 1 for i, line in enumerate(t.text().splitlines()) if re.search(card, line)]
        if rows:
            return mouse(t, 14, rows[-1], button)
        mouse(t, 14, 10, 64)
    raise AssertionError(f"no card {card}")


def cards(t: s.Tui) -> None:
    t.send("[[cards]]")
    t.wait("that was all", 15)
    time.sleep(.4)


@s.case
def click_does_what_the_card_is_for(t: s.Tui) -> None:
    cards(t)
    for card, want in [(r"✓ +exec +#c15", "running"), (r"✗ +exec +#c13", "Run it again"), (r"✓ +artifact +#c12", "Artifacts"),
                       (r"✓ +squeezer", "→ app.py"), (r"✓ +tree", "→ app.py"), (r"✓ +grep", "→"),
                       (r"✗ +fs_read +#c4", "not found"), (r"✓ +fs_read +#c3", "def main"), (r"✓ +fs_write +#c2", "4 -")]:
        click(t, card)
        t.wait(lambda text: want in text and "Ask player" not in text or want == "Run it again" and want in text, 3)
        t.keys("Escape")
        t.wait("Ask player", 3)


@s.case
def failed_command_runs_again(t: s.Tui) -> None:
    cards(t)
    click(t, r"✗ +exec +#c13")
    t.keys("r")
    t.wait(lambda text: re.search(r"▎ +! ", text) and text.count("bad indent") > 1, 5)
    click(t, r"✗ +exec +#c13", 2)
    t.keys("c")
    t.wait("!echo building", 3)


@s.case
def keys_follow_an_error_to_its_line(t: s.Tui) -> None:
    cards(t)
    click(t, r"✗ +exec +#c13", 2)
    t.keys("o", "Enter")
    t.wait(lambda text: "import os" in text and "4 " in text, 3)
    t.keys("Escape")
    t.wait("bad indent", 3)


@s.case
def sheet_names_the_card(t: s.Tui) -> None:
    cards(t)
    click(t, r"✓ +fs_read +#c3", 2)
    t.keys("Escape", "?")
    text = t.wait("Open the file", 3)
    s.check("Pick several" in text, "the block keys are missing")
    t.keys("Escape", "Space")
    t.wait("1 block picked", 2)


@s.case
def a_turn_keeps_to_itself(t: s.Tui) -> None:
    """Models number their calls from 1 every turn; the last turn's must not come back."""
    for kind in ("confirm", "choice"):
        t.send(f"[[question:{kind}]]")
        t.wait(f"A {kind} question", 5)
        t.keys("y" if kind == "confirm" else "Enter")
        t.wait(lambda text: "Ask player" in text and "ready" not in text and "running" not in text, 5)
        time.sleep(.5)
    said = t.file("[[question:confirm]]")
    s.check(said.count("that was all") == 2, "an answer is missing or doubled")
    s.check(t.text().count("that was all") == 2, "the chat repeats an answer")


@s.case
def a_secret_stays_here(t: s.Tui) -> None:
    """Typed once, used by a command and by running it again, and found in no file."""
    t.send("[[login]]")
    t.wait("Your token", 5)
    t.send("s3cr3t'$x")
    t.wait("logged in", 6)
    time.sleep(.5)
    text = t.text()
    s.check("sent {{secret:token}}" in text and "s3cr3t" not in text, "the card shows the value, or not the handle")
    s.check(re.search(r"│ +9$", text, re.M), "the command didn't get all 9 characters")
    click(t, r"✗ +exec")
    t.keys("r")
    t.wait(lambda text: re.search(r"▎ +!\s", text) and text.count("sent {{secret:token}}") > 2, 5)
    s.check("s3cr3t" not in t.text(), "running it again shows the value")
    time.sleep(.5)
    hits = [p.name for p in t.dir.rglob("*") if p.is_file() and b"s3cr3t" in p.read_bytes()]
    s.check(not hits, f"the value is in {hits}")
    t.keys("C-c", "C-c")
    time.sleep(1)
    t.start()
    t.page("s", "Sessions")
    t.pick("[[login]]")
    t.wait("logged in", 4)
    s.check("s3cr3t" not in t.text(), "a resumed session shows it")
    click(t, r"✗ +exec")
    t.keys("r")
    t.wait("is gone", 3)


@s.case
def try_it_opens(t: s.Tui) -> None:
    """`make play-cards ONLY=--try`, for a person to use."""
    s.tmux("kill-session", "-t", t.name)
    s.tmux("new-session", "-d", "-s", t.name, "-x", "100", "-y", "30", f"{sys.executable} {Path(__file__).resolve()} --try")
    t.wait("Ask player", 8)
    t.keys("C-c", "C-c")
    time.sleep(.5)


@s.case
def cards_act_in_every_view(t: s.Tui) -> None:
    """Outline and Inspector list the same cards: a click and Enter do the same there."""
    cards(t)
    for view in ("Outline", "Inspector"):
        t.keys("C-o")
        t.wait(f"{view} view", 3)
        for line, want in ((r"fs_read.*app\.py", "def main"), (r"✗ +exec", "Run it again")):
            for _ in range(20):
                rows = [i + 1 for i, text in enumerate(t.text().splitlines()) if re.search(line, text[:60])]
                if rows:
                    break
                mouse(t, 14, 6, 64)
            mouse(t, 14, rows[0])
            t.wait(want, 3)
            t.keys("Escape")
            t.wait("Ask player", 3)
            t.keys("Enter")
            t.wait(want, 3)
            t.keys("Escape")
            t.wait("Ask player", 3)
            t.keys("G")


@s.case
def cards_stay_with_their_session(t: s.Tui) -> None:
    """An open menu waits in its session, and a card acts in that session's directory."""
    other = t.dir / "elsewhere"
    other.mkdir()
    cards(t)
    click(t, r"✗ +exec +#c13")
    t.wait("Run it again", 3)
    t.keys("M-9", "Escape")
    t.send("/new")
    t.wait("new session", 4)
    t.send(f"/cwd {other}")
    time.sleep(.4)
    t.send("second [[tool:pwd; exit 3]]")
    t.wait("tool said", 6)
    time.sleep(.4)
    click(t, r"✗ +exec")
    t.wait("Run it again", 3)
    t.keys("M-1")
    t.wait(lambda text: "Run it again" not in text and "second" not in text, 3)
    click(t, r"✓ +fs_read +#c3")
    t.wait("def main", 3)
    t.keys("M-2")
    text = t.wait("Run it again", 3)
    s.check("def main" not in text, "the other session's page is in front")
    t.keys("r")
    t.wait(lambda text: re.search(r"▎ +!\s", text) and text.count("/elsewhere") > 1, 5)
    t.keys("M-1")
    t.wait("def main", 3)
    t.keys("Escape")
    s.check("elsewhere" not in t.file("[[cards]]"), "the other session ran it")


@s.case
def every_question_type(t: s.Tui) -> None:
    for kind in ("choice", "multi_choice", "ranker", "confirm", "type_confirm", "text", "textarea", "number", "kv", "secret"):
        t.send(f"[[question:{kind}]]")
        t.wait(f"A {kind} question", 5)
        t.keys("?")
        t.wait("the agent is told", 2)
        t.keys("Escape", "Escape", "Escape")
        t.wait("Ask player", 5)
        time.sleep(.4)


@s.case
def typing_on_a_card_is_a_message(t: s.Tui) -> None:
    """With a card selected, a letter that has no job on it starts a message."""
    cards(t)
    for word in ("ok then", "explain this", "Please fix it"):
        t.keys("Escape")
        t.send(word)
        t.wait(lambda text, w=word: "that was all" in text.partition(w)[2], 5)
        time.sleep(.5)
        s.check(f"\n{word}\n" in t.file("[[cards]]"), f"{word!r} didn't arrive whole")


@s.case
def answer_by_mouse(t: s.Tui) -> None:
    t.send("[[question:choice]]")
    t.wait("Production", 5)
    row = next(i + 1 for i, line in enumerate(t.text().splitlines()) if "Production" in line)
    mouse(t, 14, row)
    mouse(t, 14, row)
    t.wait("→  Production", 5)


def try_it() -> int:
    model = SlowModel()
    threading.Thread(target=model.serve_forever, daemon=True).start()
    s.Tui.start = lambda self, *args: None
    t = s.Tui("try", model)
    env = {k: str(v) for k, v in t.env.items()} | {"TERM": os.environ.get("TERM", "xterm-256color"), "COLORTERM": "truecolor"}
    for k in ("EDITOR", "VISUAL", "DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "LD_LIBRARY_PATH"):
        if k in os.environ:
            env[k] = os.environ[k]
    try:
        return subprocess.run([str(s.BIN), "-m", str(t.dir / "manifests/agents/player/agent.yml")], env=env, cwd=t.dir / "ws").returncode
    finally:
        shutil.rmtree(t.dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(try_it() if "--try" in sys.argv else s.main())
