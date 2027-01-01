#!/usr/bin/env python3
"""What a class in some jar really looks like. No guessing from another version."""
from __future__ import annotations

import fnmatch
import json
import os
import re
import zipfile
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, head, run, tool  # noqa: E402

CACHE = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "leviathan/java_api.json"


def jars(where: list[str]) -> list[Path]:
    home = Path(os.environ.get("GRADLE_USER_HOME") or Path.home() / ".gradle")
    roots = [Path(w).expanduser() for w in where] or [Path("libs"), Path("build"), Path("lib"), home / "caches", Path.home() / ".m2/repository"]
    found: list[Path] = []
    for r in roots:
        found += [r] if r.suffix == ".jar" else r.rglob("*.jar") if r.is_dir() else []
    return [j.resolve() for j in found if j.is_file()]


def index(found: list[Path]) -> dict[str, list[str]]:
    """Class names per jar, remembered: a Gradle cache holds hundreds."""
    try:
        old = json.loads(CACHE.read_text())
    except (OSError, ValueError):
        old = {}
    new, fresh = {}, False
    for j in found:
        st = j.stat()
        key = f"{j}|{st.st_size}|{int(st.st_mtime)}"
        if key not in old:
            fresh = True
            try:
                with zipfile.ZipFile(j) as z:
                    old[key] = [n for n in z.namelist() if n.endswith((".class", ".java")) and "META-INF" not in n]
            except (zipfile.BadZipFile, OSError):
                old[key] = []
        new[key] = old[key]
    if fresh:
        CACHE.parent.mkdir(parents=True, exist_ok=True)
        CACHE.with_suffix(".tmp").write_text(json.dumps({**{k: v for k, v in old.items() if Path(k.split("|")[0]).exists()}}))
        CACHE.with_suffix(".tmp").replace(CACHE)
    return {k.split("|")[0]: v for k, v in new.items()}


@tool
def main(name: str, member: str = "", source: bool = False, private: bool = False, jars_: list = (), limit: int = 30, max_chars: int = 12000):
    found = jars(list(jars_))
    if not found:
        raise Fail("no jars here; build the project once, or name them in jars")
    want = name.replace(".", "/").removesuffix("/class")
    inner = want.replace("$", "\\$")
    exact = re.compile(rf"(^|.*/){inner}\.(class|java)") if not re.search(r"[*?]", want) else re.compile(fnmatch.translate("*" + want + ".*"))
    hits: dict[str, dict[str, list[str]]] = {}
    for jar, names in index(found).items():
        for n in names:
            if exact.fullmatch(n):
                cls, kind = n.rsplit(".", 1)
                hits.setdefault(cls.replace("/", "."), {}).setdefault(kind, []).append(jar)
    compiled = {c: k for c, k in hits.items() if "class" in k}
    if not hits:
        near = sorted({n.rsplit(".", 1)[0].replace("/", ".") for names in index(found).values() for n in names if want.rsplit("/", 1)[-1].lower() in n.rsplit("/", 1)[-1].lower()}, key=len)
        raise Fail(f"no class {name} in {len(found)} jars", close=near[:15])
    if len(compiled) > 1 or re.search(r"[*?]", want):
        return {"jars_searched": len(found), "count": len(hits), "classes": [{"class": c, "jar": Path(next(iter(k.values()))[0]).name} for c, k in sorted(hits.items())[:limit]]}
    cls, where = next(iter((compiled or hits).items()))
    out: dict = {"class": cls, "jar": where.get("class", where.get("java"))[0], "also_in": len(where.get("class", [])) - 1 if "class" in where else 0}
    if source:
        outer = cls.split("$")[0]
        src = next((j for j, names in index(found).items() if outer.replace(".", "/") + ".java" in names), None)
        if not src:
            raise Fail(f"no sources jar holds {outer}; without source: true you get its signatures", **out)
        with zipfile.ZipFile(src) as z:
            lines = z.read(outer.replace(".", "/") + ".java").decode(errors="replace").splitlines()
        if member:
            keep: list[str] = []
            for i, l in enumerate(lines):
                if re.search(rf"\b{re.escape(member)}\s*[(=;]", l) and re.match(r"\s{1,8}[\w@<]", l) and not re.match(r"\s*(return|if|else|this\.)", l):
                    depth, end = 0, i
                    for end in range(i, min(i + 120, len(lines))):
                        depth += lines[end].count("{") - lines[end].count("}")
                        if depth <= 0 and re.search(r"[;}]\s*$", lines[end]):
                            break
                    keep += [f"{k + 1}: {lines[k]}" for k in range(i, end + 1)] + [""]
            lines = keep or [f"no {member} in the source"]
        return {**out, "source_jar": Path(src).name, "source": head("\n".join(lines), max_chars)}
    if "class" not in where:
        raise Fail("only its source is here; ask with source: true", **out)
    text = run(["javap", "-private" if private else "-protected", "-cp", where["class"][0], cls]).stdout
    rows = [l.strip().rstrip(";{").strip() for l in text.splitlines()[1:] if l.strip() not in ("}", "")]
    decl, members = rows[0], [r for r in rows[1:] if not member or re.search(rf"\b{re.escape(member)}\b", r)]
    if member and not members:
        raise Fail(f"{cls} has no {member}", declaration=decl, members=[re.sub(r"\(.*", "", r).split(" ")[-1] for r in rows[1:]][:80])
    return {**out, "declaration": decl, "count": len(members), "members": head("\n".join(members), max_chars)}
