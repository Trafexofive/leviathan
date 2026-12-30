# LEVIATHAN audit — flash sweep (b83ca1e..fc84c3e)

Independent, adversarial audit. No app source edited, no build/commit.

**What was exercised**

> Note: at audit start `git status` was already dirty with modified `src/ui/scenes/agent_scene.hpp` and `src/ui/scenes/main_scene.hpp` (not touched by this audit; only this new audit file was written).
- Read diffs for recent commits (server WS, voice, chat commands, settings, manifest ops, field prefetch, chat padding/history, help overlays, docs).
- `make -j$(nproc) test-ui-model test-chat-scene test-footer test-prompt-history test-manifest-catalog` → exit 0; targets passed.
- Live CLI tests with isolated `HOME=/tmp/slopaudit-home`, `XDG_CONFIG_HOME=/tmp/slopaudit-config`, `LEVIATHAN_HOME=/tmp/slopaudit-root` (secrets not used/printed).
- Live `leviathan serve` on 127.0.0.1 with a local fake OpenAI endpoint on :11434 and a Python `websockets` client (two connections, queue, idempotency).
- Interactive TUI minutes were not available; TUI findings below are code/test-evidence, not screen captures.

---

## Top real issues (ranked)

### 1. CRITICAL — WS idempotency cache is global across sessions/connections; colliding `request_id` silently drops a prompt and returns another session's ack
- File: `src/server/server.cpp:473-479` (lookup), `src/server/server.cpp:544-547` (insert), `src/server/server.hpp:76-77` (single map keyed only by request_id).
- The cache is `std::map<std::string,std::string> wsIdemp_` keyed solely by `request_id`; no session id, no connection id. It also clears wholesale when `size() > 512`.
- **Live repro** (`/tmp/slopaudit_ws2.py`): session `a-1` prompt with `request_id:"idA"` starts. Second connection sends `prompt` to session `b-2` with `request_id:"idA"`. Server replies with ack containing `"session":"a-1"`, `"turn_id":"ws-t..."` of the first prompt, and the `b-2` prompt is never run.
- Why slop: idempotency keys are client-scoped in every real protocol; using a global string namespace makes common ids (`"1"`, uuid collisions across clients) return wrong-session acks and lose prompts. Docs claim idempotent resend safety.

### 2. CRITICAL — Queued WS prompt replies are sent only to subscribers of the original turn, not to the socket that submitted the queued prompt
- File: `src/server/server.cpp:557-635` (`originSubId` computed once at line 550-554; emit only sends direct frame when `initial` at line 586-590; `initial = false` at line 635 for all drained queue turns).
- **Live repro** (`/tmp/slopaudit_ws2.py`): connection A attached to `a-1`; connection B (attached only to `b-2`) sends `prompt` to `a-1`. B receives `{queued:true}` ack, then never receives `turn_started`/`token`/`turn_finished` for its own turn; A (subscriber) receives both turns' events.
- Also, the draining worker uses the first connection's `originSubId` and `&ws`; queued turns' events are only broadcast to current subscribers. A client that follows the normal "send prompt, read frames on same socket" pattern without `attach` gets an ack and zero output.
- Secondary: a worker captured `&ws` and `agent`/`inst` raw pointers; if a second connection's prompt is queued while the first handler is alive, the handler joins all workers before returning, but disconnect cleanup races are covered in #3/#5.

### 3. CRITICAL — WS fan-out callback stores `&ws` stack reference and invokes it after copying under lock; disconnect can UAF, and concurrent `ws.send` is unguarded
- File: `src/server/server.cpp:443-446` (`addWsSubscriber(sid, [&ws](const std::string& line){ ws.send(line); })`), `src/server/server.cpp:824-846` (`broadcastWsEvent` copies callbacks under `wsSubMtx_`, then invokes outside lock), `src/server/server.cpp:680-683` (handler removes subs after joining workers).
- Race: broadcast thread copies a callback containing `&ws` for connection X; then X's handler exits, removes its subscriber and destroys its stack `ws`; broadcast then calls `s.send(line)` on the dangling reference. Also worker `ws.send(line)` (line 590) can run concurrently with handler `writeJson` (`ws.send`) for ping/steer/cancel; the code comment at 557-559 asserts `send()` is "internally write-mutex protected" but this is not verified/documented in `vendor/httplib.h` and is a risky assumption.
- `docs/SERVER_MODE.md` claims multi-subscriber live fan-out verified; only happy-path same-socket tested, not disconnect-while-streaming.

