"""What play.py plays, and what each module has to answer."""
from __future__ import annotations

import subprocess
from pathlib import Path

from play import FINAL, ROOT, Case, Played, act

ALL: list[Case] = []


def case(id, imports, *replies, setup=None, needs=(), **kw):
    """Register a case; the decorated function checks the outcome."""
    def add(check):
        ALL.append(Case(id, imports, [*replies, FINAL], check, setup, list(needs), **kw))
        return check
    return add


def tool(name, body, id=None, **kw):
    return case(f"tool:{id or name}", {"tools": [name]}, act("tool", name, body), **kw)


def sh(ws: Path, script: str) -> None:
    env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t", "PATH": "/usr/bin:/bin", "HOME": str(ws)}
    subprocess.run(["bash", "-ec", script], cwd=ws, env=env, check=True, capture_output=True)


# ── built-in tools ──
def two_files(ws):
    (ws / "a.c").write_text("int main(void) {\n  return 0; // TODO one\n}\n")
    (ws / "sub").mkdir()
    (ws / "sub/b.txt").write_text("hello\nTODO two\n")


@tool("exec", {"command": "echo hi; echo err >&2; exit 3"})
def _(p): assert not p["a1"].ok and "hi" in p["a1"].body and 'exit="3"' in p["a1"].attrs, p["a1"]

@tool("fs_read", {"path": "a.c"}, setup=two_files)
def _(p): assert p["a1"].ok and "return 0" in p["a1"].body, p["a1"]

@tool("fs_write", {"path": "new.txt", "content": "x\n"})
def _(p): assert p["a1"].ok and (p.ws / "new.txt").read_text() == "x\n", p["a1"]

@tool("grep", {"pattern": "TODO"}, setup=two_files)
def _(p): assert p["a1"].ok and "one" in p["a1"].body and "two" in p["a1"].body, p["a1"]

@tool("list", {"path": ".", "recursive": True}, setup=two_files)
def _(p): assert p["a1"].ok and "b.txt" in p["a1"].body, p["a1"]

@tool("json", {"op": "query", "data": {"a": [1, {"b": 7}]}, "path": "a.1.b"})
def _(p): assert p["a1"].ok and "7" in p["a1"].body, p["a1"]

@tool("sleep", {"seconds": 0.1})
def _(p): assert p["a1"].ok, p["a1"]

@tool("artifact", {"op": "put", "key": "k", "content": "v"})
def _(p): assert p["a1"].ok, p["a1"]

@tool("plan_todo", {"action": "submit", "title": "t", "steps": ["one", "two"]})
def _(p): assert p["a1"].ok, p["a1"]

@tool("apply_patch", {"patch": "*** Begin Patch\n*** Add File: n.txt\n+hi\n*** End Patch\n"})
def _(p): assert p["a1"].ok and (p.ws / "n.txt").exists(), p["a1"]

@case("tool:exec-background", {"tools": ["exec", "exec_output", "exec_kill", "exec_sessions"]},
      act("tool", "exec", {"command": "echo up; sleep 30", "background": True}),
      act("tool", "exec_sessions", {}, id="a2"),
      lambda t: act("tool", "exec_kill", {"session_id": __import__("re").findall(r'"?(?:session_id|id)"?\s*[:=]\s*"?([\w-]+)', t.split('id="a1"')[-1])[0]}, id="a3"))
def _(p): assert p["a1"].ok and p["a2"].ok and p["a3"].ok, p.results

@case("tool:context", {"tools": ["context_pin", "context_peek", "context_unpin", "context_status", "context_yank", "context_compact"]},
      act("tool", "context_pin", {"path": "a.c"}), act("tool", "context_peek", {"path": "sub/b.txt"}, id="a2"),
      act("tool", "context_status", {}, id="a3"), act("tool", "context_yank", {"source": "action:a3", "name": "st"}, id="a4"),
      act("tool", "context_unpin", {"path": "a.c"}, id="a5"), act("tool", "context_compact", {}, id="a6"), setup=two_files)
def _(p):
    bad = {k: r for k, r in p.results.items() if not r.ok}
    assert len(p.results) == 6 and not bad, bad
    assert "return 0" in p.prompts[1], "the pinned file is not in the next prompt"

@case("tool:manifest", {"tools": ["manifest_self", "manifest_vcs", "manifest_reload"]},
      act("tool", "manifest_self", {"action": "list"}), act("tool", "manifest_vcs", {"action": "status"}, id="a2"),
      act("tool", "manifest_reload", {}, id="a3"))
def _(p): assert all(r.ok for r in p.results.values()) and len(p.results) == 3, p.results


# ── the four script tools ──
@tool("tree", {"path": "."}, setup=two_files)
def _(p): assert p["a1"].ok and "b.txt" in p["a1"].body, p["a1"]

@tool("squeezer", {"path": "a.c"}, setup=two_files)
def _(p): assert p["a1"].ok and "main" in p["a1"].body, p["a1"]

@tool("context_analyze", {"context": "one two\nthree", "mode": "offline"})
def _(p): assert p["a1"].ok, p["a1"]

def a_session(ws):
    (ws / "s.json").write_text('{"id":"s1","history":["User: hi","Agent: <response final=\\"true\\">yo</response>"],"metadata":{}}')

@tool("session_bundle", {"session_file": "@ws@/s.json", "out_dir": "@ws@/out"}, setup=a_session)
def _(p): assert p["a1"].ok and (p.ws / "out/summary.md").exists(), p["a1"]


# ── feeds ──
for f in ("system_clock", "system_stats", "working_directory", "clock", "workspace", "host", "session", "inbox"):
    @case(f"feed:{f}", {"feeds": [f]}, act("feed", f), setup=lambda ws: repo(ws))
    def _(p, f=f): assert p["a1"].ok and len(p["a1"].body) > 2, p["a1"]

WATCH = """
    - { use: watch, as: build_log, with: { file: "@ws@/build.log", match: "error|warning" } }
    - { use: watch, as: answer, with: { command: "cat @ws@/answer.txt" } }
    - { use: workspace, as: place, with: { show: [git, commits] }, show: changed }
    - { use: host, as: everything, with: { show: [os, load, memory, disk, gpu, units, errors, containers, ports] } }
    - { use: host, as: trouble, with: { show: [disk, memory], only_trouble: true, disk_warn: 0 } }
    - { use: watch, as: wrong, with: { fiel: x } }
    - session
    - inbox"""

def watched(ws):
    repo(ws)
    (ws / "build.log").write_text("cc a.c\na.c:3: error: one\n")
    (ws / "answer.txt").write_text("41\n")
    (ws / ".leviathan/inbox/main").mkdir(parents=True)
    (ws / ".leviathan/inbox/main/ci.txt").write_text("CI is red on main")

def more(text): return act("tool", "exec", {"command": "echo 'b.c:9: error: two' >> build.log; echo 42 > answer.txt"}, id="a1")

@case("feed:setup", {"tools": ["exec"], "feeds": WATCH}, more, act("feed", "inbox.done", {"id": "ci.txt"}, id="a2"), act("feed", "build_log", {"match": "one"}, id="a3"),
      act("feed", "answer", {"command": "id"}, id="a4"), act("feed", "everything", {}, id="a5"), setup=watched)
