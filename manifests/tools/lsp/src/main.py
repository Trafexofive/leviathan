#!/usr/bin/env python3
"""One question to a language server: start it, open what matters, ask, leave."""
from __future__ import annotations

import hashlib
import json
import os
import queue
import re
import shlex
import shutil
import subprocess
import threading
import time
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, run, tool  # noqa: E402
from urllib.parse import unquote, urlparse  # noqa: E402

SERVERS = {  # extensions: language id, then the first server that is installed
    ".c .h": ("c", ["clangd"]), ".cc .cpp .cxx .hpp .hh .hxx": ("cpp", ["clangd"]),
    ".py": ("python", ["pyright-langserver --stdio", "basedpyright-langserver --stdio", "pylsp", "jedi-language-server"]),
    ".rs": ("rust", ["rust-analyzer"]), ".go": ("go", ["gopls"]),
    ".ts .tsx .js .jsx": ("typescript", ["typescript-language-server --stdio"]),
    ".sh .bash": ("shellscript", ["bash-language-server start"]), ".lua": ("lua", ["lua-language-server"]), ".zig": ("zig", ["zls"]),
}
ROOTS = ("compile_commands.json", ".clangd", "Cargo.toml", "go.mod", "pyrightconfig.json", "pyproject.toml", "package.json", ".git")
SEVERITY = {1: "error", 2: "warning", 3: "info", 4: "hint"}
KINDS = "file module namespace package class method property field constructor enum interface function variable constant string number boolean array object key null enum-member struct event operator type-parameter".split()


