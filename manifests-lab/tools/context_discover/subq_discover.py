#!/usr/bin/env python3
"""subq_discover — SubQ Snap-driven context/file discovery.

Given a task description and a repository tree, rank and select the files that
carry the most relevant context for the task, and emit a directory map or
ordered selection with per-file priority/reason/size, token estimate, and a
budget-aware selection order. The map is task-agnostic and reusable for any
context-selection consumer (pinning is just one integration).

Modes:
  --offline / --mock  deterministic heuristic scoring (no network, default)
  --live              ask SubQ Snap (subq-snap-1.3, POST /v1/systemone) which
                      candidates to pin; falls back to heuristic on failure
                      unless --strict-live is passed.

Manifest mode (LEVIATHAN script tool contract): invoked with a JSON params
object as argv[1] or on stdin; writes a single JSON object to stdout.
"""
from __future__ import annotations

import argparse
import fnmatch
import json
import math
import os
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any, Callable

try:
    from subq_snap import (  # type: ignore
        DEFAULT_BASE_URL,
        DEFAULT_MODEL,
        SnapError,
        build_decision_request,
        request_decision,
        resolve_api_key,
    )
except ImportError:  # pragma: no cover - executed as a script from another cwd
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from subq_snap import (  # type: ignore
        DEFAULT_BASE_URL,
        DEFAULT_MODEL,
        SnapError,
        build_decision_request,
        request_decision,
        resolve_api_key,
    )

DEFAULT_BUDGET_TOKENS = 30_000
DEFAULT_MIN_PRIORITY = "HIGH"

DEFAULT_EXCLUDED_DIRS = {
    ".git", ".hg", ".svn", "node_modules", "vendor", "build", "dist", "out",
    ".leviathan", ".cortex", ".artifacts", ".pi", ".venv", "venv", "__pycache__",
    ".idea", ".vscode", ".cache", ".direnv", "target", "third_party",
}

BINARY_EXTENSIONS = {
    ".o", ".a", ".so", ".dylib", ".dll", ".exe", ".bin", ".class", ".pyc",
    ".pyo", ".wasm", ".png", ".jpg", ".jpeg", ".gif", ".webp", ".ico", ".bmp",
    ".pdf", ".zip", ".gz", ".tgz", ".bz2", ".xz", ".7z", ".rar", ".tar",
    ".mp3", ".mp4", ".wav", ".ogg", ".webm", ".mov", ".woff", ".woff2",
    ".ttf", ".otf", ".eot", ".db", ".sqlite", ".sqlite3", ".onnx", ".pt",
    ".safetensors", ".gguf", ".lock",
}

LANG_BY_EXT = {
    ".cpp": "cpp", ".cc": "cpp", ".cxx": "cpp", ".hpp": "cpp", ".hh": "cpp",
    ".h": "c", ".c": "c", ".py": "python", ".js": "javascript", ".jsx": "javascript",
    ".ts": "typescript", ".tsx": "typescript", ".go": "go", ".rs": "rust",
    ".java": "java", ".rb": "ruby", ".sh": "shell", ".bash": "shell",
    ".md": "markdown", ".yml": "yaml", ".yaml": "yaml", ".json": "json",
    ".toml": "toml", ".ini": "ini", ".sql": "sql", ".txt": "text",
    ".css": "css", ".html": "html", ".cmake": "cmake", ".mk": "make",
}

STOPWORDS = {
    "a", "an", "the", "and", "or", "but", "of", "in", "on", "at", "to", "for",
    "with", "from", "by", "as", "is", "are", "was", "were", "be", "been", "being",
    "this", "that", "these", "those", "it", "its", "fix", "fixes", "fixing",
    "add", "adds", "adding", "update", "updates", "updating", "change", "changes",
    "changing", "make", "makes", "making", "need", "needs", "needed", "should",
    "must", "can", "could", "would", "will", "do", "does", "did", "how", "what",
    "when", "where", "why", "who", "which", "bug", "issue", "problem", "new",
    "use", "uses", "using", "via", "into", "about", "over", "under", "after",
    "before", "all", "any", "some", "not", "no", "so", "if", "then", "than",
    "also", "just", "only", "more", "less", "very", "too", "my", "our", "your",
    "we", "you", "they", "i", "me", "him", "her", "them", "his", "their",
}

SYNONYMS: dict[str, set[str]] = {
    "slash": {"slash", "command", "cmd", "palette"},
    "command": {"command", "cmd", "slash", "palette"},
    "completion": {"completion", "complete", "completions", "dropdown", "suggest", "suggestion", "autocomplete"},
    "arg": {"arg", "args", "argument", "arguments", "param", "params", "parameter", "parameters"},
    "args": {"arg", "args", "argument", "arguments", "param", "params", "parameter", "parameters"},
    "argument": {"arg", "args", "argument", "arguments", "param", "params", "parameter", "parameters"},
    "arguments": {"arg", "args", "argument", "arguments", "param", "params", "parameter", "parameters"},
    "parse": {"parse", "parsing", "parser", "parsed", "tokenize", "tokenizer"},
    "parsing": {"parse", "parsing", "parser", "parsed", "tokenize", "tokenizer"},
    "parser": {"parse", "parsing", "parser", "parsed", "tokenize", "tokenizer"},
    "prompt": {"prompt", "composer", "input", "message"},
    "pin": {"pin", "pinned", "context", "context_pin"},
    "context": {"context", "pinned", "pin", "prompt"},
    "config": {"config", "configuration", "settings", "setting", "yaml", "yml", "option", "flag"},
    "test": {"test", "tests", "testing", "spec", "fixture"},
    "tests": {"test", "tests", "testing", "spec", "fixture"},
}