def _(p):
    tail = [t[t.rindex("<feeds>"):] for t in p.prompts]
    assert "error: one" in tail[0] and "cc a.c" not in tail[0] and "41" in tail[0] and "CI is red" in tail[0], tail[0]
    assert "error: two" in tail[1] and "error: one" not in tail[1] and "42" in tail[1], tail[1]
    assert "nothing new" in tail[2] and "CI is red" not in tail[2] and "unchanged" in tail[2], tail[2]
    assert "NEARLY FULL" in tail[0] and "feat: subtract" in tail[0] and "step 1 of" in tail[0], tail[0]
    assert "error: one" in p["a3"].body and not p["a4"].ok and "set where the agent imports" in p["a4"].body, p.results
    assert "no parameter fiel" in p.stderr and p["a5"].ok and "ports" in p["a5"].body, p.stderr[-600:]

for lang in ("bash", "python"):
    @case(f"feed:example-{lang}", {"feeds": [f"{ROOT}/examples/feeds/example-{lang}/feed.yml"]}, act("feed", f"example_{lang}"))
    def _(p): assert p["a1"].ok, p["a1"]

for t in ("c-tool", "cpp-tool"):
    @case(f"tool:example-{t}", {"tools": [f"{ROOT}/examples/runtime-templates/{t}/tool.yml"]},
          lambda text: act("tool", __import__("re").search(r'<tool name="([^"]+)"', text)[1], {"text": "hi", "input": "hi"}))
    def _(p): assert p["a1"].ok, p["a1"]


# ── tools: code ──
def repo(ws):
    (ws / "a.c").write_text("int add(int a, int b) {\n  return a + b;\n}\n")
    sh(ws, "git init -q -b main; git add a.c; git commit -qm 'feat: add'; printf 'int sub(int a, int b) { return a - b; }\\n' >> a.c; git commit -qam 'feat: subtract'; echo '// note' >> a.c; echo new > n.txt")


@tool("git_status", {}, setup=repo)
def _(p):
    j = p["a1"].json
    assert j["branch"] == "main" and j["unstaged"] == ["M a.c"] and j["untracked"] == ["n.txt"] and not j["clean"], j

@tool("git_log", {"changed_code": "int sub", "limit": 5}, setup=repo)
def _(p): assert [c["subject"] for c in p["a1"].json["commits"]] == ["feat: subtract"], p["a1"]

@tool("git_diff", {"base": "HEAD~1"}, setup=repo)
def _(p):
    j = p["a1"].json
    assert j["summary"]["added"] == 2 and "+// note" in j["diff"] and j["left_out"] == [], j

@tool("git_blame", {"file": "a.c"}, setup=repo)
def _(p): assert [r["subject"] for r in p["a1"].json["runs"]][:2] == ["feat: add", "feat: subtract"], p["a1"]

def broken_make(ws):
    (ws / "Makefile").write_text("all: p\np: p.c\n\tcc -Wall -o p p.c\n")
    (ws / "p.c").write_text("int main(void) {\n  int unused;\n  return nope;\n}\n")

@tool("project_build", {}, setup=broken_make, needs=["make", "cc"])
def _(p):
    j = p["a1"].json
    assert j["built"] is False and j["errors"] == 1 and j["warnings"] == 1 and j["diagnostics"][0]["line"] == 3, j

def one_red(ws): (ws / "test_x.py").write_text("def test_good(): pass\ndef test_bad():\n    assert 1 == 2\n")

@tool("test_run", {}, setup=one_red, needs=["pytest"])
def _(p):
    j = p["a1"].json
    assert j["passed"] is False and [f["test"] for f in j["failures"]] == ["test_bad"] and j["counts"] == {"failed": 1, "passed": 1}, j

@tool("c_check", {"code": "#include <stdlib.h>\nint main(void) {\n  int *p = malloc(4);\n  p[1] = 3;\n  return 0;\n}", "run": True}, needs=["gcc"])
def _(p): assert p["a1"].json["compiled"] and p["a1"].json["run"]["sanitizer"], p["a1"]

@tool("asm_view", {"code": "int twice(int x) { return 2 * x; }", "function": "twice"}, needs=["gcc"])
def _(p): assert "ret" in p["a1"].json["functions"][0]["asm"], p["a1"]

@tool("elf_info", {"path": "/usr/bin/env"}, needs=["readelf"])
def _(p): assert any("libc" in n for n in p["a1"].json["needed"]) and p["a1"].json["hardening"]["nx"], p["a1"]

CRASH = "#include <stdio.h>\nstatic void poke(char *at) { int depth = 7; at[depth] = 1; }\nint main(void) { poke(0); return 0; }\n"

def crasher(ws):
    (ws / "crash.c").write_text(CRASH)
    sh(ws, "gcc -g -O0 -o crash crash.c")

@tool("crash_trace", {"command": ["./crash"]}, setup=crasher, needs=["gdb", "gcc"])
def _(p):
    j = p["a1"].json
    assert j["crashed"] and j["signal"] == "SIGSEGV" and j["backtrace"][0].startswith("poke") and "depth = 7" in j["locals"], j

@tool("syscall_trace", {"command": ["cat", "/no/such/file"], "show": "files"}, needs=["strace"])
def _(p): assert any(r["path"] == "/no/such/file" and r["result"] == "ENOENT" for r in p["a1"].json["rows"]), p["a1"]

@tool("bench", {"commands": ["sleep 0.05", "sleep 0.01"], "runs": 3})
def _(p): assert p["a1"].json["fastest"] == "sleep 0.01" and p["a1"].json["clear_of_noise"], p["a1"]

def headers(ws):
    for n, t in {"a.h": '#include "b.h"\n', "b.h": "", "x.c": '#include "a.h"\n', "y.c": '#include "b.h"\n'}.items():
        (ws / n).write_text(t)

@tool("include_graph", {"file": "b.h"}, setup=headers)
def _(p): assert p["a1"].json["rebuilds"] == ["x.c", "y.c"] and p["a1"].json["included_by"] == ["a.h", "y.c"], p["a1"]

def sloppy(ws): (ws / "m.py").write_text("import os\nimport re\n\ndef f(x=[]):\n    return re.sub('a', 'b', missing)\n")

@tool("py_check", {"path": "m.py"}, setup=sloppy)
def _(p): assert p["a1"].json["kinds"] == {"unused import": 1, "mutable default": 1, "undefined name": 1}, p["a1"]


# ── tools: data ──
def shop(ws):
    import sqlite3
    con = sqlite3.connect(ws / "shop.db")
    con.executescript("create table item (id integer primary key, name text not null, price real); create index item_name on item (name); insert into item (name, price) values ('pen', 1.5), ('ink', 4), ('nib', 9);")
    con.close()
    (ws / "sales.csv").write_text("item,count\npen,3\nink,1\npen,2\n")

