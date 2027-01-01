#!/usr/bin/env python3
"""SearXNG client that fails loudly."""
from __future__ import annotations

import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


@tool
def main(query: str, site: str = "", category: str = "general", time: str = "", limit: int = 8, url: str = ""):
    base = (url or os.environ.get("SEARXNG_URL") or "http://127.0.0.1:8877").rstrip("/")
    ask = {"q": f"site:{site} {query}" if site else query, "format": "json", "categories": category, **({"time_range": time} if time else {})}
    try:
        with urllib.request.urlopen(f"{base}/search?{urllib.parse.urlencode(ask)}", timeout=25) as r:
            data = json.load(r)
    except urllib.error.HTTPError as e:
        raise Fail(f"SearXNG at {base} answered {e.code}" + (": add json to search.formats in its settings.yml" if e.code == 403 else "")) from None
    except (urllib.error.URLError, TimeoutError) as e:
        raise Fail(f"no SearXNG at {base} ({getattr(e, 'reason', e)}); start the searxng relic or set SEARXNG_URL") from None
    except ValueError:
        raise Fail(f"{base} did not answer with JSON, so it is not SearXNG or JSON is off") from None
    silent = {name: why for name, why in data.get("unresponsive_engines", [])}
    rows = sorted(data.get("results", []), key=lambda r: -r.get("score", 0))
    if not rows:
        raise Fail("no results" + (f"; engines that failed: {silent}" if silent else ""))
    return {"query": ask["q"], "hits": [{"title": r["title"], "url": r["url"], "snippet": (r.get("content") or "")[:300], "engines": r.get("engines", []), **({"published": r["publishedDate"]} if r.get("publishedDate") else {})} for r in rows[:limit]],
            "answers": [a.get("answer", a) if isinstance(a, dict) else a for a in data.get("answers", [])][:3], "silent_engines": silent}
