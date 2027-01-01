#!/usr/bin/env python3
"""A tiny RESP client."""
from __future__ import annotations

import os
import socket
import sys
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


READS = set("get mget strlen getrange exists type ttl pttl object hget hgetall hmget hlen hkeys hscan lrange llen lindex smembers scard sismember sscan zrange zrangebyscore zcard zscore zscan scan info dbsize memory xrange xrevrange xlen xinfo pfcount bitcount getbit randomkey time ping slowlog client latency".split())


class Redis:
    def __init__(self, host: str, port: int, password: str | None, user: str | None, db: int):
        self.sock = socket.create_connection((host, port), timeout=5)
        self.file = self.sock.makefile("rb")
        if password:
            self("AUTH", *([user] if user else []), password)
        if db:
            self("SELECT", db)

    def __call__(self, *words):
        raw = [str(w).encode() for w in words]
        self.sock.sendall(b"*%d\r\n" % len(raw) + b"".join(b"$%d\r\n%s\r\n" % (len(w), w) for w in raw))
        return self.read()

    def read(self):
        line = self.file.readline()
        if not line:
            raise Fail("the server closed the connection")
        kind, rest = line[:1], line[1:-2]
        if kind == b"-":
            raise Fail(rest.decode(errors="replace"))
        if kind == b":":
            return int(rest)
        if kind == b"$":
            n = int(rest)
            return None if n < 0 else self.file.read(n + 2)[:-2].decode(errors="replace")
        if kind == b"*":
            return None if int(rest) < 0 else [self.read() for _ in range(int(rest))]
        return rest.decode(errors="replace")


@tool
def main(command: list = (), pattern: str = "*", host: str = "", port: int = 6379, db: int = 0, limit: int = 50, write: bool = False):
    password = user = None
    if not host:
        url = urllib.parse.urlsplit(os.environ.get("REDIS_URL", "redis://127.0.0.1:6379"))
        host, port, password, user = url.hostname or "127.0.0.1", url.port or 6379, url.password, url.username
        db = db or int(url.path.strip("/") or 0)
    r = Redis(host, port, password, user, db)
    if command:
        verb = str(command[0]).lower()
        if verb == "keys":
            raise Fail("KEYS blocks the server; leave command empty and use pattern")
        sub = str(command[1]).lower() if len(command) > 1 else ""
        if not write and (verb not in READS or (verb, sub) in {("client", "kill"), ("slowlog", "reset"), ("latency", "reset"), ("memory", "purge"), ("client", "pause")}):
            raise Fail(f"{verb} can change data; pass write true")
        reply = r(*command)
        cut = isinstance(reply, list) and len(reply) > limit
        return {"reply": reply[:limit] if cut else reply, **({"total": len(reply)} if cut else {})}
    info = dict(l.split(":", 1) for l in r("INFO").splitlines() if ":" in l)
    cursor, names = "0", []
    for _ in range(200):
        cursor, page = r("SCAN", cursor, "MATCH", pattern, "COUNT", 500)
        names += page
        if cursor == "0" or len(names) >= limit:
            break
    keys = []
    for k in sorted(names)[:limit]:
        keys.append({"key": k, "type": r("TYPE", k), "ttl": r("TTL", k), "bytes": r("MEMORY", "USAGE", k)})
    return {"server": {k: info.get(k) for k in ("redis_version", "used_memory_human", "maxmemory_human", "maxmemory_policy", "connected_clients", "evicted_keys", "rdb_last_bgsave_status")}, "dbsize": r("DBSIZE"), "keys": keys}