@case("tool:sqlite_query", {"tools": ["sqlite_query"]}, act("tool", "sqlite_query", {"db": "shop.db"}),
      act("tool", "sqlite_query", {"db": "shop.db", "sql": "select name from item where name = ?", "params": ["ink"], "plan": True}, id="a2"),
      act("tool", "sqlite_query", {"db": "shop.db", "sql": "delete from item"}, id="a3"), setup=shop)
def _(p):
    assert p["a1"].json["tables"][0]["rows"] == 3 and p["a1"].json["tables"][0]["indexes"], p["a1"]
    assert p["a2"].json["rows"] == [["ink"]] and "item_name" in p["a2"].json["plan"][0], p["a2"]
    assert not p["a3"].ok and "write true" in p["a3"].body, p["a3"]

@tool("table_query", {"files": ["sales.csv"], "sql": "select item, sum(count) n from sales group by item order by n desc"}, setup=shop)
def _(p): assert p["a1"].json["rows"] == [["pen", 5], ["ink", 1]], p["a1"]

def toml(ws): (ws / "c.toml").write_text('[server]\nport = 80\napi_token = "abc"\n[[server.peer]]\nname = "x"\n')

@case("tool:config_read", {"tools": ["config_read"]}, act("tool", "config_read", {"file": "c.toml", "path": "server.peer.0.name"}), act("tool", "config_read", {"file": "c.toml", "path": "server"}, id="a2"), setup=toml)
def _(p): assert p["a1"].json["found"] == "x" and "abc" not in p["a2"].body and "80" in p["a2"].body, p.results

PG = {"env": {"PGHOST": "127.0.0.1", "PGPORT": "55432", "PGUSER": "play", "PGPASSWORD": "play", "PGDATABASE": "play"}}

@case("tool:pg_query", {"tools": ["pg_query"]},
      act("tool", "pg_query", {"sql": "drop table if exists play_t; ", "write": True}, id="a0"),
      act("tool", "pg_query", {"sql": "create table play_t as select g id, g % 10 k from generate_series(1, 1000) g", "write": True}),
      act("tool", "pg_query", {}, id="a2"), act("tool", "pg_query", {"sql": "select count(*) n from play_t where k = 3"}, id="a3"),
      act("tool", "pg_query", {"sql": "select * from play_t where id = 7", "plan": True, "analyze": True}, id="a4"),
      act("tool", "pg_query", {"sql": "delete from play_t"}, id="a5"), setup=lambda ws: PG, needs=["psql", "tcp:55432"])
def _(p):
    assert p["a3"].json["rows"] == [["100"]], p["a3"]
    assert any(t["name"] == "play_t" for t in p["a2"].json["tables"]), p["a2"]
    assert p["a4"].json["sequential_scans"] == ["play_t"], p["a4"]
    assert not p["a5"].ok and "read-only" in p["a5"].body, p["a5"]

@case("tool:redis_query", {"tools": ["redis_query"]},
      act("tool", "redis_query", {"command": ["SET", "play:a", "1", "EX", "60"], "write": True}), act("tool", "redis_query", {"pattern": "play:*"}, id="a2"),
      act("tool", "redis_query", {"command": ["DEL", "play:a"]}, id="a3"), setup=lambda ws: {"env": {"REDIS_URL": "redis://127.0.0.1:56379/0"}}, needs=["tcp:56379"])
def _(p):
    assert p["a1"].ok and [k["key"] for k in p["a2"].json["keys"]] == ["play:a"], p.results
    assert not p["a3"].ok and "write true" in p["a3"].body, p["a3"]


# ── tools: this machine ──
@tool("docker_info", {"show": "ps"}, needs=["docker!"])
def _(p): assert isinstance(p["a1"].json["containers"], list), p["a1"]

@case("tool:systemd_units", {"tools": ["systemd_units"]}, act("tool", "systemd_units", {"show": "failed"}), act("tool", "systemd_units", {"show": "timers"}, id="a2"),
      act("tool", "systemd_units", {"show": "status", "unit": "systemd-journald.service"}, id="a3"), act("tool", "systemd_units", {"show": "status", "unit": "no-such.service"}, id="a4"), needs=["systemd"])
def _(p): assert p["a1"].ok and p["a2"].ok and p["a3"].json["unit"]["ActiveState"] == "active" and not p["a4"].ok, p.results

@tool("journal_search", {"priority": "info", "since": "10 minutes ago", "limit": 5}, needs=["systemd"])
def _(p): assert p["a1"].ok and "messages" in p["a1"].json, p["a1"]

@case("tool:pacman_query", {"tools": ["pacman_query"]}, act("tool", "pacman_query", {"show": "owner", "name": "bash"}), act("tool", "pacman_query", {"name": "bash"}, id="a2"), act("tool", "pacman_query", {"show": "largest", "limit": 3}, id="a3"), needs=["pacman"])
def _(p): assert p["a1"].json["package"] == "bash" and p["a2"].json["package"]["name"] == "bash" and len(p["a3"].json["packages"]) == 3, p.results

@tool("ports", {}, needs=["ss"])
def _(p): assert any("127.0.0.1" in r["addresses"] for r in p["a1"].json["listening"]), p["a1"]

@case("tool:proc_info", {"tools": ["proc_info"]}, act("tool", "proc_info", {"sort": "memory", "limit": 3}), act("tool", "proc_info", {"pid": __import__("os").getpid()}, id="a2"))
def _(p): assert len(p["a1"].json["processes"]) == 3 and "play.py" in p["a2"].json["command"], p.results

def junk(ws):
    (ws / "src").mkdir()
    (ws / "node_modules").mkdir()
    (ws / "src/a.bin").write_bytes(b"x" * 300000)
    (ws / "node_modules/b.bin").write_bytes(b"y" * 900000)

@tool("disk_usage", {"path": "."}, setup=junk)
def _(p): assert p["a1"].json["directories"][0]["path"] == "node_modules" and p["a1"].json["rebuildable"]["biggest"], p["a1"]

def own_manual(ws):
    (ws / "man/man1").mkdir(parents=True)
    (ws / "man/man1/frob.1").write_text(".TH FROB 1\n.SH NAME\nfrob \\- turn it\n.SH OPTIONS\n.TP\n\\fB\\-\\-fast\\fR\nTurn it quickly.\n.TP\n\\fB\\-\\-slow\\fR\nTake care.\n")
    return {"env": {"MANPATH": str(ws / "man")}}

@tool("man_page", {"page": "frob", "option": "--fast"}, setup=own_manual, needs=["man"])
def _(p): assert "Turn it quickly" in p["a1"].json["text"] and "Take care" not in p["a1"].json["text"], p["a1"]


# ── tools: network ──
def web(ws):
    """A local server standing in for an API and for SearXNG."""
    import http.server, json, threading
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_GET(self):
            if self.path.startswith("/old"):
                self.send_response(302); self.send_header("Location", "/new"); self.end_headers(); return
            data = json.dumps({"results": [{"title": "T", "url": "https://x.y", "content": "c", "score": 2, "engines": ["a", "b"]}], "unresponsive_engines": [["z", "timeout"]]}).encode()
            self.send_response(200); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(data))); self.end_headers(); self.wfile.write(data)
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    at = f"http://127.0.0.1:{s.server_port}"
    return {"web": at, "env": {"SEARXNG_URL": at}}

