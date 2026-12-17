#!/usr/bin/env python3
"""context_analyze — analyze raw context with offline stats + Snap decisions + LLM.

Manifest tool contract: JSON params on stdin or argv[1]; one JSON result on stdout.
Never prints API keys or secrets.
"""
from __future__ import annotations

import json
import os
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

SECRET_FILES = (
    Path.home() / ".config" / "zsh" / "secrets.zsh",
    Path.home() / ".config" / "zsh" / "secrets.sh",
)


def resolve_key() -> str | None:
    for name in ("SUBQ_API_KEY", "SUBQ_API"):
        v = os.environ.get(name, "").strip()
        if v:
            return v
    for p in SECRET_FILES:
        try:
            for raw in p.read_text(encoding="utf-8", errors="replace").splitlines():
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                if line.startswith("export "):
                    line = line[7:].lstrip()
                if "=" not in line:
                    continue
                k, _, val = line.partition("=")
                if k.strip() not in ("SUBQ_API_KEY", "SUBQ_API"):
                    continue
                val = val.strip().rstrip(";").strip()
                if len(val) >= 2 and val[0] == val[-1] and val[0] in "'\"":
                    val = val[1:-1]
                if val:
                    return val
        except OSError:
            pass
    return None


def http_json(url: str, key: str, body: dict, timeout: float) -> dict:
    req = urllib.request.Request(
        url,
        data=json.dumps(body).encode("utf-8"),
        headers={
            "Authorization": f"Bearer {key}",
            "Content-Type": "application/json",
            "User-Agent": "leviathan-context-analyze/1.0",
        },
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))
    except urllib.error.HTTPError as e:
        detail = ""
        try:
            detail = e.read().decode("utf-8", errors="replace")[:400]
        except Exception:
            pass
        raise RuntimeError(f"HTTP {e.code}: {detail}") from None


def analyze_snap(context: str, task: str, key: str, model: str, base: str, timeout: float) -> dict:
    state = f"TASK:\n{task}\n\nCONTEXT:\n{context}"
    questions = {
        "context_sufficient": {
            "type": "noul",
            "instructions": "Does the provided context contain enough concrete, direct evidence to answer or advance the task? Answer yes only if evidence is present; no if it is empty, mostly irrelevant, or speculative.",
        },
        "context_contradictory": {
            "type": "noul",
            "instructions": "Does the provided context contain contradictions, stale facts, or conflicting instructions that could mislead an agent working on the task?",
        },
        "context_quality": {
            "type": "score",
            "instructions": "Score how useful and well-scoped this context is for the task (higher = more directly actionable, relevant, and complete).",
            "criteria": [
                "unusable / empty or off-topic",
                "weak signal, mostly noise",
                "usable with notable gaps",
                "strong, relevant evidence",
                "excellent, complete and directly actionable",
            ],
        },
        "next_focus": {
            "type": "choice",
            "instructions": "What should the agent do next with this context?",
            "criteria": {
                "continue": "context is sufficient — continue the task",
                "pin_more": "pin or retrieve missing source context first",
                "compact": "context is bloated/noisy — compact, trim, or summarize it",
                "ask_operator": "blocked by ambiguity or missing operator intent",
            },
        },
    }
    payload = http_json(
        base.rstrip("/") + "/systemone",
        key,
        {"model": model, "state": state, "questions": questions},
        timeout,
    )
    return {"model": payload.get("model", model), "answers": payload.get("answers", {}), "usage": payload.get("usage", {})}