### 4. CRITICAL — Use-after-free window between `getAgent`/`instPtr` capture and `busy` claim; delete/steer/cancel can race
- File: `src/server/server.cpp:483-497` (prompt: `getAgent(sid)` and separate `instPtr` lookup, then `busy.exchange`), `src/server/server.cpp:645-667` (steer/cancel: `getAgent` then `agent->queueSteer`/`requestStop` with no lock), `src/server/server.cpp:863-874` (`removeAgent` checks `busy` then erases).
- `removeAgent` only checks `busy`; an idle session can be deleted between `getAgent()` returning the raw `Agent*` and `queueSteer`/`requestStop` (steer/cancel) or before `busy.exchange(true)` (prompt/doPrompt) → freed pointer use. `doPrompt` at 127-138 has the same pattern. Also `INSERT`? `removeAgent` returning false for a busy existing session is surface-ambiguous: DELETE returns HTTP 404 `"session not found"` (`server.cpp:769-773`) instead of 409 busy, a UX/API lie.
- `AgentInstance::mtx` exists but is never used; `busy`/`wsRunning`/`wsQueue` synchronization is ad hoc (`wsMtx` only around queue, `busy` outside it in prompt path), so double-claim races are possible around drain completion.

### 5. HIGH — ESpeak default TTS fallback always fails: provider defaults to `espeak` while voice defaults to Groq's `Fritz-PlayAI`
- File: `src/voice/voice.hpp:171-183` (provider default `espeak` when no key/cmd; `voice` always defaults `Fritz-PlayAI`), `src/voice/voice.hpp:308-313` (`espeak-ng -v <voice>` uses it).
- **Live repro** (isolated env, no GROQ key):
  - `leviathan voice speak "hello" --out /tmp/v.mp3` → `speak failed (espeak): espeak-ng unavailable or failed (install espeak-ng or configure a provider)`, even though `/usr/bin/espeak-ng` exists.
  - Direct: `espeak-ng -v Fritz-PlayAI ...` → `Error: The specified espeak-ng voice does not exist.`
  - `LEVIATHAN_TTS_VOICE=en-us` makes it succeed (29 KB file).
- Also error message misdiagnoses: says espeak-ng unavailable when it is present and the voice is invalid.
- Related `voice status` / Settings VOICE display bug: `commands.hpp:1047,1051` and `settings_page_model.hpp:828,837` print `base (local command)` whenever `baseUrl` is empty, even when provider is `openai` with no endpoint (live status prints `STT openai · base (local command)` — false, that path will error, not run local).
- **TTS HTTP errors are reported as success**: `voice.hpp:~322-338` runs `curl -sS ... -o <out>` without `--fail` / HTTP status check, then only checks `rc == 0 && fileExists(out)`. Live evidence: with an invalid `GROQ_API_KEY` inherited from the shell environment, `leviathan voice speak ... --out /tmp/slopaudit-v3.mp3` exited 0 and printed the path, but the 96-byte "audio" file is literally `{"error":{"message":"Invalid API Key",...}}`. Any 401/429/500 body is silently accepted as a generated audio file. STT has partial protection because it JSON-parses and checks `root["error"]`, but TTS has none.

### 6. HIGH — `/new` (and `/clear`) leave block-op undo/redo stacks; `/undo` resurrects the previous session's timeline and agent history into the new session
- File: `src/ui/model/shell_nav_session.hpp:568-578` (`clearTranscript()` clears rows only), `src/ui/model/inkcell_app_model.hpp:642-648, 847-872` (`BlockOpSnapshot` contains `rootRows`, `nestedRows`, and `history` with `historyValid`; `undoBlockOp()` restores `rootAgent->replaceHistory(snap.history)` and rows), `src/ui/scenes/agent_scene.hpp:2262-2305` (`/new` clears transcript/history then changes `activeSessionId`, does not clear undo/redo stacks or `selectedBlocks`/`blockVisualMode`).
- **Repro by code path**: delete/move a block (push snapshot with old rows+history) → `/new` → `/undo` → old rows restored and `rootAgent->replaceHistory(old history)` restores old session history under the new `activeSessionId`; `persistBlockOpIfPossible()` then writes that restored timeline under the new session id. Cross-session corruption. `/clear` has the same stack leak.
- Also `/new <agent>` branch (2264-2289) omits `pendingSteerBuffer.clear()`/`pendingContinue=false` that the no-arg branch does (2293-2294); stale steer/continue can leak into the new agent launch.