@tool("http_request", {"url": "@web@/old", "follow": True}, setup=web)
def _(p): assert p["a1"].json["status"] == 200 and p["a1"].json["redirects"] and "results" in p["a1"].body, p["a1"]

@tool("web_search", {"query": "x"}, setup=web)
def _(p): assert p["a1"].json["hits"][0]["url"] == "https://x.y" and p["a1"].json["silent_engines"] == {"z": "timeout"}, p["a1"]

@tool("web_search", {"query": "x", "url": "http://127.0.0.1:9"}, id="web_search-down")
def _(p): assert not p["a1"].ok and "no SearXNG" in p["a1"].body, p["a1"]

RUNNING = {}

def own_sshd(ws):
    """A private sshd on a free port with keys made for this run."""
    import getpass, shutil, socket, time
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    d = ws / "ssh"
    d.mkdir(mode=0o700)
    sh(ws, "ssh-keygen -q -t ed25519 -N '' -f ssh/host; ssh-keygen -q -t ed25519 -N '' -f ssh/me; cp ssh/me.pub ssh/auth; chmod 600 ssh/*")
    (d / "sshd_config").write_text(f"Port {port}\nListenAddress 127.0.0.1\nHostKey {d}/host\nAuthorizedKeysFile {d}/auth\nPidFile {d}/pid\nStrictModes no\nUsePAM no\nPasswordAuthentication no\n")
    (d / "config").write_text(f"Host box\n  HostName 127.0.0.1\n  Port {port}\n  User {getpass.getuser()}\n  IdentityFile {d}/me\n  IdentitiesOnly yes\n  UserKnownHostsFile {d}/known\n  StrictHostKeyChecking no\n  LogLevel ERROR\n")
    RUNNING[ws] = subprocess.Popen([shutil.which("sshd") or "/usr/sbin/sshd", "-D", "-f", str(d / "sshd_config"), "-E", str(d / "log")])
    for _ in range(50):
        try:
            socket.create_connection(("127.0.0.1", port), 0.2).close()
            break
        except OSError:
            time.sleep(0.05)
    (ws / "far.conf").write_text("workers 2\nport 80\n")
    return {"env": {"XDG_RUNTIME_DIR": str(d)}}

def stop_helper(ws):
    if ws in RUNNING:
        RUNNING[ws].terminate()
        RUNNING.pop(ws).wait(5)

@case("tool:ssh_run", {"tools": ["ssh_run"]}, act("tool", "ssh_run", {"host": "box", "config": "ssh/config", "cwd": "/", "command": "pwd; cat; exit 4", "stdin": "in"}),
      act("tool", "ssh_run", {"host": "-oProxyCommand=x", "command": "id"}, id="a2"), setup=own_sshd, teardown=stop_helper, needs=["sshd"])
def _(p): assert p["a1"].json["exit"] == 4 and p["a1"].json["out"] == "/\nin" and not p["a2"].ok, p.results

@case("tool:ssh_file", {"tools": ["ssh_file"]}, act("tool", "ssh_file", {"host": "box", "config": "ssh/config", "path": "@ws@/far.conf"}),
      act("tool", "ssh_file", {"host": "box", "config": "ssh/config", "path": "@ws@/far.conf", "op": "edit", "old": "workers 2", "new": "workers 4"}, id="a2"),
      act("tool", "ssh_file", {"host": "box", "config": "ssh/config", "path": "@ws@/far.conf", "op": "write", "content": "gone", "expect": "0" * 64}, id="a3"),
      act("tool", "ssh_file", {"host": "box", "config": "ssh/config", "path": "@ws@", "op": "list"}, id="a4"), setup=own_sshd, teardown=stop_helper, needs=["sshd"])
def _(p):
    assert p["a1"].json["text"].startswith("workers 2") and (p.ws / "far.conf").read_text() == "workers 4\nport 80\n", p.results
    assert not p["a3"].ok and "changed since" in p["a3"].body and any(e["name"] == "far.conf" for e in p["a4"].json["entries"]), p.results


# ── tools: local models ──
def tiny_gguf(ws):
    import struct
    s = lambda t: struct.pack("<Q", len(t)) + t.encode()
    kv = {"general.architecture": "llama", "general.name": "tiny", "llama.block_count": 2, "llama.embedding_length": 64, "llama.attention.head_count": 4, "llama.attention.head_count_kv": 2, "llama.context_length": 4096}
    b = b"GGUF" + struct.pack("<IQQ", 3, 1, len(kv))
    for k, v in kv.items():
        b += s(k) + (struct.pack("<I", 8) + s(v) if isinstance(v, str) else struct.pack("<II", 4, v))
    b += s("blk.0.w") + struct.pack("<IQQIQ", 2, 64, 64, 8, 0)
    (ws / "tiny.gguf").write_bytes(b + bytes(8192))

@tool("gguf_info", {"path": "tiny.gguf", "ctx": 1024, "free_mib": 4096}, setup=tiny_gguf)
def _(p):
    j = p["a1"].json
    assert j["architecture"] == "llama" and j["types"] == {"Q8_0": "100%"} and j["plan"]["fits"] and j["plan"]["kv_cache_at_most"] == "256.0 KiB", j

@tool("llm_server", {"op": "status", "url": "http://127.0.0.1:9"}, id="llm_server-down")
def _(p): assert not p["a1"].ok and "no llama-server" in p["a1"].body, p["a1"]

@case("tool:manifest_repo", {"tools": ["manifest_repo"]}, act("tool", "manifest_repo", {"query": "git"}), act("tool", "manifest_repo", {"op": "new", "kind": "tool", "name": "mine", "path": "@ws@"}, id="a2"),
      act("tool", "manifest_repo", {"op": "check", "path": "@ws@/bad/agent.yml"}, id="a3"), act("tool", "manifest_repo", {"op": "check"}, id="a4"),
      setup=lambda ws: ((ws / "bad").mkdir(), (ws / "bad/agent.yml").write_text("kind: Agent\nname: b\nimport:\n  tools:\n    - exec\n    - nope\n"), None)[2])
def _(p):
    assert p["a1"].json["counts"]["tool"] >= 4 and (p.ws / "mine/src/main.py").exists(), p.results
    assert p["a3"].json["found"][0]["problems"] == ["import.tools: nope resolves to nothing"], p["a3"]


# ── feeds ──
for yml in sorted((ROOT / "manifests/feeds").glob("*/feed.yml")):
    @case(f"feed:{yml.parent.name}", {"feeds": [yml.parent.name]}, act("feed", yml.parent.name), setup=repo, needs=["ss"] if yml.parent.name == "listening" else [])
    def _(p, name=yml.parent.name):
        assert p["a1"].ok and len(p["a1"].json) >= 1, p["a1"]
        assert name in p.prompts[0], "the prompt does not offer the feed"

def text_feed(ws):
    (ws / "f").mkdir()
    (ws / "f/feed.yml").write_text("kind: Feed\nname: counter\nruntime: bash\nentrypoint: ./f.sh\n")
    (ws / "f/f.sh").write_text('n=$(($(cat n 2>/dev/null) + 1)); echo $n > n; echo "polled $n times"\n')

