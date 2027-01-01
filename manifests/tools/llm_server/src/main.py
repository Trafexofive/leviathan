#!/usr/bin/env python3
"""llama-server, from the outside."""
from __future__ import annotations

import json
import os
import random
import sys
import urllib.error
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


@tool
def main(op: str = "status", text: str = "", file: str = "", prompt_tokens: int = 1000, new_tokens: int = 100, url: str = ""):
    base = (url or os.environ.get("LLAMACPP_BASE_URL") or "http://127.0.0.1:8080").rstrip("/").removesuffix("/v1")

    def ask(path: str, body: dict | None = None):
        req = urllib.request.Request(base + path, json.dumps(body).encode() if body is not None else None, {"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=170 if body else 5) as r:
                return json.load(r)
        except urllib.error.HTTPError as e:
            if e.code == 503:
                raise Fail(f"{base} is still loading the model") from None
            return None
        except (urllib.error.URLError, TimeoutError) as e:
            raise Fail(f"no llama-server at {base}: {getattr(e, 'reason', e)}") from None
        except ValueError:
            raise Fail(f"{base} does not answer like llama-server") from None

    if op == "tokenize":
        body = Path(file).read_text(errors="replace") if file else text
        got = ask("/tokenize", {"content": body})
        if got is None:
            raise Fail(f"{base} has no /tokenize")
        n = len(got["tokens"])
        return {"tokens": n, "characters": len(body), "characters_per_token": round(len(body) / n, 2) if n else None}
    if op == "bench":
        words = " ".join(random.choice(("red", "blue", "stone", "river", "seven", "light", "metal", "north")) + str(random.randrange(100)) for _ in range(max(1, prompt_tokens // 3)))
        got = ask("/completion", {"prompt": words, "n_predict": new_tokens, "ignore_eos": True, "cache_prompt": False})
        t = (got or {}).get("timings")
        if not t:
            raise Fail(f"{base} did not return timings")
        return {"prompt_tokens": t["prompt_n"], "prompt_per_second": round(t["prompt_per_second"], 1), "new_tokens": t["predicted_n"], "new_per_second": round(t["predicted_per_second"], 1)}
    health = ask("/health")
    props = ask("/props") or {}
    slots = ask("/slots") or []
    made = props.get("default_generation_settings", {})
    return {"url": base, "health": (health or {}).get("status"), "model": os.path.basename(props.get("model_path", "")) or None, "slots": props.get("total_slots"), "ctx_per_slot": made.get("n_ctx"), "build": props.get("build_info"),
            "busy": [{"slot": s["id"], "generating": s.get("is_processing"), "task": s.get("id_task"), "decoded": (s.get("next_token") or [{}])[0].get("n_decoded") if isinstance(s.get("next_token"), list) else (s.get("next_token") or {}).get("n_decoded")} for s in slots]}
