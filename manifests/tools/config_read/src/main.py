#!/usr/bin/env python3
"""Structured config without jq or yq."""
from __future__ import annotations

import configparser
import json
import re
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, tool  # noqa: E402


SECRET = re.compile(r"(?i)(pass(word|wd)?|secret|token|api_?key|private_?key|credential)s?$")


def load(p: Path):
    text = p.read_text()
    if p.suffix == ".toml":
        return tomllib.loads(text)
    if p.suffix in (".json", ".jsonc"):
        return json.loads(re.sub(r"^\s*//.*$", "", text, flags=re.M))
    if p.suffix in (".ini", ".cfg", ".conf", ".service", ".timer", ".socket", ".desktop"):
        c = configparser.RawConfigParser(strict=False, allow_no_value=True, delimiters=("=",))
        c.optionxform = str
        c.read_string(text if text.lstrip().startswith("[") or "\n[" in text else "[top]\n" + text)
        return {s: dict(c[s]) for s in c.sections()}
    pairs = re.findall(r"^\s*(?:export\s+)?([A-Za-z_]\w*)\s*=\s*(.*?)\s*$", text, re.M)
    if pairs:
        return {k: v.strip("\"'") for k, v in pairs}
    raise Fail(f"cannot tell how to read {p.name}")


def mask(v, key=""):
    if isinstance(v, dict):
        return {k: mask(x, k) for k, x in v.items()}
    if isinstance(v, list):
        return [mask(x, key) for x in v]
    return f"<hidden, {len(str(v))} characters>" if v and SECRET.search(key) else v


def shape(v, depth=0):
    if isinstance(v, dict) and depth < 4:
        return {k: shape(x, depth + 1) for k, x in v.items()}
    return f"{type(v).__name__}[{len(v)}]" if isinstance(v, (dict, list)) else type(v).__name__


@tool
def main(file: str, path: str = "", reveal: bool = False):
    try:
        at = load(Path(file))
    except (ValueError, configparser.Error) as e:
        raise Fail(f"{file}: {e}") from None
    if not path:
        return {"shape": shape(at)}
    done, rest, key = [], path, ""
    while rest:
        options = [str(k) for k in (at if isinstance(at, dict) else range(len(at)) if isinstance(at, list) else [])]
        key = next((o for o in sorted(options, key=len, reverse=True) if rest == o or rest.startswith(o + ".")), None)
        if key is None:
            raise Fail(f"nothing at {path}; after {'.'.join(done) or 'the top'} there is: {', '.join(options[:40]) or 'a plain value'}")
        at = at[int(key)] if isinstance(at, list) else at[key]
        done.append(key)
        rest = rest[len(key) + 1:]
    return {"path": path, "found": at if reveal else mask(at, key)}
