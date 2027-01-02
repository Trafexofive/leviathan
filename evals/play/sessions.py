#!/usr/bin/env python3
"""Drive sessions in the real TUI, in tmux, against a slow scripted model.

Each case gets its own home, so nothing of yours is read or written. What it
checks is what ends up on the screen and in the session files.

    sessions.py                 every case
    sessions.py leave launch    only cases whose name contains one of these
    sessions.py --show          print the last screen of each case
    LEVIATHAN_BIN=path          try another binary

Needs tmux; without it the run says so and is skipped.
"""
from __future__ import annotations

import concurrent.futures as futures
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from slow_model import SlowModel  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
BIN = Path(os.environ.get("LEVIATHAN_BIN", ROOT / "leviathan")).resolve()
SOCKET = f"lev-play-{os.getpid()}"
CASES = []
TOOLS = ["exec", "ask_tool", "fs_write"]


def case(fn):
    CASES.append(fn)
    return fn


def tmux(*args: str) -> str:
    return subprocess.run(["tmux", "-L", SOCKET, *args], capture_output=True, text=True).stdout


class Tui:
    def __init__(self, name: str, model: SlowModel):
        port = model.server_port
        self.name = name
        self.model = model
        self.dir = Path(tempfile.mkdtemp(prefix=f"lev-{name}-"))
        (self.dir / "home").mkdir()
        (self.dir / "ws").mkdir()
        for agent in ("player", "second"):
            d = self.dir / "manifests" / "agents" / agent
            d.mkdir(parents=True)
            harness = os.path.relpath(ROOT / "manifests/harness/local.md", d)
            (d / "agent.yml").write_text(
                f"kind: Agent\nname: {agent}\nversion: \"1.0\"\nsummary: scripted\n"
                "cognitive_engine:\n  primary:\n    provider: llamacpp\n    model: local\n"
                f"context:\n  harness: {harness}\nruntime:\n  max_iterations: 40\n"
                "import:\n  tools: [" + ", ".join(TOOLS) + "]\n")
        self.env = {
            "HOME": self.dir / "home", "PATH": os.environ["PATH"], "LANG": "C.UTF-8", "TERM": "xterm-256color",
            "LLAMACPP_BASE_URL": f"http://127.0.0.1:{port}/v1", "NO_PROXY": "127.0.0.1,localhost",
            "LEVIATHAN_MANIFEST_DIRS": self.dir / "manifests"}
        # A sanitizer build: LEVIATHAN_BIN=./leviathan-tsan TSAN_OPTIONS=log_path=/tmp/tsan
        self.env.update({k: v for k, v in os.environ.items() if k in ("TSAN_OPTIONS", "ASAN_OPTIONS")})
        self.start()

    def start(self, *args: str) -> None:
        tmux("kill-session", "-t", self.name)
        cmd = ["env", "-i", *(f"{k}={v}" for k, v in self.env.items()), str(BIN), "-m",
               str(self.dir / "manifests/agents/player/agent.yml"), *args]
        line = " ".join(f"'{c}'" for c in cmd) + f" 2>>{self.dir}/err; echo EXIT $?; sleep 999"
        tmux("new-session", "-d", "-s", self.name, "-x", "130", "-y", "36", "-c", str(self.dir / "ws"), line)
        self.wait(lambda t: "player" in t or "EXIT" in t, 20)
        time.sleep(.5)

    def text(self) -> str:
        return tmux("capture-pane", "-p", "-t", self.name)

    def keys(self, *keys: str) -> None:
        for k in keys:
            tmux("send-keys", "-t", self.name, k)
            time.sleep(.15)

    def send(self, text: str) -> None:
        tmux("send-keys", "-t", self.name, "-l", text)
        time.sleep(.15)
        self.keys("Enter")

    def wait(self, want, secs: float = 10) -> str:
        end = time.time() + secs
        while time.time() < end:
            t = self.text()
            if want(t) if callable(want) else want in t:
                return t
            time.sleep(.05)
        raise AssertionError(f"never saw {want!r}")

    def page(self, key: str, title: str) -> None:
        """Open a hub page, from the chat or from another page."""
        for _ in range(5):
            if "w Workflows" in self.text():
                break
            self.keys("BSpace")
            time.sleep(.3)
            if "w Workflows" in self.text():
                break
            self.keys("Escape")
            time.sleep(.4)
        self.keys(key)
        self.wait(lambda t: title in t.splitlines()[0] + t.splitlines()[1], 5)
        time.sleep(.2)

    def select(self, start: str) -> None:
        """Move to a session on the Sessions page."""
        self.keys("g")
        for _ in range(12):
            if any("▌" in line and start in line.split("   ")[0] + line for line in self.text().splitlines()[2:]
                   if "▌" in line[:8]):
                return
            self.keys("j")
        raise AssertionError(f"{start!r} isn't in the list")

    def pick(self, start: str) -> None:
        self.select(start)
        self.keys("Enter")
        self.wait(lambda t: "w Workflows" not in t, 4)

    def files(self) -> dict[str, str]:
        """First prompt of each saved session: everything said in it."""
        out = {}
        for p in (self.dir / "home").rglob("sessions/*.json"):
            try:
                rec = json.loads(p.read_text()).get("records") or []
            except ValueError:
                raise AssertionError(f"{p.name} is not valid JSON")
            said = [r.get("content", "") for r in rec]
            out[said[0].removeprefix("User: ") if said else p.stem] = "\n".join(said)
        return out

    def file(self, start: str) -> str:
        for first, said in self.files().items():
            if start in first:
                return said
        raise AssertionError(f"no saved session starts with {start!r}: {list(self.files())}")


