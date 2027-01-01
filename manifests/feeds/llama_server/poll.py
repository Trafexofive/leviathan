#!/usr/bin/env python3
"""llama-server at a glance."""
import json
import os
import urllib.request

base = os.environ.get("LLAMACPP_BASE_URL", "http://127.0.0.1:8080").rstrip("/").removesuffix("/v1")


def ask(path):
    try:
        with urllib.request.urlopen(base + path, timeout=2) as r:
            return json.load(r)
    except (OSError, ValueError):
        return None


props = ask("/props")
if not props:
    print(json.dumps({"llama_server": f"nothing answers at {base}"}))
else:
    slots = ask("/slots")  # an error object when the server runs with --no-slots
    busy = sum(bool(s.get("is_processing")) for s in slots) if isinstance(slots, list) else "?"
    print(json.dumps({
        "model": os.path.basename(props.get("model_path", "?")),
        "context_per_slot": props.get("default_generation_settings", {}).get("n_ctx"),
        "slots_busy": f"{busy} of {props.get('total_slots', '?')}",
    }))