class Server:
    def __init__(self, argv: list[str], root: Path, deadline: float):
        self.p = subprocess.Popen(argv, cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.inbox: queue.Queue = queue.Queue()
        self.n, self.deadline, self.found, self.busy = 0, deadline, {}, set()
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        out = self.p.stdout
        while True:
            size = 0
            while (line := out.readline()) not in (b"\r\n", b""):
                if line.lower().startswith(b"content-length:"):
                    size = int(line.split(b":")[1])
            if not size:
                return self.inbox.put(None)
            self.inbox.put(json.loads(out.read(size)))

    def send(self, **m):
        data = json.dumps({"jsonrpc": "2.0", **m}).encode()
        try:
            self.p.stdin.write(b"Content-Length: %d\r\n\r\n" % len(data) + data)
            self.p.stdin.flush()
        except OSError:
            raise Fail("the language server quit") from None

    def step(self, wait: float):
        """Handle one message; an answer comes back, the rest is dealt with here."""
        try:
            m = self.inbox.get(timeout=max(0.01, wait))
        except queue.Empty:
            return None
        if m is None:
            raise Fail("the language server quit")
        if "method" in m and "id" in m:  # it asks us: nothing to configure, everything allowed
            items = (m.get("params") or {}).get("items")
            self.send(id=m["id"], result=[{} for _ in items] if items else None)
        elif m.get("method") == "textDocument/publishDiagnostics":
            self.found[m["params"]["uri"]] = m["params"]["diagnostics"]
        elif m.get("method") == "$/progress":
            token, kind = m["params"]["token"], m["params"]["value"].get("kind")
            (self.busy.discard if kind == "end" else self.busy.add)(token)
        elif "id" in m:
            return m
        return {}

    def ask(self, method: str, params: dict):
        self.n += 1
        self.send(id=self.n, method=method, params=params)
        while (left := self.deadline - time.monotonic()) > 0:
            m = self.step(left)
            if m and m.get("id") == self.n:
                if "error" in m:
                    raise Fail(f"{method}: {m['error'].get('message')}")
                return m.get("result")
        raise Fail(f"no answer to {method} in time; raise timeout for a big project")

    def settle(self, quiet: float = 0.4):
        """Wait until it has stopped indexing."""
        last = time.monotonic()
        while time.monotonic() < self.deadline and (self.busy or time.monotonic() - last < quiet):
            if self.step(0.1) is not None:
                last = time.monotonic()


def pick(file: Path, server: str) -> tuple[str, list[str]]:
    for exts, (lang, known) in SERVERS.items():
        if file.suffix in exts.split():
            for cmd in [server] if server else known:
                if shutil.which(cmd.split()[0]):
                    return lang, cmd.split()
            raise Fail(f"none of these is installed: {', '.join(k.split()[0] for k in known)}")
    raise Fail(f"no language server known for {file.suffix or file.name}")


def from_make(root: Path) -> Path | None:
    """What `make` would compile, as the compile_commands.json clangd wants. Kept in the cache, not in the project."""
    makefile = next((root / n for n in ("GNUmakefile", "makefile", "Makefile") if (root / n).is_file()), None)
    if not makefile:
        return None
    home = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "leviathan/compdb" / hashlib.sha1(str(root).encode()).hexdigest()[:12]
    db = home / "compile_commands.json"
    if db.is_file() and db.stat().st_mtime > max(makefile.stat().st_mtime, time.time() - 86400):
        return home
    rows, seen = [], set()
    for goal in (["all"], []):  # a default goal is often help
        out = run(["make", "-nBk", "--no-print-directory", *goal], cwd=str(root), ok=None, timeout=30).stdout.replace("\\\n", " ")
        for line in out.splitlines():
            for cmd in re.split(r"&&|;", line):
                try:
                    words = shlex.split(cmd)
                except ValueError:
                    continue
                if len(words) > 2 and re.fullmatch(r"(.*/)?(ccache|(\w+-)*(cc|c\+\+|gcc|g\+\+|clang|clang\+\+)(-\d+)?)", words[0]):
                    for src in (w for w in words[1:] if re.search(r"\.(c|cc|cpp|cxx)$", w) and w not in seen and (root / w).is_file()):
                        seen.add(src)
                        rows.append({"directory": str(root), "file": src, "arguments": words})
        if rows:
            break
    if not rows:
        return None
    home.mkdir(parents=True, exist_ok=True)
    db.write_text(json.dumps(rows))
    return home


def to_path(uri: str) -> Path:
    return Path(unquote(urlparse(uri).path))


@tool
def main(op: str, file: str, symbol: str = "", line: int = 0, new_name: str = "", apply: bool = False, partial: bool = False, server: str = "", limit: int = 60, timeout: int = 60):
    src = Path(file).resolve()
    if not src.is_file():
        raise Fail(f"no such file: {file}")
    lang, argv = pick(src, server)
    root = next((d for mark in ROOTS for d in src.parents if (d / mark).exists()), src.parent)
    known = argv[0] != "clangd" or any((root / d / "compile_commands.json").exists() for d in (".", "build"))
    if not known and (made := from_make(root)):
        argv, known = [*argv, f"--compile-commands-dir={made}"], True
    lines = src.read_text(errors="replace").splitlines()
    here = os.getcwd()
    show = lambda p: os.path.relpath(p, here) if str(p).startswith(here + "/") else str(p)
    text_of = lambda p, n: (p.read_text(errors="replace").splitlines() + [""] * (n + 1))[n].strip()[:200] if p.is_file() else ""

    def spot() -> dict:
        """Names are easy to give, columns are not."""
        word = re.compile(rf"(?<!\w){re.escape(symbol)}(?!\w)")
        for i in [line - 1] if line else range(len(lines)):
            if 0 <= i < len(lines) and (m := word.search(lines[i]) if symbol else re.search(r"\w", lines[i])):
                return {"line": i, "character": len(lines[i][:m.start()].encode("utf-16-le")) // 2}
        raise Fail(f"{symbol or 'nothing'} is not on line {line}" if line else f"{symbol} is not in {file}")

    def places(found) -> dict:
        found = [found] if isinstance(found, dict) else found or []
        out = []
        for f in found:
            at, r = to_path(f.get("uri") or f["targetUri"]), f.get("range") or f["targetSelectionRange"]
            out.append({"file": show(at), "line": r["start"]["line"] + 1, "text": text_of(at, r["start"]["line"])})
        out.sort(key=lambda o: (o["file"], o["line"]))
        return {"count": len(out), "places": out[:limit]}

    needs_name = {"definition", "references", "hover", "rename", "implementation"}
    if op not in needs_name | {"diagnostics", "symbols"}:
        raise Fail(f"no op {op}; known: diagnostics, symbols, {', '.join(sorted(needs_name))}")
    at = spot() if op in needs_name else None
    if at and not symbol:
        symbol = re.match(r"\w+", lines[at["line"]][at["character"]:])[0]

    s = Server(argv, root, time.monotonic() + timeout)
    try:
        s.ask("initialize", {"processId": os.getpid(), "rootUri": root.as_uri(), "workspaceFolders": [{"uri": root.as_uri(), "name": root.name}],
                             "capabilities": {"window": {"workDoneProgress": True}, "workspace": {"configuration": True, "workspaceFolders": True, "workspaceEdit": {"documentChanges": True}},
                                              "textDocument": {"documentSymbol": {"hierarchicalDocumentSymbolSupport": True}, "hover": {"contentFormat": ["plaintext", "markdown"]}, "publishDiagnostics": {}, "rename": {}}}})
        s.send(method="initialized", params={})
        # A server without an index knows only open files: open those that say the name.
        files, named = [src], []
        if op in ("references", "rename", "implementation", "definition"):
            same = [f"*{e}" for exts in SERVERS for e in exts.split() if SERVERS[exts][1] == next(v[1] for k, v in SERVERS.items() if src.suffix in k.split())]
            hits = run(["grep", "-rlwF", "--exclude-dir=.git", "--exclude-dir=node_modules", "--exclude-dir=build", "--exclude-dir=target", *[f"--include={g}" for g in same], "-e", symbol, str(root)], ok=None, timeout=20).stdout.split("\n")
            named = [Path(h) for h in hits if h]
            files += [f for f in named if f != src][:40]
        for f in files:
            s.send(method="textDocument/didOpen", params={"textDocument": {"uri": f.as_uri(), "languageId": lang, "version": 1, "text": f.read_text(errors="replace")}})
        doc = {"textDocument": {"uri": src.as_uri()}}
        if op != "symbols":
            due = {f.as_uri() for f in (files if op in ("references", "rename") else [src])}  # it knows a file once it has reported on it
            while time.monotonic() < s.deadline and not due <= s.found.keys():
                s.step(0.2)
            s.settle(1.0 if op == "diagnostics" else 0.3)
        out: dict = {"server": argv[0], "root": str(root)}
        if op == "diagnostics":
            rows = [{"line": d["range"]["start"]["line"] + 1, "severity": SEVERITY.get(d.get("severity", 1)), "message": d["message"], "code": d.get("code"), "text": text_of(src, d["range"]["start"]["line"])} for d in s.found.get(src.as_uri(), [])]
            return {**out, "count": len(rows), "errors": sum(r["severity"] == "error" for r in rows), "diagnostics": sorted(rows, key=lambda r: r["line"])[:limit]}
        if op == "symbols":
            rows = []

            def walk(items, inside=""):
                for i in items or []:
                    r = i.get("range") or i["location"]["range"]
                    rows.append({"name": inside + i["name"], "kind": KINDS[i["kind"] - 1], "line": r["start"]["line"] + 1, "to": r["end"]["line"] + 1, **({"detail": i["detail"]} if i.get("detail") else {})})
                    walk(i.get("children"), inside + i["name"] + ".")
            walk(s.ask("textDocument/documentSymbol", doc))
            return {**out, "count": len(rows), "symbols": rows[:limit]}
        pos = {**doc, "position": at}

        def missed(seen: set[Path]) -> dict:
            """Files that say the name and that the server did not count: another thing, a comment, or its blind spot."""
            rest = sorted(show(f) for f in named if f not in seen)
            why = {} if known else {"hint": "no compile_commands.json and no Makefile that says how: clangd guesses, and headers can go missing. -DCMAKE_EXPORT_COMPILE_COMMANDS=ON makes one"}
            return {"also_named_in": rest[:20], **why} if rest else {}
        if op == "hover":
            c = (s.ask("textDocument/hover", pos) or {}).get("contents") or ""
            c = c if isinstance(c, list) else [c]
            return {**out, "symbol": symbol, "text": "\n".join(x if isinstance(x, str) else x["value"] for x in c)[:3000]}
        if op != "rename":
            extra = {"context": {"includeDeclaration": True}} if op == "references" else {}
            got = places(s.ask(f"textDocument/{op}", {**pos, **extra}))
            return {**out, "symbol": symbol, **got, **(missed({Path(r["file"]).resolve() for r in got["places"]}) if op == "references" and got["count"] <= limit else {})}
        if not new_name:
            raise Fail("rename needs new_name")
        edit = s.ask("textDocument/rename", {**pos, "newName": new_name}) or {}
        todo = {to_path(d["textDocument"]["uri"]): d["edits"] for d in edit.get("documentChanges", []) if "textDocument" in d} or {to_path(u): e for u, e in (edit.get("changes") or {}).items()}
        if not todo:
            raise Fail(f"the server would rename nothing for {symbol}")
        gap = missed({f.resolve() for f in todo})
        if apply and gap and not partial:
            raise Fail(f"nothing renamed: {symbol} is also in files the server would leave alone. Look at them, then pass partial: true if they are fine", would_change=sorted(show(f) for f in todo), **gap)
        for f, edits in todo.items() if apply else ():
            rows = f.read_text().splitlines(keepends=True)
            for e in sorted(edits, key=lambda e: (e["range"]["start"]["line"], e["range"]["start"]["character"]), reverse=True):
                a, b = e["range"]["start"], e["range"]["end"]
                cut = lambda r, n: len(r.encode("utf-16-le")[:2 * n].decode("utf-16-le"))
                first, last = rows[a["line"]], rows[b["line"]]
                rows[a["line"]:b["line"] + 1] = [first[:cut(first, a["character"])] + e["newText"] + last[cut(last, b["character"]):]]
            f.write_text("".join(rows))
        return {**out, "symbol": symbol, "new_name": new_name, "applied": apply, "files": {show(f): sorted({e["range"]["start"]["line"] + 1 for e in es}) for f, es in todo.items()}, **gap}
    finally:
        s.p.kill()