EXPLICIT_PATH_RE = re.compile(
    r"""(?<![\w./-])((?:[\w.-]+/)*[\w.-]+\.(?:cpp|cc|cxx|hpp|hh|h|c|py|md|ya?ml|json|toml|txt|sh|rs|go|js|ts|tsx|jsx))(?![\w./-])""",
    re.IGNORECASE,
)
WORD_RE = re.compile(r"[A-Za-z0-9_]+")
CAMEL_RE = re.compile(r"(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])")


# ─────────────────────────── tokenization / heuristics ───────────────────────────

def _split_words(text: str) -> list[str]:
    out: list[str] = []
    for chunk in WORD_RE.findall(text):
        # split camelCase and snake_case
        expanded = CAMEL_RE.sub(" ", chunk).replace("_", " ")
        for w in expanded.lower().split():
            if len(w) >= 2 and not w.isdigit():
                out.append(w)
    return out


def _stem_variants(word: str) -> set[str]:
    forms = {word}
    if word.endswith("ing") and len(word) > 5:
        stem = word[:-3]
        forms.update({stem, stem + "e"})
    if word.endswith("s") and len(word) > 3:
        forms.add(word[:-1])
    if word.endswith("ed") and len(word) > 4:
        stem = word[:-2]
        forms.update({stem, stem + "e"})
    return forms


def build_term_groups(task: str) -> list[dict[str, Any]]:
    """Turn task text into synonym groups; each group contributes at most once."""
    groups: list[dict[str, Any]] = []
    seen_bases: set[str] = set()
    for raw in _split_words(task):
        if raw in STOPWORDS or len(raw) < 2:
            continue
        base = raw
        if base in seen_bases:
            continue
        seen_bases.add(base)
        forms = _stem_variants(raw)
        expanded = SYNONYMS.get(raw, set()) | SYNONYMS.get(base, set())
        for f in list(expanded):
            forms |= _stem_variants(f)
        forms |= expanded
        # Never expand into generic stopwords.
        forms -= STOPWORDS
        groups.append({"term": base, "forms": forms})
    return groups


def extract_explicit_paths(task: str) -> list[str]:
    return sorted({m.group(1) for m in EXPLICIT_PATH_RE.finditer(task or "")})


def _is_binary(path: Path, ext: str) -> bool:
    if ext.lower() in BINARY_EXTENSIONS:
        return True
    try:
        with path.open("rb") as f:
            head = f.read(4096)
    except OSError:
        return True
    return b"\x00" in head