def check(ok: bool, what: str) -> None:
    if not ok:
        raise AssertionError(what)


@case
def leave_before_the_first_word(t: Tui) -> None:
    """Send, leave before the model says anything, work in another session."""
    t.send("older chat")
    t.wait("quick answer")
    t.page("s", "Sessions")
    t.keys("n")
    time.sleep(.5)
    t.send("slow one [[think:5 tea]]")
    time.sleep(.5)
    t.page("s", "Sessions")
    t.wait("1 live", 2)
    t.pick("older chat")
    t.wait("quick answer", 3)
    t.send("older again")
    time.sleep(1)
    t.page("s", "Sessions")
    t.wait("1 done", 10)
    t.pick("slow one")
    t.wait("thought about tea", 5)
    time.sleep(.6)
    check("thought about tea" in t.file("slow one"), "the answer is not in the session that asked")
    check(t.file("older chat").count("quick answer") == 2, "the older session lost an answer")
    check("tea" not in t.file("older chat"), "the answer landed in the other session")
    check("older" not in t.file("slow one"), "the other session's text is in this file")


@case
def three_at_once(t: Tui) -> None:
    """Three turns with tools run side by side; each screen shows all of its own."""
    for tag in "abc":
        t.send(f"job {tag} [[loop:9 sleep .6; echo {tag}-%i]]")
        t.wait(f"{tag}-0", 6)
        if tag != "c":
            t.send("/new")
            t.wait("new session", 4)
    t.page("s", "Sessions")
    t.wait("3 live", 3)
    t.wait("2 done", 12)
    for n, tag in enumerate("abc", 1):
        t.keys(f"M-{n}")
        t.wait(f"{tag}-5", 3)
        t.wait("loop finished after 9", 8)
        said = t.file(f"job {tag}")
        for i in range(9):
            check(f"{tag}-{i}" in said, f"{tag}-{i} is missing from its file")
        for other in "abc".replace(tag, ""):
            check(f"{other}-0" not in said and f"{other}-0" not in t.text(), f"{other} leaked into {tag}")


@case
def a_question_waits(t: Tui) -> None:
    """A session asks while you are elsewhere: it says so and keeps the card."""
    t.send("needs you [[ask:Deploy now after 2]]")
    t.send("/new")
    t.wait("new session", 4)
    t.send("busy elsewhere")
    t.wait("quick answer", 5)
    check("Deploy now" not in t.text(), "the card opened over the wrong session")
    t.page("s", "Sessions")
    t.wait("1 asks", 5)
    t.keys("M-0")
    t.wait("Deploy now", 3)
    t.keys("Enter")
    time.sleep(.3)
    if "you picked" not in t.text():
        t.keys("Enter")
    t.wait("you picked", 5)
    time.sleep(.6)
    check("alpha" in t.file("needs you"), "the answer didn't reach the session that asked")
    check("Deploy" not in t.file("busy elsewhere"), "the question is in the other file")