### 7. MEDIUM — `/settings <section>` argument is parsed and advertised but completely ignored; VOICE section missing from completion/docs
- File: `src/ui/chat/chat_commands.hpp:107-108, 815-818` (`settingsArg` populated), `src/ui/scenes/agent_scene.hpp:2944-2947` (`result.settingsCommand` only selects `DashboardSection::Settings` and routes; `settingsArg` never read — grep confirms no use), `src/ui/scenes/agent_scene.hpp:3221-3222` (completion options list omits `VOICE`), `docs/TUI_KEYBINDS.md:177` (Settings section list omits `VOICE`), `src/ui/model/settings_page_model.hpp:824-846` (VOICE section exists).
- Completion says `/settings CONTEXT` → "open CONTEXT section", chat help says `/settings [section] open Settings section`; typing `/settings voice` just opens Settings at its remembered position. Recent VOICE section is absent from completion + keybind docs.

### 8. MEDIUM — Manifest config editor validation loosened globally; context_pct accepts out-of-range values and key path mismatch for trim trigger
- File: `src/ui/scenes/manifest_config_scene.hpp:406-419` (was `if (d < 0 || d > 2)`, now only `d < 0` except exact label `"Temperature"` > 2). Any `FieldKind::Number` other than Temperature (e.g. `Trigger pct` at 356-358, `Max cost USD`) now has no upper bound; `context_pct` should be 0..1 and can be saved as 500. Validation keyed on human label string is brittle.
- `Trigger tokens`/`Trigger pct` are added under `runtime.trim.trigger` (same commit) but `parseTrimBlock` only parses trigger when `out.enabled && (policy || hasTrig || overrides)` (`manifest_loader.hpp:382-399`); if Enabled is false, trigger edits are stored but inert; if field labels/roots drift, no test catches it.

### 9. MEDIUM — Export manifest fails for single-file manifest entries; import's collision naming/root assumptions are fragile
- File: `src/ui/scenes/hub_session_ops.hpp:695-720`. `dest = cwd/exported-manifests/<src.filename()>`. For a directory `src`, `fs::copy(src, dest, recursive)` works. For a regular file (non-standard manifest filename; `manifestModulePathFor` returns `p.string()` for anything other than standard names), it calls `fs::copy_file(src, dest / src.filename(), ec)` — `dest` is `exported-manifests/<filename>` (not an existing directory) and only `dest.parent_path()` was created, so it tries to copy to `exported-manifests/<filename>/<filename>` → ENOENT/error. Single-file exports silently fail.
- `importManifestFromPath` (`hub_session_ops.hpp:802-810`) sends imports to `manifestsSearchRoots("").front().first`; with `LEVIATHAN_HOME` pointing at a symlinked repo manifests root (the normal operator setup), `i` writes into the production repo `manifests/` without confirmation. There is no dry-run/conflict summary; collision suffixes (`-imported`, `-imported-3`) change the module folder name/identity.
- Archive (`archiveSelectedManifest`, 726-770) is a recursive move of the whole module to `.trash` with only a double-`d` state keyed by path; there is no restore command/UI despite "recoverable" notice; quoting just means manual filesystem recovery.

### 10. MEDIUM — Build provenance lies: `leviathan version` reports stale Commit because Makefile doesn't rebuild when git HEAD changes
- File: `Makefile:20-24` (`BUILD_STAMP` computed from `git rev-parse --short HEAD` and injected via `CXXFLAGS` only), no header/dep on `.git/HEAD`/stamp file, so incremental builds after a new commit recompile nothing.
- **Live evidence**: installed binary `leviathan version` → `Commit: 46c0845`, Build `Dec 17 2026 16:50:01`; repo HEAD is `fc84c3e` (16:56) and installed binary strings include b94b9f5-only strings (`/expand [all|none|block]`, `arm a fresh session`, `press d again to archive`). So the binary actually contains newer code but reports an older commit. Release provenance/CI assertions based on `version` are unreliable unless clean-built.

---

## Other defects / slop patterns (not top 10)

