#!/usr/bin/env python3
"""GGUF header reader and fit estimate."""
from __future__ import annotations

import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_shared"))
from modkit import Fail, human, run, tool  # noqa: E402


SCALAR = {0: "B", 1: "b", 2: "H", 3: "h", 4: "I", 5: "i", 6: "f", 7: "?", 10: "Q", 11: "q", 12: "d"}
# type id: name, values per block, bytes per block
TYPES = {0: ("F32", 1, 4), 1: ("F16", 1, 2), 2: ("Q4_0", 32, 18), 3: ("Q4_1", 32, 20), 6: ("Q5_0", 32, 22), 7: ("Q5_1", 32, 24), 8: ("Q8_0", 32, 34), 10: ("Q2_K", 256, 84),
         11: ("Q3_K", 256, 110), 12: ("Q4_K", 256, 144), 13: ("Q5_K", 256, 176), 14: ("Q6_K", 256, 210), 15: ("Q8_K", 256, 292), 16: ("IQ2_XXS", 256, 66), 17: ("IQ2_XS", 256, 74),
         18: ("IQ3_XXS", 256, 104), 19: ("IQ1_S", 256, 56), 20: ("IQ4_NL", 32, 18), 21: ("IQ3_S", 256, 110), 22: ("IQ3_M", 256, 112), 23: ("IQ2_S", 256, 82), 24: ("IQ2_M", 256, 88),
         25: ("IQ4_XS", 256, 136), 26: ("I32", 1, 4), 29: ("IQ1_M", 256, 56), 30: ("BF16", 1, 2)}
CACHE = {"f16": 2.0, "q8_0": 34 / 32, "q4_0": 18 / 32}


class Reader:
    def __init__(self, f):
        self.f = f

    def take(self, fmt: str):
        size = struct.calcsize("<" + fmt)
        raw = self.f.read(size)
        if len(raw) != size:
            raise Fail("the file ends inside its header: an unfinished download?")
        return struct.unpack("<" + fmt, raw)[0]

    def text(self) -> str:
        return self.f.read(self.take("Q")).decode(errors="replace")

    def value(self, kind: int):
        if kind == 8:
            return self.text()
        if kind == 9:
            inner, n = self.take("I"), self.take("Q")
            if inner in SCALAR:
                raw = self.f.read(struct.calcsize(SCALAR[inner]) * n)
                return list(struct.unpack(f"<{n}{SCALAR[inner]}", raw)) if n <= 4096 else f"{n} values"
            items = [self.value(inner) for _ in range(n)]
            return items if n <= 64 else f"{n} values"
        return self.take(SCALAR[kind])


@tool
def main(path: str, ctx: int = 32768, cache_type: str = "f16", free_mib: int = 0, metadata: str = ""):
    with open(path, "rb") as f:
        if f.read(4) != b"GGUF":
            raise Fail(f"{path} is not a GGUF file")
        r = Reader(f)
        version = r.take("I")
        tensors, pairs = r.take("Q"), r.take("Q")
        meta = {}
        for _ in range(pairs):
            key = r.text()
            meta[key] = r.value(r.take("I"))
        mix: Counter = Counter()
        params = weights = 0
        for _ in range(tensors):
            r.text()
            n = 1
            for _ in range(r.take("I")):
                n *= r.take("Q")
            name, block, size = TYPES.get(r.take("I"), ("other", 1, 2))
            r.take("Q")
            params += n
            weights += n * size // block
            mix[name] += n
    arch = meta.get("general.architecture", "?")
    get = lambda k, d=None: meta.get(f"{arch}.{k}", d)
    one = lambda v: max(v) if isinstance(v, list) else v
    layers, width, heads = get("block_count", 0), get("embedding_length", 0), one(get("attention.head_count", 1)) or 1
    kv_heads = one(get("attention.head_count_kv", heads))
    key_len = get("attention.key_length", width // heads)
    value_len = get("attention.value_length", width // heads)
    size = Path(path).stat().st_size
    out: dict = {"name": meta.get("general.name"), "architecture": arch, "gguf_version": version, "file": human(size), "parameters": f"{params / 1e9:.2f} B", "bits_per_weight": round(weights * 8 / params, 2) if params else None,
                 "types": {k: f"{100 * v / params:.0f}%" for k, v in mix.most_common()}, "trained_context": get("context_length"), "layers": layers, "embedding": width, "heads": heads, "kv_heads": kv_heads,
                 "experts": get("expert_count"), "vocabulary": meta.get("tokenizer.ggml.tokens"), "chat_template": "tokenizer.chat_template" in meta, "complete": size >= weights}
    # The upper bound: every layer keeps every position. Sliding windows and recurrent layers need less.
    per_token = layers * kv_heads * (key_len + value_len) * CACHE[cache_type]
    cache = per_token * ctx
    spare = 600 << 20  # compute buffers and the CUDA context
    plan: dict = {"ctx": ctx, "cache_type": cache_type, "weights": human(weights), "kv_cache_at_most": human(cache), "total_at_most": human(weights + cache + spare)}
    if not free_mib:
        try:
            free_mib = int(run(["nvidia-smi", "--query-gpu=memory.free", "--format=csv,noheader,nounits"]).stdout.split()[0])
        except (Fail, IndexError, ValueError):
            pass
    if free_mib:
        free = free_mib << 20
        plan |= {"free": human(free), "fits": weights + cache + spare <= free, "longest_ctx": max(0, int((free - spare - weights) / per_token)) if per_token else None}
        if weights + cache + spare > free and layers:
            plan["gpu_layers"] = max(0, min(layers, int((free - spare) / ((weights + cache) / layers))))
    out["plan"] = plan
    if metadata:
        out["metadata"] = {k: v if len(str(v)) < 600 else str(v)[:600] + "…" for k, v in meta.items() if metadata in k}
    return out