@case
def each_keeps_its_directory(t: Tui) -> None:
    """/cwd in one session doesn't move a turn that runs in another."""
    other = t.dir / "elsewhere"
    other.mkdir()
    t.send("stay [[loop:6 sleep .5; pwd]]")
    t.wait("/ws", 5)
    t.send("/new")
    t.wait("new session", 4)
    t.send(f"/cwd {other}")
    time.sleep(.4)
    t.send("go [[tool:pwd]]")
    t.wait("tool said", 6)
    check("/elsewhere" in t.file("go "), "the new directory wasn't used")
    t.keys("M-1")
    t.wait("loop finished after 6", 8)
    time.sleep(.5)
    check("/elsewhere" not in t.file("stay "), "the running turn was moved")
    t.send("still here [[tool:pwd]]")
    t.wait("tool said", 6)
    time.sleep(.5)
    check("/elsewhere" not in t.file("stay "), "coming back didn't bring its directory back")


@case
def stop_one_or_all(t: Tui) -> None:
    """x stops the selected session, wherever you are; the palette stops all."""
    for tag in "ab":
        t.send(f"run {tag} [[slow:120 {tag}]]")
        t.wait(f"{tag}2 ", 5)
        if tag == "a":
            t.send("/new")
            t.wait("new session", 4)
    t.page("s", "Sessions")
    t.wait("2 live", 2)
    t.select("run a")
    t.keys("d", "d")
    t.wait("not deleted", 2)
    t.keys("x")
    t.wait("1 live   1 open", 6)
    t.keys("C-p")
    time.sleep(.5)
    t.send("stop every")
    t.wait("2 open", 6)
    t.select("run a")
    t.keys("d", "d")
    t.wait("deleted", 2)
    time.sleep(1)
    check(len(t.files()) == 1 and "run b" in next(iter(t.files())), "the wrong session was deleted, or it came back")


@case
def quit_asks_once(t: Tui) -> None:
    """q with a turn running elsewhere says so; the second q saves and leaves."""
    t.send("behind [[slow:200 w]]")
    t.wait("w2 ", 5)
    t.page("s", "Sessions")
    t.keys("n")
    time.sleep(.5)
    t.send("front one")
    t.wait("quick answer", 5)
    t.page("o", "")
    t.keys("q")
    t.wait("Quit again", 2)
    time.sleep(.5)
    check("EXIT" not in t.text(), "it quit at once")
    t.keys("q")
    t.wait("EXIT 0", 6)
    check("quick answer" in t.file("front one"), "the one in front wasn't saved")
    t.start()
    t.page("s", "Sessions")
    t.pick("behind")
    t.wait("w2 ", 4)


@case
def killed_hard(t: Tui) -> None:
    """kill -9 with two turns running: both are there again, and go on."""
    for tag in "ab":
        t.send(f"lost {tag} [[loop:30 sleep .5; echo {tag}-%i]]")
        t.wait(f"{tag}-1", 6)
        if tag == "a":
            t.send("/new")
            t.wait("new session", 4)
    time.sleep(3)
    subprocess.run(["pkill", "-9", "-f", str(t.dir / "manifests/agents/player/agent.yml")], check=False)
    t.start()
    t.page("s", "Sessions")
    t.wait("2 sessions", 3)
    for tag, other in ("ab", "ba"):
        t.pick(f"lost {tag}")
        t.wait(f"{tag}-1", 4)
        check(f"{other}-1" not in t.text(), "the two are mixed up")
        check(f"{tag}-1" in t.file(f"lost {tag}"), "the agent forgot the steps it took")
        t.send(f"more {tag} [[quick]]")
        t.wait("quick answer", 6)
        t.page("s", "Sessions")


