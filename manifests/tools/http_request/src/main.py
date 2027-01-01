#!/usr/bin/env python3
"""http.client with timings."""
from __future__ import annotations

import http.client
import json
import socket
import ssl
import sys
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, head, tool  # noqa: E402


def send(url: str, method: str, headers: dict, data: bytes | None, timeout: int) -> tuple[dict, bytes]:
    u = urllib.parse.urlsplit(url)
    if u.scheme not in ("http", "https") or not u.hostname:
        raise Fail("url has to start with http:// or https://")
    start = time.perf_counter()
    ms = lambda: round((time.perf_counter() - start) * 1000, 1)
    port = u.port or (443 if u.scheme == "https" else 80)
    sock = socket.create_connection((u.hostname, port), timeout)
    out: dict = {"url": url, "peer": sock.getpeername()[0], "connect_ms": ms()}
    if u.scheme == "https":
        sock = ssl.create_default_context().wrap_socket(sock, server_hostname=u.hostname)
        out |= {"tls_ms": ms(), "tls": sock.version(), "certificate_ends": sock.getpeercert()["notAfter"]}
    con = http.client.HTTPConnection(u.hostname, port, timeout=timeout)
    con.sock = sock
    con.request(method, urllib.parse.urlunsplit(("", "", u.path or "/", u.query, "")), data, {"User-Agent": "leviathan", "Accept": "*/*", "Host": u.netloc.rpartition("@")[2], **headers})
    r = con.getresponse()
    out |= {"status": r.status, "reason": r.reason, "first_byte_ms": ms(), "headers": {k.lower(): v for k, v in r.getheaders() if k.lower() != "set-cookie"}}
    raw = r.read(8 << 20)
    out |= {"total_ms": ms(), "bytes": len(raw)}
    con.close()
    return out, raw


@tool
def main(url: str, method: str = "GET", headers: dict = {}, json_: object = None, body: str = "", follow: bool = False, timeout_sec: int = 20, max_chars: int = 20000):  # noqa: B006
    data = json.dumps(json_).encode() if json_ is not None else body.encode() if body else None
    if json_ is not None:
        headers = {"Content-Type": "application/json", **headers}
    hops = []
    for _ in range(6):
        out, raw = send(url, method, headers, data, timeout_sec)
        where = out["headers"].get("location")
        if not (follow and where and out["status"] in (301, 302, 303, 307, 308)):
            break
        hops.append(f"{out['status']} {url}")
        target = urllib.parse.urljoin(url, where)
        if urllib.parse.urlsplit(target).netloc != urllib.parse.urlsplit(url).netloc:
            headers = {k: v for k, v in headers.items() if k.lower() not in ("authorization", "cookie")}
        url = target
        if out["status"] == 303 or out["status"] in (301, 302) and method == "POST":
            method, data = "GET", None
    if hops:
        out["redirects"] = hops
    text = raw.decode(errors="replace")
    try:
        if len(text) > max_chars:
            raise ValueError
        out["json"] = json.loads(text)
    except ValueError:
        out["text"] = head(text, max_chars) if "\0" not in text[:1000] else f"<{len(raw)} bytes of binary>"
    return out