@case("feed:plain-text", {"feeds": ["../ws/f/feed.yml"]}, act("feed", "counter"), act("feed", "counter", id="a2"), setup=text_feed)
def _(p): assert p["a1"].ok and p["a1"].body != p["a2"].body, f"a feed that prints text never changes: {p['a1'].body!r}"

def list_feed(ws):
    text_feed(ws)
    (ws / "f/f.sh").write_text("echo '[1, 2]'\n")

@case("feed:json-list", {"feeds": ["../ws/f/feed.yml"]}, act("feed", "counter"), setup=list_feed)
def _(p): assert p["a1"].ok and "1" in p["a1"].body, p["a1"]


# ── relics ──
def notes(ws):
    """The memory service without its container."""
    import os, time, urllib.request
    RUNNING[ws] = subprocess.Popen(["python3", str(ROOT / "manifests/relics/memory/service.py")], env={**os.environ, "MEMORY_DB": str(ws / "m.db"), "MEMORY_HOST": "127.0.0.1"})
    for _ in range(50):
        try:
            urllib.request.urlopen("http://127.0.0.1:8871/health", timeout=1).close()
            break
        except OSError:
            time.sleep(0.05)

@case("relic:memory", {"relics": ["memory"]},
      act("relic", "memory", {"endpoint": "remember", "text": "the build needs clang 18", "tags": ["build"], "key": "cc"}),
      act("relic", "memory", {"endpoint": "recall", "query": "which clang"}, id="a2"), act("relic", "memory", {"endpoint": "recent", "limit": 1}, id="a3"),
      act("relic", "memory", {"endpoint": "forget"}, id="a4"), setup=notes, teardown=stop_helper, needs=["free:8871"])
def _(p):
    assert p["a1"].ok and "clang 18" in p["a2"].body and "clang 18" in p["a3"].body, p.results
    assert not p["a4"].ok and "needs id or key" in p["a4"].body, p["a4"]
    assert "recall" in p.prompts[0], "the prompt does not say what the relic can do"

# Real containers, started by leviathan: PLAY_DOCKER=1 and one at a time (-j 1).
def project(name):
    """Take the relic's containers down afterwards, and its volume if this run made it."""
    had = {}

    def docker(*args):
        return subprocess.run(["docker", *args], capture_output=True, text=True, timeout=120).stdout.split()

    def volumes():
        return set(docker("volume", "ls", "-q", "--filter", f"label=com.docker.compose.project={name}"))

    def setup(ws): had[ws] = volumes()

    def teardown(ws):
        docker("compose", "-p", name, "down")
        for v in volumes() - had.pop(ws):
            docker("volume", "rm", v)
    return dict(setup=setup, teardown=teardown, timeout=240)

@case("relic:memory-container", {"relics": ["memory"]}, act("relic", "memory", {"endpoint": "remember", "text": "kept in a container"}),
      act("relic", "memory", {"endpoint": "recall", "query": "container"}, id="a2"), needs=["$PLAY_DOCKER", "docker!", "free:8871"], **project("leviathan-memory"))
def _(p): assert p["a1"].ok and "kept in a container" in p["a2"].body, p.results

@case("relic:searxng", {"relics": ["searxng"], "tools": ["web_search"]}, act("relic", "searxng", {"endpoint": "search", "q": "arch linux wiki"}),
      act("tool", "web_search", {"query": "arch linux wiki", "limit": 3}, id="a2"), needs=["$PLAY_DOCKER", "docker!", "free:8877"], **project("leviathan-searxng"))
def _(p):
    # Without a way to the internet the engines fail, and the tool has to say so.
    assert p["a1"].ok and "results" in p["a1"].json, p["a1"]
    assert p["a2"].json["hits"] if p["a2"].ok else "engines that failed" in p["a2"].body, p["a2"]

@case("relic:ntfy", {"relics": ["ntfy"]}, act("relic", "ntfy", {"endpoint": "publish", "topic": "play", "message": "build is done"}),
      act("relic", "ntfy", {"endpoint": "messages", "topic": "play"}, id="a2"), needs=["$PLAY_DOCKER", "docker!", "free:8873"], **project("leviathan-ntfy"))
def _(p): assert p["a1"].ok and "build is done" in p["a2"].body, p.results


# ── the command line ──
for words in (["run", "-m", "repo-scout", "-P", "llamacpp"], ["-m", "repo-scout", "--provider", "llamacpp", "run"], ["-P", "llamacpp", "-m", "repo-scout"]):
    @case("cli:" + "_".join(words), {}, argv=words)
    def _(p): assert "repo-scout" in p.prompts[0], f"another agent ran: {p.prompts[0][:200]}"


# ── workflows ──
def wf(name, body, tools=(), feeds=(), id=None, **kw):
    imports = {"tools": ["exec", "grep", *tools], "workflows": [name], **({"feeds": [*feeds]} if feeds else {})}
    return case(f"workflow:{id or name}", imports, act("workflow", name, body), **kw)

@case("workflow:unknown", {"tools": ["exec"]}, act("workflow", "no-such-workflow", {}))
def _(p): assert not p["a1"].ok, f"a workflow that does not exist reports success: {p['a1']}"

@wf("smoke-test", {"target": "x"})
def _(p): assert p["a1"].ok and "succeeded" in p["a1"].body, p["a1"]

@wf("code-review", {"target": "a.c"}, setup=two_files)
def _(p): assert p["a1"].ok and p["a1"].json["todos"] == 1 and "on lines 2" in p["a1"].json["report"], p["a1"]

@wf("content-create", {"topic": "pipes", "out_dir": "@ws@/out"})
def _(p): assert p["a1"].ok and (p.ws / "out/draft.md").exists(), p["a1"]

@wf("production-deploy", {"commit": "abc"})
def _(p): assert not p["a1"].ok and "input.deploy is required" in p["a1"].body, p["a1"]  # the rest is in its own tests: it asks a cloud model


def good_project(ws):
    (ws / "Makefile").write_text("all:\n\ttrue\n")
    (ws / "test_x.py").write_text("def test_ok(): pass\n")
    sh(ws, "git init -q -b main; git add .; git commit -qm 'feat: start'; git checkout -qb work; echo x > n; git add n; git commit -qm 'fix: n'")

@wf("ship-check", {}, tools=["project_build", "test_run", "git_status", "git_diff"], setup=good_project, needs=["make", "pytest"])
def _(p): assert p["a1"].ok and '"ship"' in p["a1"].body, p["a1"]

@wf("ship-check", {}, id="ship-check-red", tools=["project_build", "test_run", "git_status", "git_diff"], setup=lambda ws: (good_project(ws), broken_make(ws), None)[2], needs=["make", "cc"])
def _(p): assert p["a1"].ok and "does not build" in p["a1"].body and "nope" in p["a1"].body, p["a1"]

@wf("debug-crash", {"file": "crash.c"}, tools=["c_check", "crash_trace"], setup=crasher, needs=["gdb", "gcc"])
def _(p): assert p["a1"].ok and "SIGSEGV" in p["a1"].body and "depth = 7" in p["a1"].body, p["a1"]

