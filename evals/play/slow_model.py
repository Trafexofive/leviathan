#!/usr/bin/env python3
"""A slow scripted model that speaks the OpenAI chat API. No key, no GPU.

    python3 evals/play/slow_model.py 8701            then, in another shell:
    LLAMACPP_BASE_URL=http://127.0.0.1:8701/v1 ./leviathan -m AGENT
                         (AGENT: any manifest with provider llamacpp, model local)

What you type says what it does. The last directive in the chat wins:

    [[think:20 tea]]     silent for 20 s, then "thought about tea"
    [[slow:40 tea]]      40 words, one every 0.25 s: tea0 tea1 ... "done tea"
    [[tool:sleep 9; ls]] runs the command with exec, then repeats its output
    [[loop:5 sleep 1]]   5 steps, each runs the command (%i is the step)
    [[ask:Deploy?]]      an ask card with two options, then says what you picked
                         ("Deploy? after 3" waits 3 s before it asks)
    [[write:5 a.txt x]]  5 steps, each writes the file with fs_write
    [[login]]            asks for a secret, then uses it in a command that fails
    [[limited:6]]        says "429, come back in 6 s" to everybody for 6 s, once
    [[cards]]            one call of every builtin, so every kind of card shows
    [[question:ranker]]  that type of ask card (choice, multi_choice, ranker, confirm,
                         type_confirm, text, textarea, number, kv, secret; "chain" is five)
    anything else        "quick answer"
"""
from __future__ import annotations

import json
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

D = re.compile(r"\[\[(slow|tool|loop|ask|quick|think|cards|question|write|limited|login)(?::([^\]]*))?\]\]")


CARDS = [
    ("fs_write", {"path": "app.py", "content": "import os\n\ndef load(path):\n    return open(path).read()\n\ndef main():\n    print(load(\"x\"))\n\nmain()\n"}),
    ("fs_write", {"path": "app.py", "old_text": "    return open(path).read()", "new_text": "    with open(path) as f:\n        return f.read()"}),
    ("fs_read", {"path": "app.py", "offset": 3, "limit": 4}),
    ("fs_read", {"path": "gone.py"}),
    ("grep", {"pattern": "load", "path": "."}),
    ("tree", {"path": "."}),
    ("list", {"path": "."}),
    ("squeezer", {"path": "."}),
    ("json", {"data": {"a": [1, {"b": 7}]}, "path": "a.1.b"}),
    ("sleep", {"ms": 20, "reason": "a short wait"}),
    ("artifact", {"key": "report", "content": "# Report\n\nFirst draft.\n"}),
    ("artifact", {"key": "report", "content": "# Report\n\nAll good.\n\n- one\n- two\n"}),
    ("exec", {"command": "echo building; echo 'app.py:4: error: bad indent'; exit 2"}),
    ("exec", {"command": "seq 1 200"}),
    ("exec", {"command": "for i in $(seq 1 600); do echo tick $i; sleep 1; done", "background": True}),
]


