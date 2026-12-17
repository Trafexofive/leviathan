# Voice — STT/TTS provider abstraction

Share one voice layer between the CLI (`leviathan voice …`) and chat
(`/voice …`). Providers are selected by env/config; no keys are stored in
repo files.

## CLI

```bash
leviathan voice status
leviathan voice transcribe <audio-file> [--provider openai|command] [--model m]
leviathan voice speak "<text>" [--out out.mp3] [--provider openai|command|espeak]
                                 [--voice Fritz-PlayAI] [--model playai-tts]
```

Chat: `/voice` (status), `/voice transcribe <audio>`, `/voice speak <text>`.
`/voice speak` writes `/tmp/leviathan-tts-<pid>.mp3` and reports the path.

## Providers

| Kind | Provider | Transport / env |
|---|---|---|
| STT | `openai` (default if key) | `POST {base}/audio/transcriptions` multipart via curl. Defaults to Groq free tier: `base=https://api.groq.com/openai/v1`, `model=whisper-large-v3-turbo`, key `GROQ_API_KEY` (or `LEVIATHAN_STT_API_KEY`). Any self-hosted OpenAI-compatible whisper server works: set `LEVIATHAN_STT_BASE_URL`. |
| STT | `command` (default if `LEVIATHAN_STT_CMD` set) | Shell template with `{audio}`, `{model}`, `{language}` placeholders, e.g. `whisper-cli -m /models/ggml-base.bin -f {audio} -nt`. If output is JSON with `text`, extracted automatically. |
| TTS | `openai` (default if key) | `POST {base}/audio/speech` JSON (`model`, `input`, `voice`, `response_format=mp3`) via curl. Defaults to Groq `playai-tts`/`Fritz-PlayAI`; point `LEVIATHAN_TTS_BASE_URL` at a self-hosted Kokoro-FastAPI endpoint for local TTS. |
| TTS | `command` (default if `LEVIATHAN_TTS_CMD` set) | Shell template with `{out}`, `{text}`, `{voice}` placeholders, e.g. `piper --model /models/en_US.onnx --output_file {out}`. |
| TTS | `espeak` (fallback) | Local `espeak-ng -v <voice> -w <out> <text>` when no key/command configured. |

Env vars: `LEVIATHAN_STT_{PROVIDER,BASE_URL,API_KEY,MODEL,CMD}`,
`LEVIATHAN_TTS_{PROVIDER,BASE_URL,API_KEY,MODEL,VOICE,CMD}` (fallback
`GROQ_API_KEY`).

## Notes / limits

- No audio capture/playback loop is wired into the TUI yet: `/voice transcribe`
  takes an audio path and returns text in a notice; `/voice speak` writes an
  audio file. A future mic/speaker loop can call the same `voice::transcribe` /
  `voice::synthesize` functions.
- Cloud provider path uses `curl` on the host (no extra C++ TLS dependency).
  Local `command`/`espeak` paths are self-hosted and need no network.
- Keys are passed as argv to curl, never printed in notices/logs.

## Offline verification

```bash
LEVIATHAN_STT_PROVIDER=command LEVIATHAN_STT_CMD="printf '{\"text\":\"ok\"}'" \
  leviathan voice transcribe /etc/hosts
LEVIATHAN_TTS_PROVIDER=command LEVIATHAN_TTS_CMD="printf audio > {out}" \
  leviathan voice speak "hello" --out /tmp/v.mp3 && ls -l /tmp/v.mp3
```