def analyze_llm(context: str, task: str, question: str, key: str, model: str, base: str, timeout: float, max_tokens: int = 32768) -> dict:
    sys_prompt = (
        "You are a context auditor for an autonomous agent harness. Analyse the supplied raw context "
        "for the task. Be concrete and terse. Report: (1) what the context actually contains, "
        "(2) contradictions/stale facts, (3) gaps or missing sources, (4) redundant/noisy blocks, "
        "(5) recommended next action (continue/pin_more/compact/ask_operator), (6) confidence 0-1. "
        "Quote file names/ids when possible. If the user question is specific, answer it directly."
    )
    user = f"TASK:\n{task}\n\nQUESTION:\n{question or 'Audit this context for an autonomous long-horizon run.'}\n\nRAW CONTEXT:\n{context}"
    payload = http_json(
        base.rstrip("/") + "/chat/completions",
        key,
        {
            "model": model,
            "messages": [
                {"role": "system", "content": sys_prompt},
                {"role": "user", "content": user},
            ],
            "temperature": 1.0,
            "max_tokens": max_tokens,
        },
        timeout,
    )
    choices = payload.get("choices") or []
    msg = {}
    if choices and isinstance(choices[0], dict):
        msg = choices[0].get("message") or {}
    content = ""
    reasoning = ""
    if isinstance(msg, dict):
        c = msg.get("content")
        if isinstance(c, str):
            content = c
        elif isinstance(c, list):
            content = "".join(part.get("text", "") for part in c if isinstance(part, dict))
        r = msg.get("reasoning_content")
        if isinstance(r, str) and r.isprintable() and len(r) > 0:
            reasoning = r
    out = {
        "model": payload.get("model", model),
        "analysis": content,
        "usage": payload.get("usage", {}),
    }
    if not content and reasoning:
        out["analysis"] = reasoning
        out["analysis_source"] = "reasoning_content_fallback"
    if not content:
        out["note"] = "LLM returned empty content (reasoning-only; raise llm_max_tokens or simplify question)"
    return out


def main() -> int:
    raw = ""
    if len(sys.argv) > 1 and sys.argv[1] != "-":
        arg = sys.argv[1]
        if os.path.isfile(arg):
            raw = Path(arg).read_text(encoding="utf-8", errors="replace")
        else:
            raw = arg
    if not raw.strip():
        raw = sys.stdin.read()
    if not raw.strip():
        print(json.dumps({"success": False, "error": "no JSON params on argv/stdin"}))
        return 1
    try:
        p = json.loads(raw)
    except Exception as e:
        print(json.dumps({"success": False, "error": f"invalid JSON params: {e}"}))
        return 1

    context = p.get("context", "") or ""
    ctx_file = p.get("context_file") or p.get("path") or ""
    if not context and ctx_file:
        try:
            context = Path(os.path.expanduser(ctx_file)).read_text(encoding="utf-8", errors="replace")
        except OSError as e:
            print(json.dumps({"success": False, "error": f"cannot read context file: {e}"}))
            return 1
    if not context:
        print(json.dumps({"success": False, "error": "context or context_file is required"}))
        return 1

    task = p.get("task", "") or p.get("mission", "") or "(no task given)"
    question = p.get("question", "") or ""
    mode = (p.get("mode", "both") or "both").lower()
    if mode == "none":
        mode = "offline"
    max_chars = int(p.get("max_context_chars", 4000000) or 4000000)
    truncated = len(context) > max_chars
    ctx_view = context[:max_chars]
    stats = {
        "bytes": len(context.encode("utf-8")),
        "chars": len(context),
        "lines": context.count("\n") + (1 if context else 0),
        "approx_tokens": max(1, len(context) // 4),
        "truncated": truncated,
        "max_chars": max_chars,
    }
    result = {"success": True, "mode": mode, "task": task, "stats": stats, "snap": None, "llm": None, "warnings": []}
    key = resolve_key()
    if mode in ("snap", "llm", "both") and not key:
        result["warnings"].append("SUBQ_API_KEY not found; live analysis skipped")
        result["mode"] = "offline"
        mode = "offline"
    if key and mode in ("snap", "both"):
        try:
            snap_view = ctx_view[: int(p.get("snap_max_chars", 1000000) or 1000000)]
            result["snap"] = analyze_snap(
                snap_view, task, key,
                p.get("snap_model", "subq-snap-1.3"),
                p.get("snap_base_url", "https://api.subq.ai/v1"),
                float(p.get("timeout", 60)),
            )
        except Exception as e:
            result["warnings"].append(f"snap failed: {e}")
    if key and mode in ("llm", "both"):
        try:
            result["llm"] = analyze_llm(
                ctx_view, task, question, key,
                p.get("llm_model", "subq-savant-1.4"),
                p.get("llm_base_url", "https://api.subq.ai/v1"),
                float(p.get("timeout", 120)),
                int(p.get("llm_max_tokens", 32768) or 32768),
            )
        except Exception as e:
            result["warnings"].append(f"llm failed: {e}")
    print(json.dumps(result, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