@case
def terminal_closed(t: Tui) -> None:
    """Closing the window saves both sessions to the last word."""
    t.send("window a [[slow:200 a]]")
    t.wait("a2 ", 5)
    t.send("/new")
    t.wait("new session", 4)
    t.send("window b")
    t.wait("quick answer", 5)
    tmux("kill-session", "-t", t.name)
    gone = time.time() + 8
    while time.time() < gone and subprocess.run(["pgrep", "-f", str(t.dir / "manifests/agents")],
                                                capture_output=True).returncode == 0:
        time.sleep(.1)
    check(time.time() < gone, "it is still running")
    check("quick answer" in t.file("window b"), "the one in front wasn't saved")
    t.start()
    t.page("s", "Sessions")
    t.pick("window a")
    t.wait("a5", 4)


@case
def more_than_fit(t: Tui) -> None:
    """Past eight open sessions the oldest idle one is closed, not lost."""
    for i in range(10):
        t.send(f"number {i} here")
        t.wait(lambda s: f"number {i}" in s and "quick answer" in s, 6)
        t.send("/new")
        t.wait(lambda s: f"number {i}" not in s, 4)
    time.sleep(.6)
    t.page("s", "Sessions")
    t.wait("7 open", 3)
    check(len(t.files()) == 10, f"{len(t.files())} of 10 were saved")
    for first, said in t.files().items():
        check(said.count("number") == 1, f"{first} holds another session's text")
    t.pick("number 0")
    t.wait("number 0", 3)


@case
def x_stops_and_keeps(t: Tui) -> None:
    """x ends the turn and never the session. Only d d deletes."""
    t.send("keep me [[slow:80 w]]")
    t.wait("w3 ")
    t.page("s", "Sessions")
    t.keys("d", "d")
    t.wait("not deleted", 2)
    t.keys("x")
    t.wait("1 open", 8)
    t.keys("x")
    t.wait("isn't running", 2)
    t.keys("X", "K")
    time.sleep(.5)
    check("keep me" in t.file("keep me"), "x removed the session")
    t.keys("d", "d")
    t.wait("deleted", 2)
    t.wait("0 sessions", 8)
    time.sleep(.5)
    check(not t.files(), "the file is still there after d d")


@case
def launch_another_agent(t: Tui) -> None:
    """Another agent from Manifests gets its own session."""
    t.send("first agent here")
    t.wait("quick answer")
    time.sleep(.5)
    t.page("m", "Manifests")
    t.keys("/")
    t.send("second")
    time.sleep(.3)
    t.keys("Enter")
    t.wait(lambda s: "second" in s and "w Workflows" not in s, 8)
    time.sleep(.5)
    t.send("second agent here")
    t.wait("quick answer")
    time.sleep(.8)
    check("second agent" not in t.file("first agent here"), "the new agent wrote into the old session")
    check("first agent" not in t.file("second agent here"), "the new agent's session holds the old text")


@case
def launch_during_a_turn(t: Tui) -> None:
    """Enter on another agent during a turn opens it and lets the turn go on."""
    t.send("busy here [[think:4 tea]]")
    time.sleep(.5)
    t.page("m", "Manifests")
    t.keys("/")
    t.send("second")
    time.sleep(.3)
    t.keys("Enter")
    t.wait(lambda s: "second" in s and "w Workflows" not in s, 5)
    t.send("meanwhile")
    t.wait("quick answer", 5)
    t.keys("M-1")
    t.wait("thought about tea", 6)
    time.sleep(.5)
    check("thought about tea" in t.file("busy here"), "the turn did not finish in its own session")
    check("meanwhile" not in t.file("busy here"), "the other agent wrote into it")