@wf("repo-intake", {}, tools=["tree", "git_log"], setup=repo)
def _(p): assert p["a1"].ok and "feat: subtract" in p["a1"].body and "a.c" in p["a1"].body, p["a1"]

@wf("host-health", {}, tools=["systemd_units", "journal_search", "docker_info", "ports"], feeds=["disk"], needs=["systemd", "ss"])
def _(p): assert p["a1"].ok and "reachable_ports" in p["a1"].body, p["a1"]

@wf("perf-compare", {"before": "sleep 0.05", "after": "sleep 0.01", "runs": 3}, tools=["bench", "syscall_trace"], needs=["strace"])
def _(p): assert p["a1"].ok and "times_faster" in p["a1"].body and '"call"' in p["a1"].body, p["a1"]

@wf("release-notes", {}, setup=lambda ws: (sh(ws, "git init -q; git commit -q --allow-empty -m 'chore: start'; git tag v1; git commit -q --allow-empty -m 'feat(x): new'; git commit -q --allow-empty -m 'fix: old'"), None)[1])
def _(p): assert p["a1"].ok and "## feat" in p["a1"].body and "since" in p["a1"].body, p["a1"]

@wf("local-model-check", {"model": "tiny.gguf", "ctx": 1024}, tools=["gguf_info", "llm_server"], feeds=["gpu"], setup=tiny_gguf)
def _(p): assert p["a1"].ok and "tiny" in p["a1"].body, p["a1"]

@wf("wait-until", {"check": "[ -e ready ] || { touch ready; false; }", "pause": 0.05})
def _(p): assert p["a1"].ok and "ready after 1 retries" in p["a1"].body, p["a1"]


# ── skills and prompts reach the model ──
for md in sorted((ROOT / "manifests/skills").glob("*/SKILL.md")):
    @case(f"skill:{md.parent.name}", {"tools": ["exec"], "skills": [md.parent.name]})
    def _(p, md=md):
        body = md.read_text().split("\n---", 1)[1].partition("\n")[2].strip()
        last = body.splitlines()[-1].strip()[:60]
        shown = last in p.prompts[0] or f"the rest is in {md}" in p.prompts[0]
        assert shown, f"the model sees part of it and is not told so ({len(body)} characters)"

for name in ("postmortem", "perf-hunt", "api-review", "threat-model"):
    @case(f"prompt:{name}", {"tools": ["exec"], "files": [str(ROOT / f"manifests/prompts/{name}.md")]})
    def _(p, name=name): assert f'<module name="{name}">' in p.prompts[0], "the prompt module is missing"


# ── agents: the prompt builds and a turn finishes ──
for yml in sorted((ROOT / "manifests/agents").rglob("agent.yml")):
    rel = yml.relative_to(ROOT)
    name = str(rel.parent.relative_to("manifests/agents")).replace("/agents/", "/")
    @case(f"agent:{name}", {}, agent=str(rel))
    def _(p):
        assert "played" in p.stdout
        bad = [l for l in p.stderr.splitlines() if "not found" in l or "missing" in l or "unknown" in l.lower()]
        assert not bad, bad[:4]
        assert "schema not loaded" not in p.prompts[0], [l.strip()[:160] for l in p.prompts[0].splitlines() if "schema not loaded" in l][:3]


# ── second round: what nobody had listed ──
def two_c(ws):
    (ws / "m.h").write_text("int add(int a, int b);\n")
    (ws / "a.c").write_text('#include "m.h"\nint add(int a, int b) { return a + b; }\n')
    (ws / "b.c").write_text('#include "m.h"\nint main(void) { int x = add(1, 2); return y; }\n')
    sh(ws, "git init -q -b main")

def with_commands(ws):
    import json
    two_c(ws)
    (ws / "compile_commands.json").write_text(json.dumps([{"directory": str(ws), "command": f"cc -c {f}", "file": f} for f in ("a.c", "b.c")]))

def with_make(ws):
    two_c(ws)
    (ws / "Makefile").write_text("help:\n\t@echo hi\nall: a.o b.o\n%.o: %.c\n\t$(CC) -DDEBUG \\\n\t  -c $< -o $@\n")

@case("tool:lsp-make", {"tools": ["lsp"]}, act("tool", "lsp", {"op": "references", "file": "a.c", "symbol": "add"}), setup=with_make, needs=["clangd"])
def _(p): assert p["a1"].json["count"] == 3 and not (p.ws / "compile_commands.json").exists() and not (p.ws / ".cache").exists(), p["a1"]

@case("tool:lsp-blind", {"tools": ["lsp"]}, act("tool", "lsp", {"op": "rename", "file": "a.c", "symbol": "add", "new_name": "plus", "apply": True}), setup=two_c, needs=["clangd"])
def _(p): assert not p["a1"].ok and "m.h" in p["a1"].body and "compile_commands" in p["a1"].body and "add" in (p.ws / "a.c").read_text(), p["a1"]

@case("tool:lsp", {"tools": ["lsp"]}, act("tool", "lsp", {"op": "diagnostics", "file": "b.c"}), act("tool", "lsp", {"op": "references", "file": "a.c", "symbol": "add"}, id="a2"),
      act("tool", "lsp", {"op": "definition", "file": "b.c", "symbol": "add"}, id="a3"), act("tool", "lsp", {"op": "hover", "file": "b.c", "symbol": "add"}, id="a4"),
      act("tool", "lsp", {"op": "rename", "file": "a.c", "symbol": "add", "new_name": "plus", "apply": True}, id="a5"), act("tool", "lsp", {"op": "symbols", "file": "b.c"}, id="a6"), setup=with_commands, needs=["clangd"])
def _(p):
    assert p["a1"].json["errors"] == 1 and "'y'" in p["a1"].json["diagnostics"][0]["message"], p["a1"]
    assert {r["file"] for r in p["a2"].json["places"]} == {"m.h", "a.c", "b.c"}, p["a2"]
    assert p["a3"].json["places"][0]["file"] == "a.c" and "int" in p["a4"].json["text"], p.results
    assert "plus(1, 2)" in (p.ws / "b.c").read_text() and "plus" in (p.ws / "m.h").read_text() and p["a6"].json["symbols"][0]["name"] == "main", p["a5"]

@case("tool:lsp-python", {"tools": ["lsp"]}, act("tool", "lsp", {"op": "diagnostics", "file": "x.py"}), setup=lambda ws: (ws / "x.py").write_text("import os\nos.nope()\n") and None, needs=["pyright-langserver"])
def _(p): assert "nope" in p["a1"].json["diagnostics"][0]["message"], p["a1"]

MCP = """import json, sys
for line in sys.stdin:
    m = json.loads(line)
    if "id" not in m: continue
    p = m.get("params") or {}
    r = {"initialize": {"protocolVersion": "2025-06-18", "capabilities": {"tools": {}}, "serverInfo": {"name": "toy"}},
         "tools/list": {"tools": [{"name": "double", "description": "Twice a number", "inputSchema": {"type": "object", "required": ["n"], "properties": {"n": {"type": "number"}}}}]},
         "tools/call": {"content": [{"type": "text", "text": str(2 * p.get("arguments", {}).get("n", 0))}]}}[m["method"]]
    print("a stray log line"); print(json.dumps({"jsonrpc": "2.0", "id": m["id"], "result": r}), flush=True)
"""