def question(kind: str) -> dict:
    opts = [{"value": "staging", "label": "Staging", "description": "same data, no users"},
            {"value": "production", "label": "Production", "description": "real users"}, "Nowhere"]
    def card(t, i="q"):
        c = {"id": i, "type": t, "title": f"A {t} question"}
        if t in ("choice", "multi_choice", "ranker"): c["options"] = opts
        if t == "type_confirm": c["confirmWord"] = "DELETE"
        if t == "number": c |= {"numberMin": 1, "numberMax": 99, "defaultValue": 8}
        return c
    kinds = ["text", "multi_choice", "number", "confirm", "choice"] if kind == "chain" else [kind or "choice"]
    return {"title": "Before I go on", "message": "The build is green on both.", "cards": [card(t, f"q{i}") for i, t in enumerate(kinds)]}


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    def log_message(self, *_): pass
    def do_GET(self):
        d = json.dumps({"data": [{"id": "local", "meta": {"n_ctx": 32768}}]}).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json"); self.end_headers(); self.wfile.write(d)
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        text = "\n".join(m["content"] for m in body["messages"] if m["role"] != "system" and isinstance(m.get("content"), str))
        ms = list(D.finditer(text))
        kind, arg, after = ("quick", "", "") if not ms else (ms[-1][1], ms[-1][2] or "", text[ms[-1].end():])
        done = len(set(re.findall(r'<result id="(\w+)"', after)))
        self.server.asked.append((kind, arg, time.time()))
        if kind == "limited" and arg not in self.server.limits:
            self.server.limits.add(arg); self.server.closed_until = time.time() + float(arg.split()[0])
        left = self.server.closed_until - time.time()
        if left > 0:
            self.server.refused.append((kind, arg, time.time()))
            d = json.dumps({"error": {"message": "slow down"}}).encode()
            self.send_response(429); self.send_header("Retry-After", str(int(left) + 1)); self.send_header("Content-Length", str(len(d))); self.end_headers(); self.wfile.write(d)
            return
        self.send_response(200); self.send_header("Content-Type", "text/event-stream"); self.end_headers()
        def tok(s):
            self.wfile.write(("data: " + json.dumps({"choices": [{"delta": {"content": s}}]}) + "\n\n").encode()); self.wfile.flush()
        final = lambda s: '<response final="true">' + s + "</response>"
        uid = f"k{int(time.time()*1000)%1000000}"
        try:
            if kind == "slow":
                n, _, tag = arg.partition(" ")
                tok('<response final="true">')
                for i in range(int(n)):
                    tok(f"{tag}{i} "); time.sleep(.25)
                tok(f"done {tag}</response>")
            elif kind == "think":
                n, _, tag = arg.partition(" "); time.sleep(float(n)); tok(final(f"thought about {tag}"))
            elif kind == "tool" and not done:
                tok(f'<action type="tool" name="exec" id="{uid}">' + json.dumps({"command": arg}) + "</action>")
            elif kind == "tool":
                r = re.findall(r"<result [^>]*>(.*?)</result>", after, re.S)
                time.sleep(.2); tok(final("tool said: " + " ".join((r[-1] if r else "nothing").split())[:200]))
            elif kind == "loop":
                n, _, cmd = arg.partition(" ")
                if done < int(n): tok(f'<action type="tool" name="exec" id="{uid}">' + json.dumps({"command": cmd.replace("%i", str(done))}) + "</action>")
                else: tok(final(f"loop finished after {done}"))
            elif kind == "cards" and not done:
                for i, (name, args) in enumerate(CARDS):
                    tok(f'<action type="tool" name="{name}" id="c{i + 1}">' + json.dumps(args) + "</action>")
            elif kind == "question" and not done:
                tok(f'<action type="tool" name="ask_tool" id="{uid}">' + json.dumps(question(arg)) + "</action>")
            elif kind == "login":
                if done == 0: tok(f'<action type="tool" name="ask_tool" id="{uid}">' + json.dumps({"title": "Log in", "cards": [{"id": "token", "type": "secret", "title": "Your token"}]}) + "</action>")
                elif done == 1: tok(f'<action type="tool" name="exec" id="{uid}">' + json.dumps({"command": "printf '%s' '{{secret:token}}' | wc -c; echo \"sent {{secret:token}}\"; exit 3"}) + "</action>")
                else: tok(final("logged in"))
            elif kind in ("cards", "question"):
                tok(final("that was all"))
            elif kind == "write":
                n, _, rest = arg.partition(" "); name, _, what = rest.partition(" ")
                time.sleep(.4)
                if done < int(n): tok(f'<action type="tool" name="fs_write" id="{uid}">' + json.dumps({"path": name, "content": f"{what} {done}"}) + "</action>")
                else: tok(final(f"wrote {name}"))
            elif kind == "ask" and not done:
                arg, _, wait = arg.partition(" after ")
                time.sleep(float(wait or 0))
                tok(f'<action type="tool" name="ask_tool" id="{uid}">' + json.dumps({"title": arg or "Pick", "cards": [{"id": "env", "type": "single_select", "title": arg or "Pick", "options": ["alpha", "beta"]}]}) + "</action>")
            elif kind == "ask":
                r = re.findall(r"<result [^>]*>(.*?)</result>", after, re.S)
                tok(final("you picked: " + " ".join((r[-1] if r else "nothing").split())[:200]))
            else:
                time.sleep(.2); tok(final("quick answer"))
            self.wfile.write(("data: " + json.dumps({"choices": [{"delta": {}, "finish_reason": "stop"}], "usage": {"prompt_tokens": len(text)//4, "completion_tokens": 20, "total_tokens": len(text)//4+20}}) + "\n\ndata: [DONE]\n\n").encode())
        except (BrokenPipeError, ConnectionResetError):
            self.server.hung_up.append((kind, arg))


class SlowModel(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64

    def __init__(self, port: int = 0):
        super().__init__(("127.0.0.1", port), H)
        self.asked: list = []
        self.hung_up: list = []
        self.refused: list = []
        self.limits: set = set()
        self.closed_until = 0.0


if __name__ == "__main__":
    SlowModel(int(sys.argv[1]) if len(sys.argv) > 1 else 8701).serve_forever()
