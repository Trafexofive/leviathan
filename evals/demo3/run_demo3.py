#!/usr/bin/env python3
"""Demo 3 — whole-corpus contradiction sweep (live SubQ Savant or offline mock).

Sends every document in evals/demo3/corpus in ONE request and asks for all
cross-document contradictions with quotes + doc ids. Scores against planted
ground truth; writes report JSON + markdown.

Usage:
  python3 evals/demo3/run_demo3.py --live
  python3 evals/demo3/run_demo3.py --mock   # deterministic smoke
"""
from __future__ import annotations
import argparse, json, os, re, sys, time, urllib.request, urllib.error
from pathlib import Path

HERE = Path(__file__).resolve().parent
CORPUS = HERE / "corpus"

def load_key() -> str:
    for path in [os.path.expanduser("~/.config/zsh/secrets.zsh"), os.path.expanduser("~/.zshrc")]:
        try:
            for line in open(path):
                m = re.search(r'SUBQ_API_KEY=["\']?([^"\'\s]+)', line)
                if m: return m.group(1)
        except OSError: pass
    return os.environ.get("SUBQ_API_KEY", "")

def call_llm(corpus_text: str, key: str, model: str, base: str, max_tokens: int, timeout: int) -> dict:
    sys_prompt = (
        "You are a meticulous document analyst. You receive a complete corpus of documents inline, "
        "each delimited by <<<DOC id>>> ... <<<END>>>. Find: (1) every pair of statements in DIFFERENT "
        "documents that contradict each other (different values for the same policy/quantity); "
        "quote both statements verbatim and cite exact doc ids; (2) claims that appear in only one "
        "document and are unsupported elsewhere. Be exhaustive; do not invent. Return ONLY JSON in "
        "this shape: {\"contradictions\":[{\"id_a\":\"DOC-01\",\"quote_a\":\"...\",\"id_b\":\"DOC-02\","
        "\"quote_b\":\"...\",\"topic\":\"...\"}],\"singletons\":[{\"id\":\"DOC-25\",\"quote\":\"...\"}]}"
    )
    body = {
        "model": model,
        "temperature": 1.0,
        "max_tokens": max_tokens,
        "messages": [
            {"role": "system", "content": sys_prompt},
            {"role": "user", "content": "FULL CORPUS:\n\n" + corpus_text},
        ],
    }
    req = urllib.request.Request(base.rstrip("/") + "/chat/completions", data=json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json", "Authorization": "Bearer " + key})
    t0 = time.time()
    with urllib.request.urlopen(req, timeout=timeout) as r:
        data = json.loads(r.read())
    elapsed = time.time() - t0
    msg = (data.get("choices") or [{}])[0].get("message") or {}
    content = msg.get("content", "")
    if isinstance(content, list):
        content = "".join(p.get("text", "") for p in content if isinstance(p, dict))
    return {"response": data, "content": content, "elapsed_s": round(elapsed, 2)}

def extract_json(text: str):
    # prefer fenced json, then whole, then first balanced object
    m = re.search(r"```(?:json)?\s*(\{.*?\})\s*```", text, re.S)
    if m:
        try: return json.loads(m.group(1))
        except Exception: pass
    try: return json.loads(text)
    except Exception: pass
    start = text.find("{")
    while start >= 0:
        depth = 0; in_str = False; esc = False
        for i in range(start, len(text)):
            c = text[i]
            if esc: esc = False; continue
            if c == "\\": esc = True; continue
            if c == '"': in_str = not in_str; continue
            if in_str: continue
            if c == "{": depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    try: return json.loads(text[start:i+1])
                    except Exception: break
        start = text.find("{", start + 1)
    return None

def norm_doc(s: str) -> str:
    m = re.search(r"DOC-?(\d+)", str(s).upper())
    return f"DOC-{int(m.group(1)):02d}" if m else str(s).strip()

def evaluate(parsed: dict, gt: dict) -> dict:
    cons = parsed.get("contradictions", []) if isinstance(parsed, dict) else []
    singles = parsed.get("singletons", []) if isinstance(parsed, dict) else []
    gt_pairs = {}
    for p in gt["pairs"]:
        gt_pairs[frozenset(p["docs"])] = p
    matched = {}
    matched_entries = []
    for c in cons:
        if not isinstance(c, dict): continue
        a, b = norm_doc(c.get("id_a", c.get("doc_a", c.get("id_1", "")))), norm_doc(c.get("id_b", c.get("doc_b", c.get("id_2", ""))))
        key = frozenset([a, b])
        if key in gt_pairs:
            pid = gt_pairs[key]["id"]
            matched[pid] = matched.get(pid, 0) + 1
            matched_entries.append({"id": pid, "topic": gt_pairs[key]["topic"], "reported": c})
    gt_single_quotes = [s["quote"].lower() for s in gt["singletons"]]
    found_singles = []
    for s in singles:
        q = str(s.get("quote", "") if isinstance(s, dict) else s).lower()
        for g in gt_single_quotes:
            if g in q or q in g:
                found_singles.append(g)
    recall = len(matched) / len(gt_pairs) if gt_pairs else 0.0
    precision = len(matched_entries) / len(cons) if cons else 0.0
    return {
        "reported_contradictions": len(cons),
        "reported_singletons": len(singles),
        "true_pairs_found": len(matched),
        "true_pairs_total": len(gt_pairs),
        "recall": round(recall, 3),
        "precision_if_all_true_found": round(precision, 3),
        "matched": matched_entries,
        "singletons_found": sorted(set(found_singles)),
        "singletons_total": len(gt_single_quotes),
    }

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--live", action="store_true")
    ap.add_argument("--mock", action="store_true")
    ap.add_argument("--model", default="subq-savant-1.4")
    ap.add_argument("--base", default="https://api.subq.ai/v1")
    ap.add_argument("--max-tokens", type=int, default=16384)
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--out", default=str(HERE / "result.json"))
    args = ap.parse_args()
    docs = []
    for p in sorted(CORPUS.glob("DOC-*.md")):
        docs.append(f"<<<{p.stem}>>>\n{p.read_text()}\n<<<END>>>")
    corpus_text = "\n\n".join(docs)
    gt = json.loads((CORPUS / "ground_truth.json").read_text())
    parsed = None; raw = ""; elapsed = 0.0; model_used = args.model
    if args.mock:
        # deterministic planted answer for scoring/parser smoke
        cs = []
        for i, p in enumerate(gt["pairs"]):
            cs.append({"id_a": p["docs"][0], "quote_a": f"value {p['values'][0]}", "id_b": p["docs"][1], "quote_b": f"value {p['values'][1]}", "topic": p["topic"]})
        parsed = {"contradictions": cs, "singletons": gt["singletons"]}
        elapsed = 0.01
    elif args.live:
        key = load_key()
        if not key:
            print("SUBQ_API_KEY not found", file=sys.stderr); return 2
        r = call_llm(corpus_text, key, args.model, args.base, args.max_tokens, args.timeout)
        raw = r["content"]; elapsed = r["elapsed_s"]; model_used = r["response"].get("model", args.model)
        parsed = extract_json(raw)
    else:
        print("use --live or --mock", file=sys.stderr); return 2
    ev = evaluate(parsed or {}, gt)
    out = {
        "demo": "demo3-contradiction",
        "model": model_used,
        "corpus_docs": len(docs),
        "corpus_chars": len(corpus_text),
        "elapsed_s": elapsed,
        "parsed": parsed,
        "evaluation": ev,
        "raw_excerpt": raw[:4000],
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S UTC", time.gmtime()),
        "commit": os.popen("git rev-parse --short HEAD 2>/dev/null").read().strip(),
    }
    Path(args.out).write_text(json.dumps(out, indent=2))
    print(json.dumps({k: out[k] for k in ("model", "corpus_docs", "corpus_chars", "elapsed_s")}, indent=2))
    print(json.dumps(ev, indent=2)[:2000])
    return 0 if parsed is not None else 1

if __name__ == "__main__":
    raise SystemExit(main())
