#!/usr/bin/env python3
"""Offline server security smoke: bind/auth/version/CORS-origin gate/body cap."""
import json, os, subprocess, sys, time, urllib.request, urllib.error

BIN = os.environ.get("LEVIATHAN_SERVER_BIN", "./leviathan-server")
PORT = int(os.environ.get("LEVIATHAN_TEST_PORT", "18123"))
BASE = f"http://127.0.0.1:{PORT}"
KEY = "testkey-smoke"

def req(method, path, headers=None, data=None, timeout=15):
    h = dict(headers or {})
    if isinstance(data, str): data = data.encode()
    r = urllib.request.Request(BASE + path, data=data, headers=h, method=method)
    try:
        with urllib.request.urlopen(r, timeout=timeout) as resp:
            return resp.status, dict(resp.headers), resp.read()
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), e.read()

def check(cond, msg):
    print(("ok    " if cond else "FAIL  ") + msg)
    if not cond: raise SystemExit(1)

env = dict(os.environ)
env["LEVIATHAN_CORS_ORIGINS"] = "http://allowed.test,*"
p = subprocess.Popen([BIN, "--host", "127.0.0.1", "--port", str(PORT), "--api-key", KEY],
                     env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    ready = False
    for _ in range(80):
        try:
            st, _, _ = req("GET", "/health", timeout=1)
            if st == 200: ready = True; break
        except Exception:
            time.sleep(0.1)
    check(ready, "server boots on loopback")
    st, hdr, body = req("GET", "/health")
    j = json.loads(body)
    check(st == 200 and j.get("version") == "leviathan-3.1.0", "health reports 3.1.0")
    st, _, _ = req("GET", "/api/v1/self")
    check(st == 401, "self requires token")
    st, _, b = req("GET", "/api/v1/self", {"Authorization": f"Bearer {KEY}"})
    check(st == 200 and json.loads(b).get("version") == "leviathan-3.1.0", "self with bearer ok")
    st, _, _ = req("GET", "/api/v1/self", {"Authorization": f"Bearer {KEY}", "Origin": "https://evil.test"})
    check(st == 403, "cross-origin evil request rejected even with token")
    st, hdr, _ = req("GET", "/api/v1/self", {"Authorization": f"Bearer {KEY}", "Origin": "http://allowed.test"})
    check(st == 200 and hdr.get("Access-Control-Allow-Origin") == "http://allowed.test",
          "allowed origin gets reflected ACAO")
    st, _, _ = req("OPTIONS", "/api/v1/self", {"Origin": "https://evil.test"})
    check(st == 403, "preflight evil origin rejected")
    st, hdr, _ = req("OPTIONS", "/api/v1/self", {"Origin": "http://allowed.test"})
    check(st == 204 and hdr.get("Access-Control-Allow-Origin") == "http://allowed.test",
          "preflight allowed origin 204")
    huge = "{" + "\"x\":\"" + ("a" * (5 * 1024 * 1024)) + "\"}"
    st, _, _ = req("POST", "/api/v1/agents", {"Authorization": f"Bearer {KEY}", "Content-Type": "application/json"}, huge)
    check(st in (400, 413), f"oversized body rejected/failed early (HTTP {st})")
    print("SERVER SECURITY SMOKE PASS")
finally:
    p.terminate()
    try: p.wait(timeout=5)
    except Exception: p.kill()