- **Docs/SERVER_MODE.md overclaims** (`docs/SERVER_MODE.md:3, 120-132, 195-205`): status line claims WS queue/fanout/idempotency verified; REST table lists `POST /api/v1/sessions/:id/steer` and `GET /api/v1/sessions/:id/events?since=` and async prompt `{accepted, turn_id, queued}`/`wait=true` and `GET /api/v1/sessions` `(id/name/turn state/queue/seq head)`, none of which exist. Actual routes: `server.cpp:776-790` only prompt/stream/cancel; `doPrompt` returns `{"response": ...}` (`server.cpp:174-183`); no `/steer`, no `/events`; `GET /sessions` returns id/name/busy/provider/model only (`server.cpp:708-721`); `GET /health` returns `{status, version}` only (`server.cpp:58-61`) vs doc `{status, version, commit, uptime_s}`; `GET /api/v1/self` lacks `models/agents/tools` (`server.cpp:687-706`). `welcome.methods` still advertises only `hello/attach/detach/prompt/ping` (server.cpp:385-387) — missing `steer/cancel` that now exist; comment at 330-332 still says steer/cancel not supported yet; `/server` chat help line 915 still says "pending: WebSocket actor transport, event seq/replay cursors, prompt queues/idempotency" after all were claimed live. Docs/test claims not updated atomically with code.
- **No server/WS tests at all**: grep over `src/testing` finds zero WS/server tests; `docs/SERVER_MODE.md` S1 item 6 explicitly requires actor/queue/steer/cancel/idempotence/disconnect/WS codec/REST smoke tests. Live tests were manual scripts.
- **Weak tests for recent features**: fc84c3e added only parse classification checks (`ui_model_test.cpp:452-460`), no behavior tests for `/new` clearing/cleanup/undo leak, `/stats`, `/doctor`, `/expand` effects. `prompt_history_test.cpp` never tests the new `promptHistoryScope` global mode. `chat_pad_x/y` settings have no test hits. Manifest export/import/archive have no tests. Voice has no tests in `src/testing` (only docs manual checks). Field cache has no concurrency/exit tests.
- **Duplicate voice CLI parser**: `main.cpp:44` intercepts `argv[1]=="voice"` → `cmdVoiceRaw` (`commands.hpp:1101-1133`) while `parseArgs` also has independent voice parsing (`options.hpp:690-711`). Behavior differs (e.g. `voice --provider command speak hi` fails with "Unknown voice subcommand: --provider"; `-h` after voice differs); dead/duplicated surface. Also `cmdVoiceRaw`/`cmdVoice` options `--language` not implemented though template `{language}` is documented.
- **`/voice` in chat blocks the UI thread**: `chat_commands.hpp:885-902` calls `voice::transcribe`/`voice::synthesize` synchronously; `voice.hpp` curl calls have `--max-time 120`. A slow/offline endpoint freezes the TUI up to 120s, unlike `!cmd` which uses a worker. Also `voice speak` writes a pid-only `/tmp/leviathan-tts-<pid>.mp3`; `/voice speak` repeated overwrites, and command-provider success checks stale `out` existence without unlinking.
- **Voice `command` provider is shell-template by design** (`popen`/`execShellCapture`), text/audio fields shell-quoted (`shellQuote`), okay; but HTTP API key is passed on the curl command line (`voice.hpp:~235, 326`), visible via `/proc/<pid>/cmdline`/`ps` to other local users, while docs/VOICE says "never printed in notices/logs" (true for logs, not process args). Curl stderr is redirected to `/dev/null` in `runArgvCapture`, so failures report only exit code, hiding the actual curl error.
- **Field prefetch detached-thread lifetime**: `field_raster.hpp:444-463` detaches `std::thread` baking and calls `cache.put` on a function-local static `FieldFrameCache`; process exit while a prefetch is in flight can destroy mutex/map while detached thread still runs (static destruction race). Also thread-per-key without join; bounded pending cap helps memory, not shutdown safety.
- **Sessions tree only nests one level** (`hub_draw.hpp:1732-1737`): kids are collected only for root sessions; a fork of a fork or sub-agent whose parent is a fork is never added under its parent and falls into `orphans` at the end (still visible, but hierarchy/indent claim "forks nest under parents" is only depth-1). Not tested.
- **`/doctor` output mostly cosmetic**: `agent_scene.hpp:2325-2349` prints `build leviathan · <agentName>` (not build/version), only checks `SUBQ_API_KEY`/`GROQ_API_KEY`/`OPENCODE_API_KEY`, and points at `leviathan --dry-run run -p hi` as "next" even though it just ran checks. `/stats` labels disk session `turnCount` sum as "records". Low severity but "self-check" claim oversells.
- **Stale docs/status**: `docs/notes/LEVIATHAN_NOTES.md:13, 27` top status still says "WebSocket actor server ... open" / track 7 "WS actor transport + queue/replay next", contradicted by its own 08:35–09:10 appended entries and README. `docs/TUI_KEYBINDS.md:177` section list omits VOICE; its global `a` row says clears filters "when already on manifest pages" while code clears from Manifests/Tools/Relics (`hub_keys.hpp:514-517`).
- **Manifest import modal** (`hub_keys.hpp:97-126`) only accepts Character events; no word/line editing/delete/paste/right-arrow, and Ctrl-U is checked after Backspace branch but is Character+ctrl; okay for minimal but weak UX. Not verified live.
- **Home empty-stage additions** (`hub_draw.hpp:848-940`) hardcode preferred agents `default/deepsearch/brainstormer` and silently render nothing for READY AGENTS if absent; more "dashboard filler" than data-driven. Not tested by new tests.