def _git_files(root: Path) -> list[str] | None:
    try:
        proc = subprocess.run(
            ["git", "-C", str(root), "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
            capture_output=True,
            timeout=15,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    if proc.returncode != 0:
        return None
    files: list[str] = []
    for raw in proc.stdout.split(b"\x00"):
        if not raw:
            continue
        rel = raw.decode("utf-8", errors="replace")
        if rel:
            files.append(rel)
    return files


def _load_gitignore(root: Path) -> list[tuple[str, bool]]:
    """Very small .gitignore reader: (pattern, negated). Best-effort fallback."""
    gi = root / ".gitignore"
    patterns: list[tuple[str, bool]] = []
    try:
        lines = gi.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return patterns
    for raw in lines:
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        neg = line.startswith("!")
        if neg:
            line = line[1:].strip()
        if not line:
            continue
        line = line.rstrip("/").lstrip("/")
        if line:
            patterns.append((line, neg))
    return patterns


def _ignored(rel: str, is_dir: bool, patterns: list[tuple[str, bool]]) -> bool:
    ignored = False
    name = rel.rsplit("/", 1)[-1]
    for pat, neg in patterns:
        if any(ch in pat for ch in "*?["):
            hit = fnmatch.fnmatch(rel, pat) or fnmatch.fnmatch(name, pat)
        else:
            hit = rel == pat or rel.startswith(pat + "/") or name == pat
        if hit:
            ignored = not neg
    return ignored


def _walk_files(root: Path) -> list[str]:
    out: list[str] = []
    patterns = _load_gitignore(root)
    for dirpath, dirnames, filenames in os.walk(root):
        kept_dirs = []
        for d in sorted(dirnames):
            if d in DEFAULT_EXCLUDED_DIRS:
                continue
            rel_dir = os.path.relpath(os.path.join(dirpath, d), root).replace(os.sep, "/")
            if _ignored(rel_dir, True, patterns):
                continue
            kept_dirs.append(d)
        dirnames[:] = kept_dirs
        for name in sorted(filenames):
            rel = os.path.relpath(os.path.join(dirpath, name), root).replace(os.sep, "/")
            if _ignored(rel, False, patterns):
                continue
            out.append(rel)
    return out


def scan_repo(
    root: Path,
    *,
    max_file_bytes: int = 512 * 1024,
    max_files: int = 5000,
) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    """Scan repo files; returns (file_records, scan_stats). Missing root -> ([], stats)."""
    root = root.resolve()
    if not root.exists():
        raise FileNotFoundError(f"root not found: {root}")
    use_git = (root / ".git").exists()
    rels = _git_files(root) if use_git else None
    source = "git" if rels is not None else "walk"
    if rels is None:
        rels = _walk_files(root)

    records: list[dict[str, Any]] = []
    skipped_binary = skipped_large = skipped_missing = excluded_dir = 0
    for rel in rels[:max_files]:
        parts = rel.split("/")
        if any(p in DEFAULT_EXCLUDED_DIRS for p in parts[:-1]):
            excluded_dir += 1
            continue
        full = root / rel
        if not full.is_file():
            skipped_missing += 1
            continue
        try:
            st = full.stat()
        except OSError:
            skipped_missing += 1
            continue
        ext = full.suffix.lower()
        if st.st_size > max_file_bytes:
            skipped_large += 1
            continue
        if _is_binary(full, ext):
            skipped_binary += 1
            continue
        try:
            content = full.read_text(encoding="utf-8", errors="replace")
        except OSError:
            skipped_missing += 1
            continue
        size = len(content.encode("utf-8", errors="replace"))
        records.append({
            "path": rel,
            "dir": parts[0] if len(parts) == 1 else "/".join(parts[:-1]),
            "bytes": size,
            "tokens_estimate": max(1, math.ceil(size / 4)),
            "language": LANG_BY_EXT.get(ext, ext.lstrip(".") or "text"),
            "ext": ext,
            "_content_lower": content[:65536].lower(),
            "_excerpt": re.sub(r"\s+", " ", content[:4000]).strip(),
        })
    stats = {
        "source": source,
        "total_candidates": len(records),
        "excluded_dir": excluded_dir,
        "skipped_binary": skipped_binary,
        "skipped_large": skipped_large,
        "skipped_missing": skipped_missing,
        "truncated": len(rels) > max_files,
    }
    return records, stats


def _type_weight(rel_path: str) -> float:
    low = rel_path.lower()
    name = Path(rel_path).name.lower()
    ext = Path(rel_path).suffix.lower()
    if "test" in low or name.startswith("test_") or name.endswith("_test.cpp"):
        return 0.8
    if ext in (".md", ".txt", ".rst"):
        return 0.45
    if ext in (".yml", ".yaml", ".json", ".toml", ".ini"):
        return 0.6
    return 1.0


def score_heuristics(
    records: list[dict[str, Any]],
    task: str,
    *,
    explicit_paths: list[str] | None = None,
) -> list[dict[str, Any]]:
    """Attach deterministic heuristic scores/reasons to records."""
    groups = build_term_groups(task)
    explicit = explicit_paths if explicit_paths is not None else extract_explicit_paths(task)
    by_path = {r["path"]: r for r in records}
    explicit_matched: list[str] = []
    for hint in explicit:
        norm = hint.lstrip("./")
        if norm in by_path:
            explicit_matched.append(norm)
            continue
        suffix = [p for p in by_path if p.endswith("/" + norm) or p == norm]
        if suffix:
            explicit_matched.append(sorted(suffix, key=len)[0])
    explicit_set = set(explicit_matched)
    explicit_dirs = {by_path[p]["dir"] for p in explicit_matched if p in by_path}

    # First pass: raw keyword + explicit score (content matches capped so a
    # file can't win purely by containing common words many times).
    for rec in records:
        path_l = rec["path"].lower()
        base_l = Path(rec["path"]).name.lower()
        content_l = rec["_content_lower"]
        path_tokens = set(_split_words(rec["path"]))
        base_tokens = set(_split_words(Path(rec["path"]).name))
        content_tokens = set(_split_words(content_l[:32768]))

        def has_form(form: str, text: str, tokens: set[str]) -> bool:
            # Short forms (arg, cmd, ...) match tokens only to avoid substring noise.
            if len(form) <= 4:
                return form in tokens
            return form in text or form in tokens

        matched: list[str] = []
        path_raw = 0.0
        content_hits = 0
        for g in groups:
            forms = g["forms"]
            in_path = any(has_form(f, path_l, path_tokens) for f in forms)
            in_base = any(has_form(f, base_l, base_tokens) for f in forms)
            in_content = any(has_form(f, content_l, content_tokens) for f in forms)
            if in_path:
                path_raw += 4.0 if in_base else 3.0
                matched.append(g["term"])
            elif in_content:
                content_hits += 1
                matched.append(g["term"])
        raw = path_raw + min(3, content_hits) * 0.5
        raw *= _type_weight(rec["path"])
        is_explicit = rec["path"] in explicit_set
        if is_explicit:
            raw += 30.0
            if "explicit path" not in matched:
                matched.append("explicit path")
        rec["_raw_heuristic"] = raw
        rec["matched_terms"] = matched
        rec["explicit"] = is_explicit

    # Co-location is only a tiny tiebreaker, never a threshold-crossing score.
    # It also requires at least one real task-term match: sharing a directory
    # with the target must not promote an unrelated sibling into MEDIUM/HIGH.
    anchors = sorted(
        (r for r in records if not r["explicit"] and r["_raw_heuristic"] >= 3.0),
        key=lambda r: (-r["_raw_heuristic"], r["path"]),
    )[:3]
    anchor_dirs = {r["dir"] for r in anchors}
    for rec in records:
        if rec["explicit"]:
            continue
        real_terms = [m for m in rec.get("matched_terms", []) if m and m != "co-located"]
        rec["co_located"] = bool(
            real_terms and (rec["dir"] in explicit_dirs or rec["dir"] in anchor_dirs)
        )
        if rec["co_located"]:
            rec["_raw_heuristic"] += 0.12
            if len(real_terms) == 0:
                continue

    for rec in records:
        raw = rec["_raw_heuristic"]
        if rec["explicit"]:
            prob = 0.99
        else:
            prob = 1.0 - math.exp(-raw / 3.0)
        rec["_heuristic_prob"] = round(max(0.0, min(1.0, prob)), 4)
        rec["_raw_heuristic"] = round(raw, 2)
    return records


def make_rationale(rec: dict[str, Any], source: str) -> str:
    terms = [t for t in rec.get("matched_terms", []) if t]
    if rec.get("explicit"):
        base = "explicitly named in task"
        if len(terms) > 1:
            base += "; also matched: " + ", ".join(t for t in terms if t != "explicit path")[:120]
        return base
    if terms:
        text = "matched task terms: " + ", ".join(terms[:8])
        if rec.get("co_located"):
            text += " · co-located tiebreak"
        return text
    return "selected by Snap decision model" if source == "snap" else "selected by heuristic threshold"


# ─────────────────────────── Snap request/call ───────────────────────────

def build_snap_state(
    task: str,
    root: Path,
    records: list[dict[str, Any]],
    candidates: list[dict[str, Any]],
    *,
    excerpt_chars: int = 400,
    manifest_limit: int = 80,
) -> str:
    lines = [
        "TASK: " + task.strip(),
        "REPO ROOT: " + str(root),
        f"CANDIDATE MANIFEST: {len(candidates)} of {len(records)} scanned files; "
        f"total candidate tokens ~{sum(r['tokens_estimate'] for r in records)}.",
        "Each candidate below is a file that could be pinned into a 4M-token model's working context.",
        "CANDIDATES (id | path | bytes | ~tokens | language | excerpt):",
    ]
    for idx, rec in enumerate(candidates[:manifest_limit]):
        excerpt = rec["_excerpt"][:excerpt_chars]
        lines.append(
            f"[f{idx}] {rec['path']} | {rec['bytes']}B | ~{rec['tokens_estimate']}tok | "
            f"{rec['language']} | {excerpt}"
        )
    return "\n".join(lines)


def build_snap_questions(candidates: list[dict[str, Any]]) -> dict[str, Any]:
    questions: dict[str, Any] = {}
    for idx, rec in enumerate(candidates):
        questions[f"pin_f{idx}"] = {
            "type": "noul",
            "instructions": (
                f"Should the 4M-context model PIN the file \"{rec['path']}\" into its working "
                f"context to complete the task? Judge whether this file implements, configures, "
                f"or directly constrains the behavior the task asks to change."
            ),
            "criteria": {
                "true": "File directly implements or configures the behavior the task changes, or is an immediate dependency/caller required to make the change correctly.",
                "false": "Unrelated, tangential, generated/vendor content, or not needed to understand or implement the task.",
            },
        }
    return questions


def select_snap_candidates(
    records: list[dict[str, Any]],
    *,
    max_candidates: int = 80,
) -> list[dict[str, Any]]:
    ranked = sorted(
        records,
        key=lambda r: (-_prelim(r), r["tokens_estimate"], r["path"]),
    )
    return ranked[: max(0, min(max_candidates, 256))]


def _prelim(rec: dict[str, Any]) -> float:
    return float(rec.get("_heuristic_prob", 0.0))


def run_live_snap(
    task: str,
    root: Path,
    records: list[dict[str, Any]],
    candidates: list[dict[str, Any]],
    *,
    model: str = DEFAULT_MODEL,
    base_url: str = DEFAULT_BASE_URL,
    timeout: float = 60.0,
    excerpt_chars: int = 400,
    client: Callable[[Any, dict[str, Any]], dict[str, Any]] | None = None,
    log_fn: Callable[[str], None] | None = None,
) -> dict[str, Any]:
    if client is None:
        api_key = resolve_api_key()
        if not api_key:
            raise SnapError("SUBQ_API_KEY not found in env or ~/.config/zsh/secrets.zsh",
                            error_type="missing_credentials")
    state = build_snap_state(task, root, records, candidates, excerpt_chars=excerpt_chars)
    questions = build_snap_questions(candidates)
    # validate early (also catches e.g. too many questions)
    build_decision_request(state, questions, model=model)
    if client is not None:
        raw = client(state, questions)
        # Accept either a full Snap response or an answers mapping.
        if isinstance(raw, dict) and "answers" in raw:
            from subq_snap import parse_decision_response
            return parse_decision_response(raw, expected_questions=list(questions.keys()))
        return {"model": model, "answers": raw, "usage": {"input_tokens": 0, "output_tokens": 0}}
    return request_decision(
        api_key,
        state,
        questions,
        model=model,
        base_url=base_url,
        timeout=timeout,
        log_fn=log_fn,
    )


# ─────────────────────────── core discovery ───────────────────────────

def discover(
    task: str,
    root: str | Path,
    *,
    live: bool = False,
    model: str = DEFAULT_MODEL,
    budget_tokens: int | None = None,
    threshold: float = 0.5,
    max_candidates: int = 80,
    max_file_bytes: int = 512 * 1024,
    excerpt_chars: int = 400,
    min_priority: str = DEFAULT_MIN_PRIORITY,
    max_files: int | None = None,
    exclude_paths: list[str] | None = None,
    base_url: str = DEFAULT_BASE_URL,
    timeout: float = 60.0,
    strict_live: bool = False,
    snap_client: Callable[[Any, dict[str, Any]], dict[str, Any]] | None = None,
    log_fn: Callable[[str], None] | None = None,
) -> dict[str, Any]:
    root_path = Path(root).resolve()
    if budget_tokens is None:
        budget_tokens = DEFAULT_BUDGET_TOKENS
    else:
        budget_tokens = int(budget_tokens)
    priority_floor = (min_priority or DEFAULT_MIN_PRIORITY).upper()
    if priority_floor not in ("HIGH", "MEDIUM", "LOW"):
        priority_floor = DEFAULT_MIN_PRIORITY
    excluded_set = [str(p).strip().lstrip("./") for p in (exclude_paths or []) if str(p).strip()]

    def _is_excluded(path: str) -> bool:
        for ex in excluded_set:
            ex = ex.rstrip("/")
            if not ex:
                continue
            if (path == ex or path.startswith(ex + "/")
                    or path.endswith("/" + ex) or ex.endswith("/" + path)
                    or path.rsplit("/", 1)[-1] == ex):
                return True
        return False
    records, scan_stats = scan_repo(root_path, max_file_bytes=max_file_bytes)
    explicit = extract_explicit_paths(task)
    score_heuristics(records, task, explicit_paths=explicit)

    # Pick candidates for Snap (or offline report); always keep explicit files.
    candidates = select_snap_candidates(records, max_candidates=max_candidates)
    explicit_in_records = {r["path"] for r in records if r.get("explicit")}
    cand_paths = {r["path"] for r in candidates}
    missing_explicit = [
        r for r in records if r["path"] in explicit_in_records and r["path"] not in cand_paths
    ]
    if missing_explicit:
        candidates = (missing_explicit + candidates)[:max_candidates]

    mode = "offline"
    fallback_reason: str | None = None
    responses: dict[str, Any] = {}
    usage = {"input_tokens": 0, "output_tokens": 0}
    live_model = model

    if live:
        try:
            resp = run_live_snap(
                task, root_path, records, candidates,
                model=model, base_url=base_url, timeout=timeout,
                excerpt_chars=excerpt_chars, client=snap_client, log_fn=log_fn,
            )
            responses = resp.get("answers", {})
            usage = resp.get("usage", usage)
            live_model = resp.get("model") or model
            mode = "live"
        except SnapError as exc:
            if strict_live:
                raise
            fallback_reason = str(exc)
            if log_fn:
                log_fn(f"Snap unavailable ({exc}); using deterministic heuristic fallback")
            mode = "offline-fallback"
        except Exception as exc:  # noqa: BLE001 - live must not crash discovery
            if strict_live:
                raise
            fallback_reason = f"{type(exc).__name__}: {exc}"
            if log_fn:
                log_fn(f"Snap failed ({fallback_reason}); using deterministic heuristic fallback")
            mode = "offline-fallback"

    # Apply decisions. Snap answers are keyed pin_f{i}; missing -> heuristic.
    candidate_scores: list[tuple[dict[str, Any], float, str]] = []
    snapped = 0
    for idx, rec in enumerate(candidates):
        prob = float(rec["_heuristic_prob"])
        source = "heuristic"
        if live and mode == "live":
            ans = responses.get(f"pin_f{idx}")
            if isinstance(ans, dict) and ans.get("type") == "noul":
                prob = float(ans["noul"])
                source = "snap"
                snapped += 1
            elif isinstance(ans, dict) and "noul" in ans:
                prob = float(ans["noul"])
                source = "snap"
                snapped += 1
            else:
                if fallback_reason is None:
                    fallback_reason = f"missing Snap answer for {rec['path']}; heuristic used"
        candidate_scores.append((rec, max(0.0, min(1.0, prob)), source))

    selected_records: list[dict[str, Any]] = []
    priority_rank = {"HIGH": 0, "MEDIUM": 1, "LOW": 2}
    floor_rank = priority_rank[priority_floor]
    excluded_hits = 0
    for rec, prob, source in candidate_scores:
        if rec.get("explicit") or prob >= threshold:
            if _is_excluded(rec["path"]):
                excluded_hits += 1
                continue
            priority = "HIGH" if prob >= 0.75 else ("MEDIUM" if prob >= threshold else "LOW")
            if priority_rank[priority] > floor_rank:
                continue
            selected_records.append({
                "path": rec["path"],
                "dir": rec["dir"],
                "bytes": rec["bytes"],
                "tokens_estimate": rec["tokens_estimate"],
                "language": rec["language"],
                "probability": round(prob, 4),
                "priority": priority,
                "selected_by": source,
                "reason": make_rationale(rec, source),
            })

    # Deterministic recommended pin order: highest probability first, then
    # smaller files (cheaper to pin) and path for stability.
    selected_records.sort(
        key=lambda r: (-r["probability"], priority_rank[r["priority"]], r["tokens_estimate"], r["path"])
    )
    if max_files is not None and max_files >= 0:
        selected_records = selected_records[: int(max_files)]

    dropped_for_budget: list[dict[str, Any]] = []
    if budget_tokens is not None:
        kept: list[dict[str, Any]] = []
        used = 0
        for r in selected_records:
            if used + r["tokens_estimate"] <= max(0, budget_tokens):
                kept.append(r)
                used += r["tokens_estimate"]
            else:
                dropped_for_budget.append({
                    "path": r["path"],
                    "tokens_estimate": r["tokens_estimate"],
                    "priority": r["priority"],
                    "reason": "would exceed token budget",
                })
        selected_records = kept
    total_tokens = sum(r["tokens_estimate"] for r in selected_records)
    total_bytes = sum(r["bytes"] for r in selected_records)
    dirs = []
    for r in selected_records:
        if r["dir"] not in dirs:
            dirs.append(r["dir"])

    result: dict[str, Any] = {
        "task": task,
        "root": str(root_path),
        "mode": mode,
        "model": live_model if mode == "live" else "heuristic-v1",
        "snap_model": model,
        "threshold": threshold,
        "budget_tokens": budget_tokens,
        "min_priority": priority_floor,
        "max_files": max_files,
        "excluded_files": excluded_hits,
        "fallback_reason": fallback_reason,
        "files": selected_records,
        # Generic selection aliases; pin_set/pin_tree kept as legacy aliases.
        "selected_set": [r["path"] for r in selected_records],
        "pin_set": [r["path"] for r in selected_records],
        "ordered": [
            {
                "rank": i + 1,
                "path": r["path"],
                "priority": r["priority"],
                "probability": r["probability"],
                "tokens_estimate": r["tokens_estimate"],
                "cumulative_tokens": sum(x["tokens_estimate"] for x in selected_records[: i + 1]),
            }
            for i, r in enumerate(selected_records)
        ],
        "selection": None,  # assigned below (same shape as ordered)
        "root_dirs": dirs,
        "budget_dropped": dropped_for_budget,
        "totals": {
            "candidates_evaluated": len(candidates),
            "files_scanned": len(records),
            "selected_files": len(selected_records),
            "bytes": total_bytes,
            "tokens_estimate": total_tokens,
            "budget_tokens": budget_tokens,
            "fits_budget": budget_tokens is None or total_tokens <= budget_tokens,
            "snap_answers_used": snapped,
        },
        "scan": scan_stats,
    }
    result["selection"] = result["ordered"];
    return result


# ─────────────────────────── rendering ───────────────────────────

def render_tree(result: dict[str, Any]) -> str:
    files = result.get("files", [])
    totals = result.get("totals", {})
    lines: list[str] = []
    budget = result.get("budget_tokens")
    budget_s = "unlimited" if budget is None else f"{budget:,} tokens"
    lines.append(f"CONTEXT MAP — {result.get('task', '').strip()}")
    lines.append(
        f"root: {result.get('root')} | mode: {result.get('mode')} | model: {result.get('model')}"
    )
    lines.append(
        f"selected {totals.get('selected_files', 0)} / {totals.get('candidates_evaluated', 0)} evaluated "
        f"({totals.get('files_scanned', 0)} scanned) | ~{totals.get('tokens_estimate', 0):,} tokens | "
        f"{totals.get('bytes', 0):,} bytes | budget: {budget_s}"
    )
    if result.get("fallback_reason"):
        lines.append(f"note: live Snap failed, heuristic fallback used ({result['fallback_reason']})")
    lines.append("")

    if not files:
        lines.append("(no files selected)")
    else:
        # Build nested directory tree of selected files.
        tree: dict[str, Any] = {}
        for r in files:
            node = tree
            parts = r["path"].split("/")
            for part in parts[:-1]:
                node = node.setdefault(part + "/", {})
            node[parts[-1]] = r

        def walk(node: dict[str, Any], prefix: str) -> None:
            entries = list(node.items())
            for i, (name, value) in enumerate(entries):
                last = i == len(entries) - 1
                connector = "`-- " if last else "|-- "
                if isinstance(value, dict) and "path" not in value:
                    lines.append(prefix + connector + name)
                    walk(value, prefix + ("    " if last else "|   "))
                else:
                    rec = value
                    size_kb = rec["bytes"] / 1024.0
                    reason = rec.get("reason", "")
                    lines.append(
                        f"{prefix}{connector}{name}  "
                        f"[{rec['priority']} p={rec['probability']:.2f}] "
                        f"~{rec['tokens_estimate']:,} tok · {size_kb:.1f}KB — {reason}"
                    )

        walk(tree, "")

    lines.append("")
    lines.append(f"Selection order (budget: {budget_s}):")
    if not result.get("ordered"):
        lines.append("  (none)")
    for item in result.get("ordered", []):
        lines.append(
            f"  {item['rank']:>2}. [{item['priority']:<6}] {item['path']} "
            f"(~{item['tokens_estimate']:,} tok, cumulative ~{item['cumulative_tokens']:,})"
        )
    if result.get("root_dirs"):
        lines.append("Root dirs: " + ", ".join(result["root_dirs"]))
    if result.get("budget_dropped"):
        lines.append(
            f"Dropped for budget ({len(result['budget_dropped'])}): "
            + ", ".join(d["path"] for d in result["budget_dropped"][:8])
        )
    lines.append(
        f"Total selection estimate: ~{totals.get('tokens_estimate', 0):,} tokens "
        f"({totals.get('bytes', 0):,} bytes, {totals.get('selected_files', 0)} files)"
    )
    return "\n".join(lines)


def render_list(result: dict[str, Any]) -> str:
    lines: list[str] = []
    budget = result.get("budget_tokens")
    lines.append(
        f"SELECTION ORDER — {result.get('task', '').strip()} | mode={result.get('mode')} | "
        f"min={result.get('min_priority')} | budget="
        + ("unlimited" if budget is None else f"{budget:,}")
    )
    for item in result.get("ordered", []):
        rec = next((r for r in result["files"] if r["path"] == item["path"]), None)
        reason = rec.get("reason", "") if rec else ""
        prio = item["priority"]
        lines.append(
            f"{item['rank']:>2}. [{prio:<6}] {item['path']} ~{item['tokens_estimate']:,} tok "
            f"p={item['probability']:.2f} — {reason}"
        )
    if not lines:
        lines.append("(no files selected)")
    if result.get("budget_dropped"):
        lines.append(
            f"Budget dropped ({len(result['budget_dropped'])}): "
            + ", ".join(d["path"] for d in result["budget_dropped"][:6])
        )
    lines.append(
        f"Total: ~{result['totals']['tokens_estimate']:,} tokens across "
        f"{result['totals']['selected_files']} files (mode={result['mode']})"
    )
    return "\n".join(lines)


# ─────────────────────────── CLI / manifest wiring ───────────────────────────

def _read_json_params() -> dict[str, Any] | None:
    """Manifest tool contract: JSON params from argv[1] (file or literal) or stdin."""
    args = sys.argv[1:]
    if len(args) == 1:
        arg = args[0]
        if arg.lstrip().startswith("{"):
            try:
                return json.loads(arg)
            except json.JSONDecodeError:
                return None
        if not arg.startswith("-") and Path(arg).is_file():
            try:
                return json.loads(Path(arg).read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError):
                return None
    if not args and not sys.stdin.isatty():
        try:
            raw = sys.stdin.read()
            if raw.strip():
                return json.loads(raw)
        except (OSError, json.JSONDecodeError):
            return None
    return None


def _as_path_list(value: Any) -> list[str]:
    if not value:
        return []
    if isinstance(value, str):
        return [p.strip() for p in value.split(",") if p.strip()]
    if isinstance(value, (list, tuple, set)):
        out: list[str] = []
        for item in value:
            out.extend(_as_path_list(item))
        return out
    return [str(value)]


def _run_manifest(params: dict[str, Any]) -> int:
    try:
        task = params.get("task") or ""
        task_file = params.get("task_file") or params.get("taskFile")
        if not task and task_file:
            task = Path(str(task_file)).read_text(encoding="utf-8")
        if not str(task).strip():
            raise ValueError("task or task_file is required")
        root = params.get("path") or params.get("root") or "."
        fmt = params.get("format") or "list"
        live = bool(params.get("live", False))
        offline = params.get("offline", params.get("mock", False))
        if offline:
            live = False
        budget = params.get("budget_tokens")
        exclude = _as_path_list(params.get("exclude")) + _as_path_list(
            params.get("exclude_paths")
        ) + _as_path_list(params.get("pinned"))
        max_files_raw = params.get("max_files")
        result = discover(
            str(task),
            root,
            live=live,
            model=str(params.get("model") or DEFAULT_MODEL),
            budget_tokens=int(budget) if budget is not None else None,
            threshold=float(params.get("threshold", 0.5)),
            max_candidates=int(params.get("max_candidates", 80)),
            max_file_bytes=int(params.get("max_file_bytes", 512 * 1024)),
            excerpt_chars=int(params.get("excerpt_chars", 400)),
            min_priority=str(params.get("min_priority") or DEFAULT_MIN_PRIORITY),
            max_files=int(max_files_raw) if max_files_raw is not None else None,
            exclude_paths=exclude,
            timeout=float(params.get("timeout", 60.0)),
            strict_live=bool(params.get("strict_live", False)),
        )
        out: dict[str, Any] = {"success": True}
        out.update(result)
        renderems = {
            "tree": render_tree(result),
            "list": render_list(result),
            "json": render_tree(result),
        }
        out["tree"] = renderems.get(fmt, render_tree(result))
        out["pin_tree"] = render_tree(result)
        out["format"] = fmt
        print(json.dumps(out, indent=2))
        return 0
    except SnapError as exc:
        print(json.dumps({"success": False, "error": str(exc), "detail": exc.to_dict()}, indent=2))
        return 3
    except Exception as exc:  # noqa: BLE001
        print(json.dumps({"success": False, "error": f"{type(exc).__name__}: {exc}"}, indent=2))
        return 2


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="subq_discover.py",
        description="Select files to PIN for a task using SubQ Snap (or offline heuristics).",
    )
    p.add_argument("--task", help="Task description (or use --task-file).")
    p.add_argument("--task-file", help="Read task description from a file.")
    p.add_argument("--path", "--root", dest="path", default=".", help="Repository root (default .).")
    p.add_argument("--format", choices=["list", "tree", "json"], default="list",
                   help="Output format (default list; tree for human tree view).")
    p.add_argument("--budget-tokens", type=int, default=DEFAULT_BUDGET_TOKENS,
                   help=f"Max total estimated tokens to pin (default {DEFAULT_BUDGET_TOKENS:,}).")
    p.add_argument("--threshold", type=float, default=0.5, help="Selection probability threshold (default 0.5).")
    p.add_argument("--min-priority", choices=["HIGH", "MEDIUM", "LOW"], default=DEFAULT_MIN_PRIORITY,
                   help="Minimum selected priority (default HIGH).")
    p.add_argument("--max-files", type=int, default=None, help="Cap selected pin count.")
    p.add_argument("--exclude", default="", help="Comma-separated paths to exclude (already pinned).")
    p.add_argument("--pinned", default="", help="Alias for --exclude (already pinned paths).")
    p.add_argument("--max-candidates", type=int, default=80, help="Max candidates sent to Snap / evaluated.")
    p.add_argument("--max-file-bytes", type=int, default=512 * 1024, help="Skip files larger than this.")
    p.add_argument("--excerpt-chars", type=int, default=400, help="Per-file excerpt chars in Snap state.")
    p.add_argument("--model", default=DEFAULT_MODEL, help=f"Snap model ID (default {DEFAULT_MODEL}).")
    p.add_argument("--timeout", type=float, default=60.0, help="Snap HTTP timeout seconds.")
    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--offline", action="store_true", help="Deterministic heuristic mode (default).")
    mode.add_argument("--mock", action="store_true", help="Alias for --offline.")
    mode.add_argument("--live", action="store_true", help="Call SubQ Snap (POST /v1/systemone).")
    p.add_argument("--strict-live", action="store_true", help="Fail instead of heuristic fallback if Snap errors.")
    p.add_argument("--quiet", action="store_true", help="Suppress fallback/retry notices on stderr.")
    return p


def main(argv: list[str] | None = None) -> int:
    if argv is None:
        params = _read_json_params()
        if params is not None:
            return _run_manifest(params)
        argv = sys.argv[1:]
    parser = build_arg_parser()
    args = parser.parse_args(argv)
    task = args.task or ""
    if not task and args.task_file:
        try:
            task = Path(args.task_file).read_text(encoding="utf-8")
        except OSError as exc:
            print(f"error: cannot read task file: {exc}", file=sys.stderr)
            return 2
    if not task.strip():
        parser.error("--task or --task-file is required")

    log_fn = None if args.quiet else (lambda msg: print(f"[subq_discover] {msg}", file=sys.stderr))
    try:
        result = discover(
            task,
            args.path,
            live=args.live,
            model=args.model,
            budget_tokens=args.budget_tokens,
            threshold=args.threshold,
            max_candidates=args.max_candidates,
            max_file_bytes=args.max_file_bytes,
            excerpt_chars=args.excerpt_chars,
            min_priority=args.min_priority,
            max_files=args.max_files,
            exclude_paths=_as_path_list(args.exclude) + _as_path_list(args.pinned),
            timeout=args.timeout,
            strict_live=args.strict_live,
            log_fn=log_fn,
        )
    except SnapError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 3
    except Exception as exc:  # noqa: BLE001
        print(f"error: {type(exc).__name__}: {exc}", file=sys.stderr)
        return 2

    if args.format == "json":
        out = dict(result)
        out["pin_tree"] = render_tree(result)
        print(json.dumps(out, indent=2))
    elif args.format == "list":
        print(render_list(result))
    else:
        print(render_tree(result))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
