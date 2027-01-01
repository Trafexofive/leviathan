#!/usr/bin/env python3
"""Any MCP server as a tool: what it offers, and one call to it."""
from __future__ import annotations

import json
import os
import re
import select
import subprocess
import time
import urllib.error
import urllib.request
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tail, tool  # noqa: E402

VERSION = "2025-06-18"


def servers() -> dict:
    """mcpServers as Claude Code, Cursor and others write it; the nearest file wins."""
    home = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    found: dict = {}
    for f in [home / "leviathan/mcp.json", *[d / n for d in reversed([Path.cwd(), *Path.cwd().parents]) for n in (".mcp.json", ".leviathan/mcp.json")]]:
        if f.is_file():
            try:
                for name, s in json.loads(f.read_text()).get("mcpServers", {}).items():
                    found[name] = {**s, "_from": str(f)}
            except (json.JSONDecodeError, AttributeError) as e:
                raise Fail(f"{f} is not readable: {e}") from None
    return found


def filled(v):
    if isinstance(v, str):
        return re.sub(r"\$\{(\w+)(?::-([^}]*))?\}", lambda m: os.environ.get(m[1]) or m[2] or "", v)
    return [filled(x) for x in v] if isinstance(v, list) else {k: filled(x) for k, x in v.items()} if isinstance(v, dict) else v


class Stdio:
    def __init__(self, s: dict, timeout: float):
        self.end, self.buf = time.monotonic() + timeout, b""
        try:
            self.p = subprocess.Popen([s["command"], *s.get("args", [])], env={**os.environ, **s.get("env", {})}, cwd=s.get("cwd"), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except OSError as e:
            raise Fail(f"{s['command']} does not start: {e.strerror}") from None

    def post(self, m: dict) -> dict | None:
        try:
            self.p.stdin.write(json.dumps(m).encode() + b"\n")
            self.p.stdin.flush()
        except OSError:
            self.quit()
        while "id" in m:
            while b"\n" not in self.buf:
                left = self.end - time.monotonic()
                if left <= 0 or not select.select([self.p.stdout], [], [], left)[0]:
                    raise Fail(f"no answer to {m['method']} in time")
                chunk = os.read(self.p.stdout.fileno(), 65536)
                if not chunk:
                    self.quit()
                self.buf += chunk
            line, self.buf = self.buf.split(b"\n", 1)
            try:
                got = json.loads(line)
            except json.JSONDecodeError:
                continue  # a server that logs to stdout
            if got.get("id") == m["id"] and "method" not in got:
                return got
            if "method" in got and "id" in got:  # it wants sampling or roots: we have none
                self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": got["id"], "error": {"code": -32601, "message": "not supported"}}).encode() + b"\n")
                self.p.stdin.flush()

    def quit(self):
        self.p.kill()
        raise Fail("the server quit: " + (tail(self.p.stderr.read().decode(errors="replace"), 800) or "it said nothing"))

    def close(self):
        self.p.stdin.close()
        try:
            self.p.wait(2)
        except subprocess.TimeoutExpired:
            self.p.kill()


class Http:
    def __init__(self, s: dict, timeout: float):
        self.url, self.timeout, self.headers = s["url"], timeout, {**s.get("headers", {}), "MCP-Protocol-Version": VERSION}

    def post(self, m: dict) -> dict | None:
        req = urllib.request.Request(self.url, json.dumps(m).encode(), {"Content-Type": "application/json", "Accept": "application/json, text/event-stream", "User-Agent": "leviathan", **self.headers})
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as r:
                if sid := r.headers.get("Mcp-Session-Id"):
                    self.headers["Mcp-Session-Id"] = sid
                if "event-stream" not in r.headers.get("Content-Type", ""):
                    text = r.read()
                    return json.loads(text) if text.strip() else None
                data = []
                for raw in r:
                    line = raw.decode().rstrip("\r\n")
                    if line.startswith("data:"):
                        data.append(line[5:].strip())
                    elif not line and data:
                        got, data = json.loads("\n".join(data)), []
                        if got.get("id") == m.get("id") and "method" not in got:
                            return got
        except urllib.error.HTTPError as e:
            raise Fail(f"HTTP {e.code}: {tail(e.read().decode(errors='replace'), 500)}") from None
        except urllib.error.URLError as e:
            raise Fail(f"cannot reach {self.url}: {e.reason}") from None
        if "id" in m:
            raise Fail(f"no answer to {m['method']}")

    def close(self):
        pass


@tool
def main(op: str = "servers", server: str = "", name: str = "", arguments: dict = {}, timeout: int = 60, max_chars: int = 20000):
    known = servers()
    if op == "servers":
        return {"servers": {n: {"runs": " ".join([s["command"], *s.get("args", [])]) if "command" in s else s.get("url"), "from": s["_from"]} for n, s in known.items()},
                **({} if known else {"hint": "no .mcp.json here; it looks like {\"mcpServers\": {\"name\": {\"command\": \"…\", \"args\": []}}}"})}
    if not server and len(known) == 1:
        server = next(iter(known))
    if server not in known:
        raise Fail(f"no server {server or 'named'}", known=sorted(known))
    s = filled(known[server])
    link = Stdio(s, timeout) if "command" in s else Http(s, timeout)
    n = 0

    def ask(method: str, **params):
        nonlocal n
        n += 1
        got = link.post({"jsonrpc": "2.0", "id": n, "method": method, "params": params})
        if "error" in got:
            raise Fail(f"{method}: {got['error'].get('message')}")
        return got["result"]

    def every(method: str, key: str) -> list:
        rows, page = [], {}
        while True:
            got = ask(method, **page)
            rows += got.get(key, [])
            if not got.get("nextCursor"):
                return rows
            page = {"cursor": got["nextCursor"]}

    try:
        hello = ask("initialize", protocolVersion=VERSION, capabilities={}, clientInfo={"name": "leviathan", "version": "1"})
        link.post({"jsonrpc": "2.0", "method": "notifications/initialized"})
        if op == "tools":
            rows = every("tools/list", "tools")
            if name:
                full = [t for t in rows if t["name"] == name]
                if not full:
                    raise Fail(f"{server} has no tool {name}", known=[t["name"] for t in rows])
                return {"tool": full[0]}
            brief = lambda t: {"name": t["name"], "what": (t.get("description") or "").strip().split("\n")[0][:160], "takes": [p + ("" if p in t["inputSchema"].get("required", []) else "?") for p in t["inputSchema"].get("properties", {})]}
            return {"server": hello.get("serverInfo", {}).get("name"), **({"instructions": hello["instructions"][:1500]} if hello.get("instructions") else {}), "tools": [brief(t) for t in rows]}
        if op == "call":
            got = ask("tools/call", name=name, arguments=arguments)
            text = "\n".join(c["text"] if c["type"] == "text" else c["resource"].get("text", "") if c["type"] == "resource" else f"[{c['type']} {c.get('mimeType', '')}]" for c in got.get("content", []))
            out = {"text": tail(text, max_chars), **({"data": got["structuredContent"]} if got.get("structuredContent") and not text else {})}
            if got.get("isError"):
                raise Fail(text[:4000] or f"{name} failed")
            return out
        if op == "resources":
            return {"resources": [{k: r[k] for k in ("uri", "name", "description") if r.get(k)} for r in every("resources/list", "resources")]}
        if op == "read":
            return {"text": tail("\n".join(c.get("text", "[binary]") for c in ask("resources/read", uri=name)["contents"]), max_chars)}
        raise Fail(f"no op {op}; known: servers, tools, call, resources, read")
    finally:
        link.close()