@case
def a_manifest_reaches_every_session(t: Tui) -> None:
    """Edit one agent's files while two sessions of it run and a third is idle."""
    m = t.dir / "manifests"
    agent = m / "agents/player/agent.yml"
    jobs = {"first": "16 sleep .5; echo 1", "second": "17 sleep .5; echo 2"}
    for name, job in jobs.items():
        t.send(f"{name} [[loop:{job}]]")
        t.wait("step" if name == "first" else "second", 5)
        t.send("/new")
        t.wait("new session", 4)

    t.send("third [[quick:hello]]")  # one without a message is not in the list
    t.wait("quick answer", 5)

    def reached(*words: str, without: str = "\0") -> None:
        end = time.time() + 5
        while time.time() < end:
            last = [t.model.last.get(job, "") for job in jobs.values()]
            if all(w in text for text in last for w in words) and not any(without in text for text in last):
                return
            time.sleep(.05)
        raise AssertionError(f"{words} did not reach both running sessions")

    # A prompt, a tool and a workflow that none of them started with.
    (m / "agents/player/system.md").write_text("You are MARK-ONE.\n")
    (m / "tools/greet").mkdir(parents=True)
    (m / "tools/greet/greet.sh").write_text("echo hello\n")
    tool = "kind: Tool\nname: greet\ndescription: says HELLO-ONE\nimplementation:\n  runtime: bash\n  entrypoint: ./greet.sh\n  timeout: 9\n"
    (m / "tools/greet/tool.yml").write_text(tool)
    (m / "workflows").mkdir()
    flow = "kind: Workflow\nname: two-steps\nsummary: FLOW-ONE\nsteps:\n  a: { run: ls }\n"
    (m / "workflows/two-steps.yml").write_text(flow)
    was = agent.read_text()
    agent.write_text(was.replace("context:\n", "context:\n  system: ./system.md\n").replace("  tools: [", "  workflows: [../../workflows/two-steps.yml]\n  tools: [../../tools/greet/tool.yml, "))
    reached("MARK-ONE", "HELLO-ONE", "FLOW-ONE")
    t.wait("live now", 3)
    (m / "agents/player/system.md").write_text("You are MARK-TWO.\n")
    (m / "tools/greet/tool.yml").write_text(tool.replace("HELLO-ONE", "HELLO-TWO"))
    (m / "workflows/two-steps.yml").write_text(flow.replace("FLOW-ONE", "FLOW-TWO"))
    reached("MARK-TWO", "HELLO-TWO", "FLOW-TWO", without="MARK-ONE")
    (m / "tools/greet/tool.yml").write_text(tool.replace("HELLO-ONE", "HELLO-BAD").replace("timeout: 9", "timeout: soon"))
    t.wait("greet/tool.yml:7", 3)
    reached("greet/tool.yml:7", "HELLO-TWO", without="HELLO-BAD")
    for n in (1, 2):  # each session says so, and stops when it is mended
        t.keys(f"M-{n}")
        t.wait(lambda s: "not live" in s and f"echo {n}" in s, 3)
    (m / "tools/greet/tool.yml").write_text(tool.replace("HELLO-ONE", "HELLO-END"))
    reached("HELLO-END")
    for n in (1, 2, 3):
        t.keys(f"M-{n}")
        time.sleep(.3)
        t.wait(lambda s: "not live" not in s, 3)
    t.send("third again [[quick:idle one]]")
    t.wait(lambda _: "idle one" in t.model.last, 5)
    check(all(w in t.model.last["idle one"] for w in ("MARK-TWO", "HELLO-END", "FLOW-TWO")), "the idle session still has the old files")
    for n, name in enumerate(jobs, 1):
        t.keys(f"M-{n}")
        t.wait("loop finished after", 14)
        check("loop finished after" in t.file(name), f"{name} did not finish in its own session")


@case
def one_cap_for_all(t: Tui) -> None:
    """You price the model; two sessions spend from one cap, also after a restart."""
    prices = t.dir / "home/.config/leviathan/prices"
    prices.parent.mkdir(parents=True, exist_ok=True)
    prices.write_text("llamacpp/* = 0 140000\n")  # every answer is 20 tokens: $2.80
    t.send("/budget all 5")
    t.wait("all sessions: cap $5", 3)
    time.sleep(1)
    t.send("first half")
    t.wait("quick answer", 6)
    t.send("/new")
    t.wait("new session", 4)
    t.send("second half")
    t.wait("shared money cap reached", 6)
    t.send("/new")
    t.wait(lambda s: "second half" not in s, 4)
    t.send("one too many")
    t.wait("shared money cap reached", 6)
    check(len(t.model.asked) == 2, f"{len(t.model.asked)} answers were paid for, not 2")
    t.send("/cost")
    t.wait("$5.600 of $5", 3)
    t.start()
    t.send("/budget all")
    t.wait("all sessions: cap $5", 3)
    t.send("/budget all 0")
    t.wait("all sessions: no cap", 3)


