---
name: local-llm-serving
description: Serving a model on your own GPU with llama.cpp.
---
- It fits when weights + KV cache + about 600 MiB stay under free memory. gguf_info does the sum. Partly offloaded layers cost most of the speed.
- KV cache grows with context and slots: -c is shared by --parallel slots. An agent wants one slot and the whole window.
- --cache-type-k q8_0 --cache-type-v q8_0 halves the cache and needs flash attention.
- Prompt speed decides how an agent feels. Keep the prefix stable so the cache hits; a changed first line rereads everything.
- -ub 1024 or 2048 speeds up long prompts and costs memory.
- --jinja uses the model own chat template. Wrong template looks like a stupid model.
- Small models: temperature 0.6 or lower, short prompts, few tools, json_schema for anything you parse.
- Compare builds with llm_server bench, same prompt length, twice.
