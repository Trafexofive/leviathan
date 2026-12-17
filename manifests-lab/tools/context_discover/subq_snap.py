#!/usr/bin/env python3
"""Minimal SubQ Snap (Decisions API) client + request/response codec.

API facts (verified against docs.subq.ai, 2026-12):
  POST https://api.subq.ai/v1/systemone   (NOT OpenAI-compatible)
  Auth: Authorization: Bearer $SUBQ_API_KEY
  Body: {model, state, questions: {name: {type, instructions, criteria?}}, images?}
  Model: subq-snap-1.3 (384K input token window)
  Question types: noul (yes/no -> .noul), choice (2-2500 -> .choice/.probabilities/
  .confidence), score (2-10 ordered levels -> .score/.legend/.probabilities/.confidence)
  Response: {model, answers: {name: {...}}, usage: {input_tokens, output_tokens}}
  Errors: {"detail": {"error_type": ..., "message": ...}} with HTTP 400/401/402/403/
  413/422/429/5xx; 429/5xx retryable with exponential backoff (no Retry-After).
"""
from __future__ import annotations

import json
import os
import random
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any, Callable

DEFAULT_BASE_URL = "https://api.subq.ai/v1"
DEFAULT_MODEL = "subq-snap-1.3"
SYSTEMONE_PATH = "/systemone"

QUESTION_TYPES = {"noul", "choice", "score"}
MAX_QUESTIONS = 256
MAX_OPTIONS = 2500
MIN_OPTIONS = 2
MAX_SCORE_LEVELS = 10
MIN_SCORE_LEVELS = 2
MAX_NAME_LEN = 100

SECRETS_FILES = (
    Path.home() / ".config" / "zsh" / "secrets.zsh",
    Path.home() / ".config" / "zsh" / "secrets.sh",
)
_SECRET_NAMES = ("SUBQ_API_KEY", "SUBQ_API")


class SnapError(RuntimeError):
    """Structured Snap failure. Never contains credentials."""

    def __init__(
        self,
        message: str,
        *,
        status: int | None = None,
        error_type: str | None = None,
        retryable: bool = False,
    ) -> None:
        super().__init__(message)
        self.status = status
        self.error_type = error_type
        self.retryable = retryable

    def to_dict(self) -> dict[str, Any]:
        return {
            "error": str(self),
            "status": self.status,
            "error_type": self.error_type,
            "retryable": self.retryable,
        }


