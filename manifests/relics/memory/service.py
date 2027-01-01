#!/usr/bin/env python3
"""Notes over HTTP: one SQLite file, FTS5, no packages."""
from __future__ import annotations

import json
import os
import re
import sqlite3
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DB = sqlite3.connect(os.environ.get("MEMORY_DB", "/data/memory.db"), check_same_thread=False)
LOCK = threading.Lock()
DB.executescript("""
pragma journal_mode = wal;
create table if not exists note (id integer primary key, space text not null, key text, text text not null, tags text not null, at text not null default (strftime('%Y-%m-%dT%H:%M:%SZ','now')));
create unique index if not exists note_key on note (space, key) where key is not null;
create virtual table if not exists find using fts5 (text, tags, content=note, content_rowid=id, tokenize='porter unicode61');
create trigger if not exists note_in after insert on note begin insert into find (rowid, text, tags) values (new.id, new.text, new.tags); end;
create trigger if not exists note_out after delete on note begin insert into find (find, rowid, text, tags) values ('delete', old.id, old.text, old.tags); end;
""")


class Bad(Exception):
    pass


def number(p: dict, key: str, default: int) -> int:
    try:
        return max(1, min(200, int(p.get(key) or default)))
    except (TypeError, ValueError):
        raise Bad(f"{key} has to be a number") from None


def tags(p: dict) -> list[str]:
    t = p.get("tags") or []
    return [str(x).lower() for x in (re.split(r"[,\s]+", t) if isinstance(t, str) else t) if x]


def row(r) -> dict:
    return {"id": r[0], "space": r[1], "key": r[2], "text": r[3], "tags": r[4].split(), "at": r[5]}


def remember(p: dict) -> dict:
    text = str(p.get("text") or "").strip()
    if not text:
        raise Bad("remember needs text")
    space, key = str(p.get("space") or "default"), p.get("key")
    with LOCK, DB:
        old = DB.execute("delete from note where space = ? and key = ?", (space, key)).rowcount if key else 0
        new = DB.execute("insert into note (space, key, text, tags) values (?, ?, ?, ?)", (space, key, text, " ".join(tags(p)))).lastrowid
    return {"id": new, "replaced": bool(old)}


def recall(p: dict) -> dict:
    words = re.findall(r"\w+", str(p.get("query") or ""))
    if not words:
        raise Bad("recall needs query")
    args: list = [" OR ".join(f'"{w}"' for w in words)]
    sql = "select note.id, space, key, note.text, note.tags, at from find join note on note.id = find.rowid where find match ?"
    if p.get("space"):
        sql += " and space = ?"
        args.append(p["space"])
    for t in tags(p):
        sql += " and ' ' || note.tags || ' ' like ?"
        args.append(f"% {t} %")
    with LOCK:
        hits = DB.execute(sql + " order by bm25(find) limit ?", [*args, number(p, "limit", 8)]).fetchall()
    return {"notes": [row(r) for r in hits]}


def recent(p: dict) -> dict:
    with LOCK:
        hits = DB.execute("select id, space, key, text, tags, at from note where ? is null or space = ? order by id desc limit ?", (p.get("space"), p.get("space"), number(p, "limit", 20))).fetchall()
        total = DB.execute("select count(*) from note").fetchone()[0]
    return {"notes": [row(r) for r in hits], "total": total}


def forget(p: dict) -> dict:
    with LOCK, DB:
        if p.get("id"):
            n = DB.execute("delete from note where id = ?", (p["id"],)).rowcount
        elif p.get("key"):
            n = DB.execute("delete from note where space = ? and key = ?", (p.get("space") or "default", p["key"])).rowcount
        else:
            raise Bad("forget needs id or key")
    if not n:
        raise Bad("no such note")
    return {"forgotten": n}


ROUTES = {"/remember": remember, "/recall": recall, "/recent": recent, "/forget": forget, "/health": lambda _: {"ok": True}}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def answer(self, body: dict):
        url = urllib.parse.urlsplit(self.path)
        body = {**dict(urllib.parse.parse_qsl(url.query)), **body}
        status, out = 404, {"error": f"no endpoint {url.path}; there are {', '.join(ROUTES)}"}
        if url.path in ROUTES:
            try:
                status, out = 200, ROUTES[url.path](body)
            except Bad as e:
                status, out = 400, {"error": str(e)}
            except sqlite3.Error as e:
                status, out = 500, {"error": f"{type(e).__name__}: {e}"}
        data = json.dumps(out, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.answer({})

    def do_POST(self):
        try:
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"{}")
        except ValueError:
            body = None
        self.answer(body if isinstance(body, dict) else {})


if __name__ == "__main__":
    ThreadingHTTPServer((os.environ.get("MEMORY_HOST", "0.0.0.0"), int(os.environ.get("MEMORY_PORT", 8871))), Handler).serve_forever()
