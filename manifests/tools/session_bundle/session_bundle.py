#!/usr/bin/env python3
"""session_bundle — load a LEVIATHAN session into raw turns, metadata, rendered
chat snapshot, state checkpoint, stats and detected issues for analysis.

Manifest tool contract: JSON params on stdin or argv[1]; one JSON result on stdout.
"""
from __future__ import annotations

import json
import os
import re
import sys
from collections import Counter
from pathlib import Path


def find_session_path(sid: str, explicit: str = "") -> tuple[Path | None, Path | None]:
    if explicit:
        p = Path(os.path.expanduser(explicit))
        if p.is_file():
            base = p.parent
            stem = p.stem
            state = base.parent / "state" / (stem + ".json")
            if not state.exists():
                state = p.with_name(stem + ".state.json")
            return p, state if state.exists() else None
    roots = []
    cur = Path.cwd()
    for _ in range(8):
        roots.append(cur)
        if (cur / ".git").exists():
            break
        if cur.parent == cur:
            break
        cur = cur.parent
    env_home = os.environ.get("LEVIATHAN_HOME")
    if env_home:
        roots.append(Path(env_home))
    roots.append(Path.home())
    for r in roots:
        s = r / ".leviathan" / "sessions" / (sid + ".json")
        if s.is_file():
            st = r / ".leviathan" / "state" / (sid + ".json")
            return s, st if st.exists() else None
    return None, None