@case
def footer_counts_the_others(t: Tui) -> None:
    """The chat says how many others run or ask, and nothing when none do."""
    t.send("alone here")
    t.wait("quick answer", 5)
    check("other" not in t.text().splitlines()[-1], "it counts itself")
    t.send("asks later [[ask:Deploy after 3]]")
    t.send("/new")
    t.wait("new session", 4)
    t.wait("1 other live", 3)
    t.wait("1 other asks", 6)
    t.send("slow too [[slow:60 b]]")
    t.send("/new")
    t.wait(lambda s: "1 other live" in s and "1 other asks" in s, 4)


@case
def same_folder_same_file(t: Tui) -> None:
    """Two running sessions write in one folder: said once, and once for a file."""
    t.send("writes a [[write:30 a.txt one]]")
    time.sleep(.8)
    t.send("/new")
    t.wait("new session", 4)
    t.send("writes b [[write:3 b.txt two]]")
    t.wait("are both changing files in ws", 5)
    t.wait("wrote b.txt", 6)
    t.send("writes a too [[write:3 a.txt three]]")
    t.wait("both changed a.txt", 5)


@case
def apart_is_no_news(t: Tui) -> None:
    """In two folders there is nothing to say."""
    (t.dir / "elsewhere").mkdir()
    t.send("writes a [[write:8 a.txt one]]")
    time.sleep(.8)
    t.send("/new")
    t.wait("new session", 4)
    t.send(f"/cwd {t.dir / 'elsewhere'}")
    time.sleep(.3)
    t.send("writes b [[write:4 a.txt two]]")
    end = time.time() + 4
    while time.time() < end:
        check("both chang" not in t.text(), "it warned about two different folders")
        time.sleep(.05)
    check((t.dir / "elsewhere/a.txt").exists() and (t.dir / "ws/a.txt").exists(), "a file is missing")


@case
def one_wait_for_a_rate_limit(t: Tui) -> None:
    """One session is refused; the others wait along and aren't refused themselves."""
    t.send("first [[limited:5 x]]")
    time.sleep(.8)
    for name in "bcd":
        t.send("/new")
        t.wait(lambda s: "first" not in s, 4)
        t.send(f"{name} waits [[quick]]")
        t.wait(lambda s: "waiting along with another session" in s and "Rate limited" in s, 3)
    for n in "1234":
        t.keys(f"M-{n}")
        t.wait(lambda s: "quick answer" in s, 14)
    check(len(t.model.refused) == 1, f"{len(t.model.refused)} requests were refused, not 1")
    came = sorted(a[2] for a in t.model.asked)[1:]
    check(len(came) == 4, f"{len(came)} requests came after the wait, not 4")
    check(min(b - a for a, b in zip(came, came[1:])) > .7, "they all came back at the same moment")


def run(fn, show: bool) -> bool:
    model = SlowModel()
    threading.Thread(target=model.serve_forever, kwargs={"poll_interval": .05}, daemon=True).start()
    began, t = time.time(), None
    try:
        t = Tui(fn.__name__, model)
        fn(t)
        err = None
    except AssertionError as e:
        err = str(e)
    screen = t.text().rstrip() if t else ""
    if t:
        tmux("kill-session", "-t", t.name)
    print(f"{'ok  ' if not err else 'FAIL'} {fn.__name__}  {time.time() - began:.0f} s" + (f"\n     {err}" if err else ""))
    if t and (err or show):
        print("\n".join("     | " + line for line in screen.splitlines() if line.strip()))
    if t and not err:
        shutil.rmtree(t.dir, ignore_errors=True)
    elif t:
        print(f"     files kept in {t.dir}")
    model.shutdown()
    return not err


def main() -> int:
    if not shutil.which("tmux"):
        print("skipped: needs tmux")
        return 0
    if not BIN.exists():
        print(f"no binary at {BIN}: run make")
        return 2
    want = [a for a in sys.argv[1:] if not a.startswith("-")]
    todo = [c for c in CASES if not want or any(w in c.__name__ for w in want)]
    with futures.ThreadPoolExecutor(5) as pool:
        ok = list(pool.map(lambda c: run(c, "--show" in sys.argv), todo))
    tmux("kill-server")
    print(f"{sum(ok)} of {len(ok)} passed")
    return 0 if all(ok) else 1


if __name__ == "__main__":
    sys.exit(main())
