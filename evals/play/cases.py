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
for f in ("system_clock", "system_stats", "working_directory"):
    @case(f"feed:{f}", {"feeds": [f]}, act("feed", f))
    def _(p, f=f): assert p["a1"].ok and len(p["a1"].body) > 2, p["a1"]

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
def _(p): assert p["a1"].ok and "code-review" in p["a1"].body, p["a1"]

@wf("content-create", {"topic": "pipes", "out_dir": "@ws@/out"})
def _(p): assert p["a1"].ok and (p.ws / "out/draft.md").exists(), p["a1"]

@wf("production-deploy", {"commit": "abc"})
def _(p): assert "a1" in p.results and "sub-agent" in p["a1"].body, p["a1"]  # its code-quality agent is not shipped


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
