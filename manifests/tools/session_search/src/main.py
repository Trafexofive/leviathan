#!/usr/bin/env python3
"""What was said in earlier sessions."""
from __future__ import annotations

import json
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


def said(s: dict):
    """(who, text) of a saved session; older ones only have the transcript lines."""
    for r in s.get("records") or []:
        if r.get("content"):
            yield r.get("role", "?"), r["content"], r.get("timestamp", "")
    if not s.get("records"):
        for r in s.get("ui_timeline") or []:
            if r.get("body"):
                yield r.get("title") or r.get("kind", "?"), r["body"], ""


@tool
def main(query: str = "", id: str = "", agent: str = "", limit: int = 8, around: int = 240, max_chars: int = 12000, dir: str = ""):
    root = Path(dir or os.environ.get("LEVIATHAN_SESSIONS_DIR") or Path.home() / ".leviathan/sessions").expanduser()
    files = [f for d in (root, root.parent / "archive/sessions") if d.is_dir() for f in d.glob("*.json") if not f.name.endswith(".state.json")]
    if not files:
        raise Fail(f"no sessions in {root}")
    files.sort(key=lambda f: -f.stat().st_mtime)

    def load(f: Path) -> dict:
        try:
            s = json.loads(f.read_text(errors="replace"))
            return s if isinstance(s, dict) else {}
        except ValueError:
            return {}

    if id:
        hit = [f for f in files if f.stem.startswith(id)]
        if len(hit) != 1:
            raise Fail(f"{len(hit)} sessions start with {id}", known=[f.stem for f in hit[:10]])
        s = load(hit[0])
        text = "\n\n".join(f"{who}: {t.strip()}" for who, t, _ in said(s))
        return {"id": hit[0].stem, "agent": s.get("agent_name"), "updated": s.get("updated"), "text": text if len(text) <= max_chars else text[:max_chars // 3] + "\n\n[…]\n\n" + text[-2 * max_chars // 3:]}
    words = [w.lower() for w in re.findall(r"\S+", query)]
    rows = []
    for f in files:
        s = load(f)
        if agent and s.get("agent_name") != agent:
            continue
        turns = list(said(s))
        first = next((t for who, t, _ in turns if who in ("user", "you")), "")
        row = {"id": f.stem, "agent": s.get("agent_name"), "updated": s.get("updated"), "began_with": " ".join(first.split())[:120]}
        if words:
            best = max(((sum(w in t.lower() for w in words), i) for i, (_, t, _) in enumerate(turns)), default=(0, 0))
            everywhere = " ".join(t.lower() for _, t, _ in turns)
            score = sum(w in everywhere for w in words)
            if not score:
                continue
            who, t, _ = turns[best[1]]
            at = min(i for w in words if (i := t.lower().find(w)) >= 0) if best[0] else 0
            row.update(matches=f"{score} of {len(words)} words", said_by=who, excerpt=" ".join(t[max(0, at - around // 2):at + around].split()), _rank=(score, best[0]))
        rows.append(row)
    if words:
        rows.sort(key=lambda r: r.pop("_rank"), reverse=True)
    return {"searched": len(files), "count": len(rows), "sessions": rows[:limit]}