---

## Passes worth keeping
- `voice::transcribe`/`synthesize` command-provider quoting is careful (`shellQuote`, no shell for argv paths where possible) and the offline command paths work: live tests `LEVIATHAN_STT_CMD="printf '{\"text\":\"ok\"}'"` → `ok`, `LEVIATHAN_TTS_CMD="printf audio > {out}"` → 5-byte file.
- WS async worker + bounded queue basic happy path works live: two sequential turns on one attached socket produced `ack → turn_started → tokens → turn_finished` with strict seq ordering and per-turn ids; queued ack carried `position`.
- `ff11cc6` ctx meter token formatting matches chat footer style (trimming trailing `.00`), and pressure chip shows one decimal under 10% — low-risk visible polish.
- Manifest ownership tree / group header deterministic sort (`dashboard_model.hpp:750-770`, `hub_draw.hpp:2294+`) is a real improvement; empty states for Tools/Relics now give actionable text.
- Removed alias slop (`/cont`, `/commands`, `/exit`, etc.) has a regression test in `ui_model_test.cpp`; block-op undo/redo and range selection got a real test (`test_block_operators_ops`).
- `legacy_migration.hpp` guard against dead `agent-lib-cpp` paths prevents a real stale-env footgun (though string-match is narrow).
- Field frame cache shared_ptr design correctly prevents render-thread dangling buffer references; bucket-only shader dependency means keying by bucket is sound.

---

## Concrete fixes (short, actionable)
1. `wsIdemp_`: key by `(session_id, request_id)` or connection id; bound per-key with timestamps/LRU, never global `clear()`; store/replay original frame only for same session. Add a unit/integration test for cross-session same request_id.
2. Queued prompts: store origin connection identity per queued turn (e.g. subscriber id or socket weak handle/lifetime token) and always deliver events to that origin, not `initial`-gated. Alternatively document+enforce `attach` required before `prompt` and reject un-attached prompts; right now ack without events is a trap.
3. Subscriber registry: store shared connection object (not `&ws`), or weak token checked under a lifetime lock; never invoke a callback after handler can destroy socket. Remove subscribers under the same lock used to resolve/invoke, or use shared_ptr<Connection> with a closed flag checked before `send`. Verify `httplib::ws::WebSocket::send` thread safety or serialize writes per connection.
4. `getAgent` lifetimes: return `shared_ptr<AgentInstance>` / hold `agentsMtx_` while claiming `busy`, or use per-instance `mtx` to guard state; use `AgentInstance::mtx` consistently instead of ad hoc atomics. Return HTTP 409 for delete-while-busy instead of 404.
5. Voice: choose provider-specific default voice (`espeak` → `en-us`; openai → `Fritz-PlayAI`) or ignore Groq voice for espeak; fix status display to show `(not configured)` for openai with empty baseUrl; make `/voice` transcribe/speak async like `!cmd`; add `--fail-with-body`/HTTP status check so TTS doesn't save error JSON as audio; use curl config/stdin for auth header or temp file to keep keys out of argv; surface curl stderr.
6. `clearTranscript()` should clear `blockUndoStack`, `blockRedoStack`, `selectedBlocks`, `blockVisualMode`, `pendingSteerBuffer`, `pendingContinue` (or `/new` explicitly does) — add test: delete block, `/new`, `/undo` must be no-op and history empty.
7. Wire `settingsArg` into SettingsScene section selection; add `VOICE` to `/settings` completion + `TUI_KEYBINDS.md` Settings section list.
8. Manifest config validation: per-field bounds (context_pct `0..1`, temperature `0..2`, max_cost `>=0`) using field metadata, not label comparison; test loader→editor→loader round-trip for fallback/max_cost/trim trigger.
9. Fix `exportSelectedManifest` file branch (`dest` file path vs `dest / filename`) and add export/import/archive tests in a temp root; make import target explicit/confirmable and avoid writing through symlinked prod root by default.
10. Makefile: make build stamp a generated header/file dependency or `.PHONY` version target; add CI assertion that `leviathan version` commit equals `git rev-parse --short HEAD` after build.
11. Update `docs/SERVER_MODE.md` table to mark planned vs implemented endpoints, fix `/health`/`self` field lists, `welcome.methods` add `steer/cancel`, remove stale `server.cpp:330` comment and `chat_commands.hpp:915` "pending" line; update `LEVIATHAN_NOTES.md` top status/track 7; add WS/server tests per S1 item 6.
