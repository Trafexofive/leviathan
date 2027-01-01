#!/usr/bin/env python3
"""Stands in for llama-server when the model is behind a cloud API.

It is the only container with the key and a way out, so the agent that runs
model-written commands gets neither. It answers the few llama-server routes the
race uses, paces requests, retries refusals, and turns the API's token usage
into the `timings` line the recorder reads. Times stay 0: a shared endpoint says
nothing about local speed.

    RELAY_URL    base URL of an OpenAI-compatible API, ending in /v1
    RELAY_MODEL  model id, the same for both modes
    RELAY_KEY    API key
    RELAY_RPM    requests per minute, default 30
    RELAY_EXTRA  JSON merged into every request; null drops a field the API rejects
"""
from __future__ import annotations

import http.client
import json
import os
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

URL = urllib.parse.urlsplit(os.environ.get("RELAY_URL", ""))
MODEL = os.environ.get("RELAY_MODEL", "")
KEY = os.environ.get("RELAY_KEY", "")
GAP = 60 / float(os.environ.get("RELAY_RPM") or 30)
EXTRA = json.loads(os.environ.get("RELAY_EXTRA") or "{}")
LLAMA_ONLY = ("timings_per_token", "chat_template_kwargs", "top_k")
RETRY = (429, 500, 502, 503, 504)
TRIES = 12

pace = threading.Lock()
last = 0.0
problem = ""  # why the API cannot be used, found before the race starts


def wait_turn() -> None:
    global last
    with pace:
        time.sleep(max(0.0, last + GAP - time.monotonic()))
        last = time.monotonic()


def send(body: bytes, tries: int = TRIES) -> tuple[http.client.HTTPConnection, http.client.HTTPResponse]:
    """Retries until the API accepts, so a refusal never counts against a mode."""
    for attempt in range(tries):
        wait_turn()
        kind = http.client.HTTPSConnection if URL.scheme == "https" else http.client.HTTPConnection
        conn = kind(URL.hostname, URL.port, timeout=300)
        pause = min(60, 2 ** attempt)
        try:
            conn.request("POST", URL.path.rstrip("/") + "/chat/completions", body,
                         {"Content-Type": "application/json", "Authorization": f"Bearer {KEY}"})
            r = conn.getresponse()
            if r.status not in RETRY or attempt == tries - 1:
                return conn, r
            after = r.getheader("Retry-After", "")
            pause = min(120, int(after)) if after.isdigit() else pause
            why = f"{r.status} {r.read(200)!r}"
        except (OSError, http.client.HTTPException) as e:
            why = repr(e)
            if attempt == tries - 1:
                raise
        conn.close()
        print(f"retry in {pause}s: {why}", file=sys.stderr, flush=True)
        time.sleep(pause)
    raise AssertionError("unreachable")


def payload(body: dict) -> bytes:
    for k in LLAMA_ONLY:
        body.pop(k, None)
    body |= {"model": MODEL, "stream": True, "stream_options": {"include_usage": True}, **EXTRA}
    return json.dumps({k: v for k, v in body.items() if v is not None}).encode()


def check() -> str:
    """One tiny request with the same fields as the real ones."""
    try:
        conn, r = send(payload({"messages": [{"role": "user", "content": "Say ok."}], "max_tokens": 8,
                                "temperature": 0.6, "top_p": 0.95, "seed": 1}), tries=3)
        text = r.read(4000).decode(errors="replace")
        conn.close()
    except (OSError, http.client.HTTPException) as e:
        return repr(e)
    return "" if r.status == 200 else f"{URL.hostname} answered {r.status} for {MODEL}: {text[:400]}"


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *_):
        pass

    def answer(self, status: int, data: bytes, kind: str = "application/json") -> None:
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if problem:
            return self.answer(500, json.dumps({"error": problem}).encode())
        self.answer(200, json.dumps({"status": "ok", "model_path": MODEL, "build_info": f"cloud, {URL.hostname}",
                                     "default_generation_settings": {"n_ctx": None}}).encode())

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        if "/slots/" in self.path:  # no prompt cache of ours to clear
            return self.answer(200, b"{}")
        try:
            conn, r = send(payload(body))
        except (OSError, http.client.HTTPException) as e:
            return self.answer(502, json.dumps({"error": repr(e)}).encode())
        if r.status != 200:
            self.answer(r.status, r.read())
            return conn.close()
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        for line in r:
            usage = None
            if line.startswith(b"data: {"):
                try:
                    usage = json.loads(line[6:]).get("usage")
                except ValueError:
                    pass
            if usage:
                cached = (usage.get("prompt_tokens_details") or {}).get("cached_tokens") or 0
                chunk = json.loads(line[6:])
                chunk["timings"] = {"cache_n": cached, "prompt_n": usage.get("prompt_tokens", 0) - cached, "prompt_ms": 0,
                                    "predicted_n": usage.get("completion_tokens", 0), "predicted_ms": 0}
                line = b"data: " + json.dumps(chunk).encode() + b"\n"
            self.wfile.write(line)
            self.wfile.flush()
        conn.close()


if __name__ == "__main__":
    problem = check() if URL.hostname and MODEL and KEY else "set RELAY_URL, RELAY_MODEL and RELAY_KEY (or NVIDIA_API_KEY)"
    ThreadingHTTPServer(("0.0.0.0", int(os.environ.get("RELAY_PORT") or 8080)), Handler).serve_forever()