def toy_mcp(ws):
    import json
    (ws / "toy.py").write_text(MCP)
    (ws / ".mcp.json").write_text(json.dumps({"mcpServers": {"toy": {"command": "python3", "args": ["${TOY_DIR}/toy.py"]}, "gone": {"command": "no-such-program"}}}))
    return {"env": {"TOY_DIR": str(ws)}}

@case("tool:mcp", {"tools": ["mcp"]}, act("tool", "mcp", {"op": "servers"}), act("tool", "mcp", {"op": "tools", "server": "toy"}, id="a2"), act("tool", "mcp", {"op": "call", "server": "toy", "name": "double", "arguments": {"n": 21}}, id="a3"),
      act("tool", "mcp", {"op": "tools", "server": "gone"}, id="a4"), setup=toy_mcp)
def _(p):
    assert set(p["a1"].json["servers"]) == {"toy", "gone"} and p["a2"].json["tools"] == [{"name": "double", "what": "Twice a number", "takes": ["n"]}], p.results
    assert p["a3"].json["text"] == "42" and not p["a4"].ok and "does not start" in p["a4"].body, p.results

@case("tool:checkpoint", {"tools": ["checkpoint", "exec"]}, act("tool", "checkpoint", {"op": "save", "note": "good"}), act("tool", "exec", {"command": "git add n.txt; echo broken > a.c; rm n.txt; echo x > junk.txt"}, id="a2"),
      act("tool", "checkpoint", {"op": "diff"}, id="a3"), act("tool", "checkpoint", {"op": "restore"}, id="a4"), act("tool", "checkpoint", {"op": "list"}, id="a5"), setup=repo)
def _(p):
    assert p["a1"].json["new"] and sorted(p["a3"].json["changed_since"]) == ["a.c", "junk.txt", "n.txt"] and "broken" in p["a3"].json["diff"], p["a3"]
    assert "// note" in (p.ws / "a.c").read_text() and (p.ws / "n.txt").read_text() == "new\n" and not (p.ws / "junk.txt").exists(), p["a4"]
    at = subprocess.run(["git", "status", "--short", "--branch"], cwd=p.ws, capture_output=True, text=True).stdout
    assert "## main" in at and "A  n.txt" in at and len(p["a5"].json["checkpoints"]) == 2 and p["a4"].json["undo"].startswith("restore "), (at, p["a5"])

def three_reasons(ws):
    (ws / "a.py").write_text("".join(f"v{i} = {i}\n" for i in range(40)))
    sh(ws, "git init -q -b main; git config user.name t; git config user.email t@t; git add .; git commit -qm start; sed -i 's/^v2 = 2$/v2 = 200/; s/^v30 = 30$/v30 = 300/' a.py; echo new > b.py; echo staged > s.txt; git add s.txt")

def split_it(text):
    import json, re
    found = json.loads(re.findall(r'<result id="a1"[^>]*>(.*?)</result>', text, re.S)[-1])["hunks"]
    one = next(h["id"] for h in found if h["at"].startswith("+1"))
    return act("tool", "commit_split", {"op": "commit", "commits": [{"message": "fix: v2\n\nwhy", "hunks": [one]}, {"message": "feat: b", "hunks": ["b.py"]}]}, id="a2")

@case("tool:commit_split", {"tools": ["commit_split"]}, act("tool", "commit_split", {"op": "hunks"}), split_it, act("tool", "commit_split", {"op": "commit", "message": "x", "hunks": ["nope"]}, id="a3"), setup=three_reasons)
def _(p):
    assert p["a1"].json["count"] == 4 and [m["message"] for m in p["a2"].json["made"]] == ["fix: v2", "feat: b"], p["a2"]
    git = lambda *a: subprocess.run(["git", *a], cwd=p.ws, capture_output=True, text=True).stdout
    assert "v2 = 200" in git("show", "HEAD~1") and "v30" not in git("show", "HEAD~1", "--format="), git("show", "HEAD~1")
    assert git("status", "--short") == " M a.py\nA  s.txt\n" and len(p["a2"].json["left"]) == 2 and not p["a3"].ok, git("status", "--short")

def over(name):
    return lambda ws: subprocess.run(["tmux", "-L", f"leviathan-{__import__('os').getuid()}", "kill-session", "-t", name], capture_output=True)

@case("tool:terminal", {"tools": ["terminal"]}, act("tool", "terminal", {"op": "start", "name": "playpy", "command": "python3 -q", "wait_for": ">>>"}),
      act("tool", "terminal", {"op": "send", "name": "playpy", "text": "print(6 * 7)", "keys": ["Enter"], "wait_for": "(?m)^42"}, id="a2"), act("tool", "terminal", {"op": "send", "name": "playpy", "text": "exit(3)", "keys": ["Enter"]}, id="a3"),
      act("tool", "terminal", {"op": "screen", "name": "playpy"}, id="a4"), act("tool", "terminal", {"op": "stop", "name": "playpy"}, id="a5"), needs=["tmux"], teardown=over("playpy"))
def _(p):
    assert p["a1"].json["running"] and p["a1"].json["size"] == "100x30" and "42" in p["a2"].json["screen"], p.results
    assert p["a4"].json["running"] is False and p["a4"].json["ended_with"] == 3 and p["a5"].ok, p["a4"]

def a_jar(ws):
    (ws / "src/x/y").mkdir(parents=True)
    (ws / "libs").mkdir()
    (ws / "src/x/y/Box.java").write_text("package x.y;\npublic class Box<T> {\n  private T in;\n  public T swap(T next) {\n    T old = in;\n    in = next;\n    return old;\n  }\n  public static class Lid {}\n}\n")
    sh(ws, "mkdir out; javac -d out src/x/y/Box.java; jar cf libs/box.jar -C out .; jar cf libs/box-sources.jar -C src .")

@case("tool:java_api", {"tools": ["java_api"]}, act("tool", "java_api", {"name": "Box"}), act("tool", "java_api", {"name": "x.y.Box", "member": "swap", "source": True}, id="a2"), act("tool", "java_api", {"name": "Box$Lid"}, id="a3"),
      act("tool", "java_api", {"name": "Bo"}, id="a4"), act("tool", "java_api", {"name": "*Box*"}, id="a5"), setup=a_jar, needs=["javac", "jar"])
def _(p):
    assert p["a1"].json["members"] == "public x.y.Box();\npublic T swap(T);".replace(";", "") and "return old" in p["a2"].json["source"] and "9:" not in p["a2"].json["source"], p.results
    assert p["a3"].json["class"] == "x.y.Box$Lid" and "x.y.Box$Lid" in p["a4"].body and p["a5"].json["count"] == 2, p.results