def snippet(s: str, n: int = 160) -> str:
    return re.sub(r"\s+", " ", s or "")[:n]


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

    sid = str(p.get("session_id") or p.get("id") or "")
    explicit = str(p.get("session_file") or p.get("path") or "")
    if not sid and explicit:
        sid = Path(explicit).stem
    if not sid and not explicit:
        print(json.dumps({"success": False, "error": "session_id or session_file is required"}))
        return 1
    spath, stpath = find_session_path(sid, explicit)
    if not spath:
        print(json.dumps({"success": False, "error": f"session not found: {sid}"}))
        return 1
    try:
        sess = json.loads(spath.read_text(encoding="utf-8", errors="replace"))
    except Exception as e:
        print(json.dumps({"success": False, "error": f"cannot parse session JSON: {e}"}))
        return 1
    state = {}
    if stpath:
        try:
            state = json.loads(stpath.read_text(encoding="utf-8", errors="replace"))
        except Exception:
            state = {}

    records = sess.get("records") or []
    timeline = sess.get("ui_timeline") or []
    meta = dict(sess.get("metadata") or {})
    meta.setdefault("session_id", sess.get("id", sid))
    meta.setdefault("agent", sess.get("agent_name"))
    meta.setdefault("provider", sess.get("provider"))
    meta.setdefault("model", sess.get("model"))
    meta.setdefault("created", sess.get("created"))
    meta.setdefault("updated", sess.get("updated"))
    meta.setdefault("session_path", str(spath))
    if stpath:
        meta["state_path"] = str(stpath)

    out_dir = Path(p.get("out_dir") or f"/tmp/leviathan-session-bundle-{sid}")
    out_dir.mkdir(parents=True, exist_ok=True)

    # Stats + issue detection.
    role_counts = Counter(r.get("role", "?") for r in records)
    kind_counts = Counter(str(r.get("kind", "?")) for r in timeline if isinstance(r, dict))
    action_counts = Counter()
    result_fail = 0
    elapsed_ms = 0.0
    issues = []
    harness_codes = Counter()
    err_re = re.compile(r'\[ERROR\]|protocol_error|unterminated_action|stream stall|\[cancelled|\[TIMEOUT\]|BUDGET_CAP', re.I)
    for i, r in enumerate(records):
        c = r.get("content", "") or ""
        role = r.get("role", "?")
        if role == "agent" and not c.strip():
            issues.append({"record": i, "type": "empty_agent_record", "detail": "0-byte agent record"})
        for m in re.finditer(r'code="([A-Z0-9_]+)"', c):
            harness_codes[m.group(1)] += 1
        if "[ERROR]" in c or "protocol_error" in c or "unterminated_action" in c or "stream stall" in c:
            issues.append({"record": i, "type": "error", "detail": snippet(c, 180)})
        if '<harness kind="' in c and any(k in c for k in ("BARE_TEXT", "AUTO_CONTINUE", "FINALIZE_ON_STALL", "THOUGHT_STALL", "PROMOTED", "ERROR")):
            issues.append({"record": i, "type": "harness", "detail": snippet(c, 180)})
        if "…[elided" in c or "truncated safety" in c:
            issues.append({"record": i, "type": "elided_or_truncated", "detail": snippet(c, 180)})
        if role == "user":
            issues.append({"record": i, "type": "user_prompt", "detail": snippet(c, 120)})
    for i, r in enumerate(timeline):
        if not isinstance(r, dict):
            continue
        kind = r.get("kind")
        if kind == "action":
            action_counts[str(r.get("actionName") or r.get("title") or "?")] += 1
        if kind == "result":
            if not r.get("ok", True):
                result_fail += 1
            m = re.search(r'(\d+(?:\.\d+)?)ms', str(r.get("body", ""))[:80])
            if m:
                elapsed_ms += float(m.group(1))
    # issue summary counts
    issue_counts = Counter(x["type"] for x in issues)

    bundle = {
        "session": meta,
        "stats": {
            "records": len(records),
            "roles": dict(role_counts),
            "ui_timeline_rows": len(timeline),
            "timeline_kinds": dict(kind_counts),
            "actions": dict(action_counts),
            "action_total": sum(action_counts.values()),
            "result_failures": result_fail,
            "tool_elapsed_ms_sum": round(elapsed_ms, 1),
            "harness_codes": dict(harness_codes),
            "issue_counts": dict(issue_counts),
            "state_keys": sorted(state.keys()) if state else [],
            "state_history_lines": len(state.get("history") or []) if state else 0,
            "state_pinned": len(state.get("pinned") or {}) if state else 0,
            "state_peeking": len(state.get("peeking") or {}) if state else 0,
            "state_plan_present": bool(state.get("plan")) if state else False,
        },
        "records": records,
        "ui_timeline": timeline,
        "state_subset": {
            k: state.get(k) for k in ("history", "pinned", "peeking", "action_results", "plan", "env", "sub_agents")
            if k in state
        },
        "issues": issues,
    }
    (out_dir / "bundle.json").write_text(json.dumps(bundle, ensure_ascii=False, indent=2), encoding="utf-8")

    # Raw turns markdown (full record bodies).
    rt = []
    rt.append(f"# Raw turns — {sid}\n")
    rt.append(f"metadata: `{json.dumps(meta, ensure_ascii=False)}`\n")
    for i, r in enumerate(records):
        role = r.get("role", "?")
        ts = r.get("timestamp", "")
        rt.append(f"\n## [{i}] {role} {ts}\n\n```text\n{r.get('content','')}\n```\n")
    (out_dir / "raw_turns.md").write_text("".join(rt), encoding="utf-8")

    # Rendered chat snapshot markdown from ui_timeline.
    rc = [f"# Rendered chat snapshot — {sid}\n"]
    for i, r in enumerate(timeline):
        if not isinstance(r, dict):
            continue
        kind = r.get("kind", "?")
        title = r.get("title", "")
        ok = r.get("ok", True)
        body = r.get("body", "")
        rc.append(f"\n## {i} · {kind} · {title} {'✓' if ok else '✗'}\n\n")
        if kind in ("action", "result"):
            rc.append("```json\n" + str(body) + "\n```\n" if str(body).lstrip().startswith(("{", "[")) else "```text\n" + str(body) + "\n```\n")
        else:
            rc.append(str(body) + "\n")
    (out_dir / "rendered_chat.md").write_text("".join(rc), encoding="utf-8")

    # Summary markdown.
    sm = [f"# Session summary — {sid}\n\n"]
    sm.append(f"- agent: {meta.get('agent')} · provider/model: {meta.get('provider')}/{meta.get('model')}\n")
    sm.append(f"- created: {meta.get('created')} · updated: {meta.get('updated')}\n")
    sm.append(f"- records: {len(records)} · timeline rows: {len(timeline)} · actions: {sum(action_counts.values())} · tool time: {round(elapsed_ms,1)}ms\n")
    sm.append(f"- action counts: {dict(action_counts)}\n")
    sm.append(f"- harness codes: {dict(harness_codes)}\n")
    sm.append(f"- result failures: {result_fail}\n")
    sm.append(f"- issue counts: {dict(issue_counts)}\n\n")
    sm.append("## Issues\n\n")
    for it in issues[:120]:
        sm.append(f"- [{it['type']}] record {it.get('record','?')}: {it.get('detail','')}\n")
    (out_dir / "summary.md").write_text("".join(sm), encoding="utf-8")

    files = {
        "bundle_json": str(out_dir / "bundle.json"),
        "raw_turns_md": str(out_dir / "raw_turns.md"),
        "rendered_chat_md": str(out_dir / "rendered_chat.md"),
        "summary_md": str(out_dir / "summary.md"),
    }
    result = {
        "success": True,
        "session_id": sid,
        "bundle_dir": str(out_dir),
        "files": files,
        "stats": bundle["stats"],
        "issues": issues[:60],
        "next": {
            "context_analyze": {"context_file": files["raw_turns_md"], "task": f"analyze LEVIATHAN session {sid}"},
            "llm_model": "subq-savant-1.4 (4M context — full raw_turns + rendered_chat + bundle.json)",
        },
    }
    print(json.dumps(result, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