def _parse_secrets_file(path: Path) -> str | None:
    """Read a single SUBQ key from a zsh secrets file without executing it."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("export "):
            line = line[len("export ") :].lstrip()
        if "=" not in line:
            continue
        name, _, value = line.partition("=")
        name = name.strip()
        if name not in _SECRET_NAMES:
            continue
        value = value.strip().rstrip(";").strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
            value = value[1:-1]
        if value:
            return value
    return None


def resolve_api_key(env: dict[str, str] | None = None) -> str | None:
    """Find SUBQ_API_KEY from env, then ~/.config/zsh/secrets.zsh (no shell exec)."""
    env = os.environ if env is None else env
    for name in _SECRET_NAMES:
        val = env.get(name, "").strip()
        if val:
            return val
    for path in SECRETS_FILES:
        val = _parse_secrets_file(path)
        if val:
            return val
    return None


def normalize_questions(questions: dict[str, Any]) -> dict[str, Any]:
    """Validate and normalize a Snap questions mapping."""
    if not isinstance(questions, dict) or not questions:
        raise ValueError("questions must be a non-empty object")
    if len(questions) > MAX_QUESTIONS:
        raise ValueError(f"questions count {len(questions)} exceeds limit {MAX_QUESTIONS}")
    out: dict[str, Any] = {}
    for name, q in questions.items():
        if not isinstance(name, str) or not name or len(name) > MAX_NAME_LEN:
            raise ValueError(f"question name must be 1..{MAX_NAME_LEN} chars: {name!r}")
        if not isinstance(q, dict):
            raise ValueError(f"question {name!r} must be an object")
        qtype = q.get("type")
        if qtype not in QUESTION_TYPES:
            raise ValueError(f"question {name!r}: invalid type {qtype!r}")
        instructions = q.get("instructions")
        if not isinstance(instructions, str) or not instructions.strip():
            raise ValueError(f"question {name!r}: instructions required")
        norm: dict[str, Any] = {"type": qtype, "instructions": instructions}
        criteria = q.get("criteria")
        if qtype == "noul":
            if criteria is not None:
                if not isinstance(criteria, dict):
                    raise ValueError(f"question {name!r}: noul criteria must be an object")
                norm["criteria"] = criteria
        elif qtype == "choice":
            if not isinstance(criteria, dict):
                raise ValueError(f"question {name!r}: choice criteria must be an option->description map")
            if not (MIN_OPTIONS <= len(criteria) <= MAX_OPTIONS):
                raise ValueError(
                    f"question {name!r}: choice needs {MIN_OPTIONS}..{MAX_OPTIONS} options, got {len(criteria)}"
                )
            norm["criteria"] = criteria
        elif qtype == "score":
            if not isinstance(criteria, list):
                raise ValueError(f"question {name!r}: score criteria must be ordered list of levels")
            if not (MIN_SCORE_LEVELS <= len(criteria) <= MAX_SCORE_LEVELS):
                raise ValueError(
                    f"question {name!r}: score needs {MIN_SCORE_LEVELS}..{MAX_SCORE_LEVELS} levels, got {len(criteria)}"
                )
            norm["criteria"] = criteria
        out[name] = norm
    return out


def build_decision_request(
    state: Any,
    questions: dict[str, Any],
    model: str = DEFAULT_MODEL,
    images: list[dict[str, str]] | None = None,
) -> dict[str, Any]:
    """Build a validated POST /v1/systemone request body."""
    if not isinstance(state, (str, dict, list)):
        raise ValueError("state must be text, object, or array")
    if isinstance(state, str) and not state.strip():
        raise ValueError("state text must not be empty")
    req: dict[str, Any] = {
        "model": model or DEFAULT_MODEL,
        "state": state,
        "questions": normalize_questions(questions),
    }
    if images is not None:
        if len(images) > 16:
            raise ValueError("images: max 16 per request")
        req["images"] = images
    return req


def parse_decision_response(
    payload: Any,
    *,
    expected_questions: list[str] | None = None,
) -> dict[str, Any]:
    """Validate a Snap response; returns {model, answers, usage} or raises SnapError."""
    if not isinstance(payload, dict):
        raise SnapError("Snap response is not a JSON object", error_type="invalid_response")
    if "detail" in payload and "answers" not in payload:
        detail = payload.get("detail")
        if isinstance(detail, dict):
            raise SnapError(
                str(detail.get("message") or detail),
                error_type=str(detail.get("error_type") or "api_error"),
            )
        raise SnapError(str(detail), error_type="api_error")
    answers = payload.get("answers")
    if not isinstance(answers, dict):
        raise SnapError("Snap response missing 'answers' object", error_type="invalid_response")
    if expected_questions is not None:
        missing = [q for q in expected_questions if q not in answers]
        if missing:
            raise SnapError(
                f"Snap response missing answers for: {', '.join(missing[:8])}",
                error_type="invalid_response",
            )
    normalized: dict[str, Any] = {}
    for name, ans in answers.items():
        if not isinstance(ans, dict):
            raise SnapError(f"answer {name!r} is not an object", error_type="invalid_response")
        qtype = ans.get("type")
        if qtype == "noul":
            try:
                prob = float(ans["noul"])
            except (KeyError, TypeError, ValueError) as exc:
                raise SnapError(f"answer {name!r}: invalid noul value", error_type="invalid_response") from exc
            normalized[name] = {"type": "noul", "noul": max(0.0, min(1.0, prob))}
        elif qtype == "choice":
            choice = ans.get("choice")
            probs = ans.get("probabilities") or {}
            conf = ans.get("confidence")
            if choice is None:
                raise SnapError(f"answer {name!r}: missing choice", error_type="invalid_response")
            normalized[name] = {
                "type": "choice",
                "choice": choice,
                "probabilities": probs,
                "confidence": float(conf) if conf is not None else None,
            }
        elif qtype == "score":
            try:
                score = float(ans["score"])
            except (KeyError, TypeError, ValueError) as exc:
                raise SnapError(f"answer {name!r}: invalid score value", error_type="invalid_response") from exc
            normalized[name] = {
                "type": "score",
                "score": score,
                "legend": ans.get("legend") or {},
                "probabilities": ans.get("probabilities") or {},
                "confidence": float(ans["confidence"]) if ans.get("confidence") is not None else None,
            }
        else:
            # Unknown answer shape: preserve raw for forward compatibility.
            normalized[name] = dict(ans)
    usage = payload.get("usage") if isinstance(payload.get("usage"), dict) else {}
    return {
        "model": payload.get("model") or DEFAULT_MODEL,
        "answers": normalized,
        "usage": {
            "input_tokens": int(usage.get("input_tokens") or 0),
            "output_tokens": int(usage.get("output_tokens") or 0),
        },
    }


def _http_post_json(url: str, headers: dict[str, str], body: bytes, timeout: float) -> tuple[int, str]:
    req = urllib.request.Request(url, data=body, headers=headers, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, resp.read().decode("utf-8", errors="replace")
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", errors="replace") if exc.fp else ""
        return exc.code, raw


def request_decision(
    api_key: str,
    state: Any,
    questions: dict[str, Any],
    *,
    model: str = DEFAULT_MODEL,
    base_url: str = DEFAULT_BASE_URL,
    timeout: float = 60.0,
    max_retries: int = 3,
    base_delay: float = 1.0,
    images: list[dict[str, str]] | None = None,
    transport: Callable[[str, dict[str, str], bytes, float], tuple[int, str]] | None = None,
    sleep_fn: Callable[[float], None] = time.sleep,
    log_fn: Callable[[str], None] | None = None,
) -> dict[str, Any]:
    """Call Snap Decisions API with validated request and retry on 429/5xx.

    Returns parsed response. Raises SnapError with structured fields on failure.
    The API key is only placed in the Authorization header — never logged.
    """
    if not api_key:
        raise SnapError("SUBQ_API_KEY is not set", error_type="missing_credentials")
    request = build_decision_request(state, questions, model=model, images=images)
    body = json.dumps(request, separators=(",", ":")).encode("utf-8")
    url = base_url.rstrip("/") + SYSTEMONE_PATH
    headers = {
        "Authorization": f"Bearer {api_key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }
    sender = transport or _http_post_json
    last_error: SnapError | None = None
    attempts = max(1, max_retries + 1)
    for attempt in range(attempts):
        try:
            status, raw = sender(url, headers, body, timeout)
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            last_error = SnapError(
                f"Snap transport error: {type(exc).__name__}: {exc}",
                error_type="transport_error",
                retryable=True,
            )
            status, raw = 0, ""
        else:
            if 200 <= status < 300:
                try:
                    payload = json.loads(raw)
                except json.JSONDecodeError as exc:
                    raise SnapError(
                        f"Snap returned invalid JSON ({len(raw)} bytes)",
                        status=status,
                        error_type="invalid_json",
                    ) from exc
                try:
                    return parse_decision_response(
                        payload, expected_questions=list(request["questions"].keys())
                    )
                except SnapError:
                    raise
            else:
                err_type = None
                message = raw.strip()[:400] or f"HTTP {status}"
                try:
                    parsed = json.loads(raw)
                    detail = parsed.get("detail") if isinstance(parsed, dict) else None
                    if isinstance(detail, dict):
                        err_type = detail.get("error_type")
                        message = str(detail.get("message") or message)
                except (json.JSONDecodeError, AttributeError):
                    pass
                retryable = status in (429, 500, 502, 503, 504, 529)
                last_error = SnapError(
                    f"Snap HTTP {status}: {message}",
                    status=status,
                    error_type=err_type or ("rate_limit_error" if status == 429 else "api_error"),
                    retryable=retryable,
                )
                if not retryable:
                    raise last_error
        if attempt + 1 < attempts:
            delay = min(30.0, base_delay * (2**attempt)) * (0.75 + random.random() * 0.5)
            if log_fn:
                log_fn(f"Snap retry {attempt + 1}/{attempts - 1} in {delay:.1f}s: {last_error}")
            sleep_fn(delay)
    assert last_error is not None
    raise last_error


__all__ = [
    "DEFAULT_BASE_URL",
    "DEFAULT_MODEL",
    "SnapError",
    "build_decision_request",
    "normalize_questions",
    "parse_decision_response",
    "request_decision",
    "resolve_api_key",
]