def leaky(ws):
    key = "gsk_" + "aB3dE5fG7h" * 5  # made up here so that no scanner finds it in this file
    (ws / "old.env").write_text(f"GROQ={key}\n")
    sh(ws, "git init -q -b main; git add .; git commit -qm one; git rm -q old.env; git commit -qm two")
    (ws / "c.py").write_text("token = os.environ['TOKEN']\npassword = 'changeme-please'\nurl = 'postgres://me:" + "s3cr3tpw" + "@db/x'\n")

@case("tool:secret_scan", {"tools": ["secret_scan"]}, act("tool", "secret_scan", {"scope": "history"}), act("tool", "secret_scan", {"scope": "changes"}, id="a2"), act("tool", "secret_scan", {"scope": "staged"}, id="a3"), setup=leaky)
def _(p):
    assert [f["kind"] for f in p["a1"].json["found"]] == ["Groq key"] and "aB3dE5fG7haB3" not in p["a1"].body and "old.env" in p["a1"].body, p["a1"]
    assert [(f["kind"], f["line"]) for f in p["a2"].json["found"]] == [("password in a URL", 3)] and p["a3"].json["clean"], p.results

def noisy(ws):
    rows = [f"2026-12-31 10:00:{i % 60:02d} INFO tick {i} took {i}ms" for i in range(500)]
    rows[100:100] = ["2026-12-31 10:01:40 ERROR cannot load /srv/a/b.json", "java.lang.NullPointerException: x", "\tat a.B.c(B.java:10)", "\tat a.B.d(B.java:20)"]
    rows += ["2026-12-31 10:09:00 ERROR cannot load /srv/a/c.json"]
    (ws / "l.log").write_text("\n".join(rows) + "\n")

@tool("log_digest", {"path": "l.log"}, setup=noisy)
def _(p):
    j = p["a1"].json
    assert j["lines"] == 505 and j["kinds"] == 2 and j["shown"][0]["count"] == 2 and j["shown"][0]["to"].endswith("10:09:00"), j
    assert any("B.java:10" in " ".join(r.get("trace", [])) for r in j["shown"]) and j["shown"][-1]["count"] == 500, j

def old_sessions(ws):
    import json
    d = ws / "s"
    d.mkdir()
    for i, text in (("aa1", "the parser drops tabs"), ("bb2", "deploy the site")):
        (d / f"{i}.json").write_text(json.dumps({"id": i, "agent_name": "default", "updated": "2026-12-30", "records": [{"role": "user", "content": text}, {"role": "agent", "content": "done with " + text}]}))

@case("tool:session_search", {"tools": ["session_search"]}, act("tool", "session_search", {"query": "parser tabs", "dir": "@ws@/s"}), act("tool", "session_search", {"id": "bb", "dir": "@ws@/s"}, id="a2"), setup=old_sessions)
def _(p): assert [s["id"] for s in p["a1"].json["sessions"]] == ["aa1"] and "deploy the site" in p["a2"].json["text"], p.results

def a_page(ws):
    (ws / "d.html").write_text("<h1>One</h1><p>first</p><h1>Two</h1><p>the maximum voltage is 5 V</p>")

@case("tool:doc_text", {"tools": ["doc_text"]}, act("tool", "doc_text", {"path": "d.html", "find": "maximum voltage"}), act("tool", "doc_text", {"path": "d.html", "find": "nothing like it"}, id="a2"), setup=a_page, needs=["pandoc"])
def _(p): assert p["a1"].json["shown"] == [2] and "5 V" in p["a1"].json["text"] and not p["a2"].ok, p.results


def small_rest(ws):
    """Stands in for the real server: says back who asked and for what, with a field too many."""
    import json, threading
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

    class H(BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_GET(self):
            one = {"number": 7, "title": self.path, "state": self.headers.get("Authorization", "nobody"), "user": {"login": "me", "id": 1}, "url": "noise"}
            data = json.dumps([one] if "/issues?" in self.path or self.path.endswith("/issues") else one).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(data))); self.end_headers(); self.wfile.write(data)
        def do_POST(self):
            got = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            data = json.dumps({"number": 8, "html_url": got["title"], "noise": 1}).encode()
            self.send_response(201); self.send_header("Content-Length", str(len(data))); self.end_headers(); self.wfile.write(data)
    srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return {"env": {"GITEA_URL": f"http://127.0.0.1:{srv.server_port}", "GITEA_TOKEN": "t0k"}}

@case("relic:gitea", {"relics": ["gitea"]}, act("relic", "gitea", {"endpoint": "issues", "owner": "o", "repo": "r", "state": "open"}), act("relic", "gitea", {"endpoint": "create_issue", "owner": "o", "repo": "r", "title": "hi"}, id="a2"),
      act("relic", "gitea", {"endpoint": "nope"}, id="a3"), setup=small_rest)
def _(p):
    assert "/api/v1/repos/o/r/issues?state=open" in p["a1"].body and "token t0k" in p["a1"].body and "noise" not in p["a1"].body and "user.login" in p["a1"].body, p["a1"]
    assert "hi" in p["a2"].body and "noise" not in p["a2"].body and "has no endpoint nope" in p["a3"].body, p.results

@case("relic:github", {"relics": ["github"]}, act("relic", "github", {"endpoint": "repo", "owner": "torvalds", "repo": "linux"}), needs=["$PLAY_NET"])
def _(p): assert "torvalds/linux" in p["a1"].body and "node_id" not in p["a1"].body, p["a1"]


# ── a manifest changes while its agent runs ──
def own_tool(ws):
    (ws / "greet").mkdir()
    (ws / "greet/tool.yml").write_text("""kind: Tool
version: "1.0"
name: greet
summary: says something
description: The old way to greet.
implementation:
  runtime: bash
  entrypoint: ./greet.sh
  timeout: 20
""")
    (ws / "greet/greet.sh").write_text("echo hello\n")

GREET = "greet/tool.yml"

@case("live:edit", {"tools": ["exec", "@ws@/greet/tool.yml"]},
      act("tool", "greet", {}, id="a1"),
      act("tool", "exec", {"command": f"sed -i 's/The old way/A newer way/' {GREET}; echo echo servus > greet/greet.sh"}, id="a2"),
      act("tool", "greet", {}, id="a3"),
      act("tool", "exec", {"command": f"sed -i 's/timeout: 20/timeout: soon/; s/A newer way/A broken way/' {GREET}"}, id="a4"),
      act("tool", "greet", {}, id="a5"),
      act("tool", "exec", {"command": f"sed -i 's/timeout: soon/timeout: 30/; s/A broken way/The last way/' {GREET}"}, id="a6"),
      setup=own_tool)
def _(p):
    assert "hello" in p["a1"].body and "servus" in p["a3"].body and "servus" in p["a5"].body, p.results
    assert "The old way to greet" in p.prompts[1] and "A newer way to greet" in p.prompts[2] and "The old way to greet" not in p.prompts[2], p.prompts[2][-900:]
    assert "greet/tool.yml:9" in p.prompts[4] and "`soon`" in p.prompts[4] and "A newer way to greet" in p.prompts[4] and "A broken way to greet" not in p.prompts[4], p.prompts[4][-900:]
    assert "The last way to greet" in p.prompts[6], p.prompts[6][-900:]
