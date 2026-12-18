# Sandbox Audit — state, modes, gaps, full-VM proposal

Date: 2026-12-18 (initial audit + quick fixes).
Scope: `src/sandbox/policy.hpp`, `src/core/sandbox_launcher.hpp`,
`ManifestLoader` sandbox parsing, `Agent::dispatchTool` gating,
`src/tools/builtins/net_policy.*`, `docs/manifests/sandbox.md`, sandbox tests.
Method: source review + run `test-policy`, `test-sandbox-context`,
`test-manifest-semantics`, plus a whole-repo Savant audit that independently
flagged server-side risks (see `demo/WHOLE_REPO_XRAY.md`).

## TL;DR

Three declared modes exist in YAML (`process`, `docker`, `chroot`), but only two
are real today and **none are a hardened OS security boundary**:

| Mode | What it actually is | Filesystem isolation | Network isolation | Process isolation | Verdict |
|---|---|---|---|---|---|
| `process` | Tool-policy filter + symlinks/mirror + guest→host path rewrite; agent & tools run on host | policy-only (symlink/path checks; no mount ns) | policy-only (`web_fetch` allowlist; `exec` unrestricted) | none (no namespaces/seccomp/rlimit) | advisory guardrails, **not a sandbox** |
| `docker` | Builds image with leviathan binary + manifest; launches whole app in container with `-v` binds; run flags hardened (`--cap-drop=ALL --security-opt no-new-privileges:true --read-only`, tmpfs /tmp+/home/agent, pids/memory/cpu limits) | container + explicit bind mounts (`:ro` per bind) | `--network=none|host|bridge` (unspecified/out still bridge) | non-root default? image user not enforced; caps dropped, no-new-privs | real isolation; **hardened defaults, residual secrets/env + network bridge + no digest pin** |
| `chroot` | Accepted by config/docs; **no chroot syscall or jail implemented** | policy-only | policy-only | none | misleading — should be labeled unimplemented / alias policy-only |
| `vm` (proposed) | Full microVM + guest tool executor; see §5 | virtiofs/9p/block workspace + RO rootfs | virtual NIC + egress policy | hardware-virtualized guest | design only |

## 1. What is enforced today (per tool)

`Agent::dispatchTool` validates params against `SandboxPolicy` before dispatch
(via `Json::writeString` compact JSON) and rewrites guest bind paths after
validation. Current coverage:

| Surface | Gate | Notes |
|---|---|---|
| `exec` | command whitelist + argv0 + shell-metachar reject | **not args-safe**: whitelisted `cat` can read anything, `python3 -c`/`bash -c` arbitrary; `readonly` does not stop mutating commands |
| `fs_read/list/grep/tree/squeezer/context_pin/context_peek` | path roots (canonical + workspace/allowed_paths/bind hosts/guests) | `tree`/`squeezer` added this slice; script tools remain ungated |
| `fs_write` | path roots + global `readonly` + per-bind RO | path-less calls error in tool; `apply_patch` validates each target + now `Move to` target |
| `context_yank` | file source validated/rewritten; `dest`/file target now validated + rewritten | fixed this slice (previously only checked `readonly` flag, and probe JSON used styled spaces) |
| `manifest_self/vcs/reload` | own-module scope only (no traversal); ignores sandbox `readonly` | capability by design; should be an explicit capability flag (finding) |
| `web_fetch` | `allowed_hosts` exact/suffix + net_policy SSRF block | URL parser naive vs redirects; see P1 |
| `dss_*` | local-only base_url + mutation gate | tool-specific |
| script tools (feeds/tools/relics, `term`, `session_bundle`, `context_analyze`) | **none** | trusted manifest code runs host-side with full user privileges |
| `exec_output/exec_kill/exec_sessions`, background `exec` | inherits exec gate for spawn; session control not gated | okay if exec spawn gated; background runner outlives turn policy |
| `net_policy` (curl DNS/IP block) | separate SSRF policy for builtin `web_fetch` | `exec`/scripts bypass; IPv4-mapped IPv6/extra ranges not covered |

## 2. Findings

Severity: **BLOCKER** (hard boundary false claim / trivial escape) · **MAJOR**
(real bypass/bug) · **MINOR** (edge/footgun) · **NITPICK**.

| # | Sev | Finding | Evidence / root cause | Disposition |
|---|---|---|---|---|
| S1 | BLOCKER | `process` mode is not a sandbox; docs/name imply confinement | No namespaces/seccomp/landlock/cgroups anywhere; host user runs tools | Document honestly; add OS-confined backend (bubblewrap/Landlock or VM) |
| S2 | MAJOR | `exec` whitelist is command-name only and prefix bug allowed `makeevil` when `make` whitelisted | `SandboxPolicy::isCommandAllowed` used `fullCmd.rfind(a,0)==0` | **Fixed this slice**: exact/basename or token-boundary match; tests added. Args still unchecked (document) |
| S3 | MAJOR | Styled JSON bypassed path gates: probes built with default `jsoncpp` writer (`"path" : "/x"`) while substring extractor searched `"path":` | `contextYank`/`applyPatch` probes; `jsonStringField`/`jsonBoolField`/`replaceJsonStringField` | **Fixed this slice**: compact probes + whitespace-tolerant parser; regression test `sandbox blocks yank dest outside workspace` + styled JSON policy test |
| S4 | MAJOR | `context_yank` dest had no allowed-path/RO-bind check; file source not guest-rewritten | old code checked only `sandboxPolicy_.readOnly` | **Fixed this slice** |
| S5 | MAJOR | `apply_patch` did not validate `*** Move to:` target | only `fp.path` probed | **Fixed this slice** |
| S6 | MAJOR | `tree`/`squeezer` paths not gated/rewritten | not in validate/rewrite tool lists | **Fixed this slice** |
| S7 | MAJOR | `materializeProcessBinds` created direct symlinks at arbitrary absolute guest paths (could clobber host paths outside workspace) | `sandbox_launcher.hpp` direct symlink branch for `/home/ctx` etc. | **Fixed this slice**: mirror under `<workspace>/.sandbox-binds/` only; policy rewrite maps guest→host |
| S8 | MAJOR | `chroot` mode accepted/described but no chroot/jail implemented; behaves policy-only | no chroot call in launch flow | Must label unimplemented or implement; do not claim chroot isolation |
| S9 | MAJOR | Script tools / `term` tmux / manifest tools bypass `SandboxPolicy` entirely | dispatch only gates tool names listed in `validate`; scripts run via `executeScriptTool`; `term` owns tmux server | Threat-model: manifest scripts are trusted; for untrusted manifests run in VM/docker; add explicit manifest `sandbox.script_tools: deny|allow` |
| S10 | MAJOR | `readonly: true` only blocks `fs_write`; `exec` can mutate via allowed commands (`rm`, `mv`, `cp`, `python3`, shell if whitelisted) | policy gate + `makeReadOnlySandbox` command list is still read-command allowlist but manifest can whitelist anything | Document; in docker/chroot use RO mounts/container; in process/VM block mutating commands + RO workspace mount |
| S11 | MAJOR → **PARTIAL/FIXED** | Docker run flags now hardened: `--cap-drop=ALL`, `--security-opt no-new-privileges:true`, `--read-only` rootfs, tmpfs `/tmp`/`/home/agent`, `--pids-limit=512 --memory=4g --cpus=2`, temp build cleanup. RESIDUAL: default/`out` network remains bridge; API keys passed via `-e`; no image digest pin/rootless user enforcement; seccomp profile default. | `launchDocker` (sandbox_launcher.hpp) | Explicit network default + secrets pass-through/digest policy; document residuals |
| S12 | MAJOR | `process`/`docker`/scripts can exfiltrate via network; `network` is informational in process | `SandboxPolicy.network` only used by docker flag; exec unrestricted | OS network ns/firewall or egress proxy; VM mode with virtual NIC policy |
| S13 | MAJOR | Tool outputs can fill disk/CPU/memory (no rlimits/cgroup in process; background sessions 24h) | no setrlimit; exec timeout only per tool; background timeout 24h | rlimits/cgroup in process; VM resource caps; background session caps |
| S14 | MAJOR | No sandbox tests for escape attempts across new tools/server/script paths | tests cover policy + context_pin; no e2e exec-escape/docker test | Expand test matrix (§4) |
| S15 | MINOR | JSON extractor naive for duplicate keys/escapes (`\u002fetc` etc), TOCTOU symlink swap between validate & open | substring parser; no fd-based confinement | Parse JSON with jsoncpp and/or canonicalize at open; VM/container closes gap |
| S16 | MINOR | `allowedApiHost` legacy check uses substring `url.find(...)`, bypassable (`evil.com?x=allowed.com`) | `isHostAllowed` | Remove/deprecate legacy field or parse host only |
| S17 | MINOR | `web_fetch` host allowlist/SSRF: DNS resolution check separate from connect (rebinding), IPv4-mapped IPv6 (`::ffff:127.0.0.1`), redirects not re-pinned; extra reserved ranges (198.18/15, 192.0.0/24, 240/4) not blocked | `net_policy.cpp` | Resolve+pin IP in curl (`CURLOPT_RESOLVE`), re-check redirects, block mapped v4, extended bogon list |
| S18 | MINOR | `manifest_self/vcs/reload` ignore `readonly` and path policy (module-scoped writes) | agent_manifest_self.cpp | Add explicit `sandbox.allow_manifest_edit` capability; respect readonly |
| S19 | MINOR → **FIXED (temp)** | Docker build/context temp dirs cleaned after use. RESIDUAL: `dockerAvailable()` still shells out per check; image tag from `cfg.name` is shell-escaped in commands. | `launchDocker` (sandbox_launcher.hpp) | Cache availability; sanitize tag |
| S20 | NITPICK | `chroot`/unknown `mode` not rejected at manifest validation; unknown mode silently behaves like process | `makePolicyFromConfig` checks only `docker`/`chroot` strings | Enum validation with clear error |
| S21 | NITPICK | `allowedPaths`/bind guest roots can include host guest path; docs must clarify guest paths are allowed for pre-rewrite validation | collectRoots pushes bind guest | Document; ensure rewrite always applied |
| S22 | NITPICK | Server findings from whole-repo Savant X-Ray (wildcard CORS + loopback no token, REST/WS busy TOCTOU, plain `==` auth, SSE callback race, unbounded bodies) are adjacent security backlog | `demo/WHOLE_REPO_XRAY.md` | Track/fix separately |

### Fixed in this slice (with tests)

- S2 prefix collision (`makeevil` blocked), S3 JSON whitespace/probe bug,
  S4 yank dest/source guards, S5 patch move validation, S6 tree/squeezer gates,
  S7 no arbitrary absolute symlink writes.
- Tests: `tests/policy_test.cpp` (new prefix/tree/squeezer/spaced-JSON cases),
  `test-completion-policy` (`sandbox blocks yank dest outside workspace`,
  completion-policy 87/87), `test-sandbox-context` 7/7, `test-manifest-semantics`
  16/16.

## 3. Recommended fix plan (before any VM work)

1. **Truth in naming/docs:** mark `process` as "policy guardrails (not OS
   isolation)"; mark `chroot` unimplemented until implemented; add warning in
   `leviathan manifest validate`/dry-run for `mode: chroot` and for `exec`
   whitelist commands that permit arbitrary code (`bash`, `sh`, `python*`,
   `perl`, `node`, `ruby`, compilers).
2. **Policy parsing hardening:** use jsoncpp to parse params in
   `SandboxPolicy` (no substring JSON); reject duplicate keys/unicode escapes;
   validate every path-bearing tool (all builtins + script tools?).
3. **Process confinement backend:** add a `bubblewrap`/`landlock`+`seccomp`+
   user/mount/net/pid namespaces + rlimits runner for tool execution, or label
   process mode explicitly advisory and route untrusted work to docker/VM.
   Enforce read-only workspace with mount, not policy-only.
4. **Docker hardening:** `--cap-drop=ALL --security-opt no-new-privileges
   --read-only --tmpfs /tmp --pids-limit --memory --cpus`, drop unnecessary
   env secrets, default `--network=none` when unspecified in sandbox block,
   cleanup temp context, add smoke tests (`docker run ...` skipped if daemon
   unavailable).
5. **Path/network tests:** escape corpus for every tool (`fs_write`,
   `apply_patch` add/update/delete/move, `context_yank` file/dest, `tree`,
   `squeezer`, `context_pin/peek`, `exec` argv/command, `term`, script tools);
   SSRF/DNS rebinding/redirect test for web_fetch.
6. **Capability matrix in manifest:** explicit fields (`allow_manifest_edit`,
   `allow_term`, `allow_script_tools`, `allow_network`) so policy is auditable
   rather than implicit by tool name.

## 4. Full VM mode — design proposal (discussion, not implemented)

### Goals
- True isolation of untrusted/agent-controlled code from host user/files/network,
  with the same manifest-driven contract (`sandbox.mode: vm`) and observable
  cleanup; fast enough for daily coding-agent turns.

### Backend options
| Option | Pros | Cons | Fit |
|---|---|---|---|
| **QEMU KVM microVM** (qemu-system-x86_64, `-M microvm` or `q35 -kernel ...`) + virtiofs/9p + virtio-net/slirp | ubiquitous on Arch, flexible rootfs/kernel, virtiofs support, snapshot/restore via QMP | heavier than firecracker; need rootfs/kernel build + IP config; KVM optional (TCG slow) | **Recommended first** (available, debuggable, KVM on host) |
| cloud-hypervisor / firecracker | small/quick boot, Rust, modern | extra binary not packaged by default; kernel/rootfs work; firecracker lacks 9p/virtiofs (needs block) | later alternative/backend interface |
| QEMU TCG (no /dev/kvm) | works anywhere | slow boot/exec | explicit fallback; warn/fail unless `allow_tcg: true` |
| bubblewrap/Landlock + namespaces | no VM, fast, no kernel | not a VM; weaker boundary; good as process backend upgrade | complementary Phase 1 hardening |
| gVisor/runsc | syscall interception container | needs runsc; not full VM | optional docker runtime |

### Execution model
Two possible shapes:
- **A. Tool-executor VM (recommended Phase 1):** host keeps TUI + Agent loop +
  provider calls; only tool execution runs in guest. Host starts a microVM at
  agent launch (or warm pool); a small static **guest agent** listens on vsock;
  host `dispatchTool` proxies `exec`, `fs_read/write/list/grep/tree/squeezer`,
  `apply_patch`, `context_*` to guest RPC. Workspace shared via virtiofs/9p
  (host path bound RW or RO) or block-backed copy; guest agent performs same
  path policy inside guest (defense in depth). Streaming output returns over
  vsock lines. Pros: TUI/streaming/manifest tooling stays host-side; clean
  drop-in sandbox backend. Cons: per-tool RPC needs implementing in guest;
  scripts/relics/term must also route into guest (or denied).
- **B. Whole-agent-in-VM (mirrors docker mode):** boot guest with leviathan
  binary + manifest; console over serial/vsock or SSH; workspace virtiofs;
  provider keys via vsock/env. Pros: entire runtime isolated incl scripts.
  Cons: TUI interactive control needs serial/vsock PTY bridge; harder to
  observe/stream from host; TUI UX regressions.

### Proposed config shape (`sandbox.mode: vm`)
```yaml
sandbox:
  mode: vm
  vm:
    backend: qemu            # qemu | cloud-hypervisor | firecracker
    image: levitan-guest.qcow2   # or rootfs dir + kernel
    kernel: vmlinuz
    vcpus: 2
    memory_mb: 1024
    workspace:
      host: .                # mounted at /workspace
      readonly: false
      mode: virtiofs         # virtiofs | 9p | copy
    network: none            # none | out (nat/proxy) | full
    allowed_hosts: []        # enforced via guest HTTP proxy / nftables
    boot_timeout_sec: 10
    allow_tcg: false         # fail loud if /dev/kvm unavailable
    snapshot: false          # QMP snapshot/restore
    guest_user: agent
    exec_model: tool_rpc     # tool_rpc | whole_agent
  allowed_commands: [...]    # enforced host + guest
  readonly: false
```
Manifest `sandbox.mode` enum: `process | docker | chroot | vm` with validation
errors for unimplemented modes unless explicitly flagged experimental.

### Lifecycle & safety details
- **Boot:** host checks `/dev/kvm`; launch QEMU with minimal devices
  (virtio-blk rootfs RO + overlay, virtiofs workspace, vsock, virtio-net only
  if network != none), no host filesystem shares beyond workspace/binds;
  default user `agent`, no root login.
- **Control channel:** virtio-vsock with framed JSON RPC (request/response +
  stream chunks); per-call IDs; timeout/cancel (Ctrl-C → guest kill process
  group); guest agent is statically linked and read-only.
- **Workspace:** virtiofs/9p RW mounted at `/workspace`; per-bind RO mounts
  via virtiofs tags with ro option; `readonly: true` mounts workspace RO.
  Host policy still validates paths and rewrites guest→host? In VM, guest
  sees guest paths natively; host validates allowed roots + guest reply paths.
- **Network:** default `none`; `out` via slirp/tap NAT + nftables egress
  allowlist or host-side HTTP/SOCKS proxy over vsock for `allowed_hosts`;
  `full` explicit. `exec` network confined to guest NIC; no host loopback.
- **Secrets:** inject API keys only for model call? In tool_rpc model runs on
  host so guest needs no provider keys; in whole_agent pass only required keys
  via vsock at boot, never in cmdline.
- **Resources:** vcpu/mem caps, disk image quota, virtiofs quota if possible;
  per-exec CPU/wall rlimits in guest agent; background sessions tracked and
  killed on VM exit.
- **Snapshots/fast start:** base rootfs + overlay; QMP savevm/loadvm or
  snapshot file for warm pool; target cold boot < 1.5s with KVM, tool RPC
  round-trip < 5ms; fall back to TCG explicitly only if allowed.
- **Failure/cleanup:** kill QEMU on agent/turn shutdown or crash; lease/lock
  file PID; cleanup temp overlay; loud error if backend unavailable (never
  silently fall back to process mode).
- **Tests:** unit tests for config/RPC codec/path policy; integration test
  skipped when `/dev/kvm` or qemu missing; escape tests (no host `/etc`, no
  host net, no host PID namespace, RO workspace, kill semantics, snapshot
  restore). `leviathan manifest validate` checks image/kernel exists and KVM
  availability with clear message.

### Open questions for operator
1. Backend preference: QEMU/KVM first vs cloud-hypervisor/firecracker; is
   `qemu-system-x86_64` + `/dev/kvm` available on host (we can probe)?
2. Execution model: tool-executor RPC (Phase 1) vs whole-agent-in-VM (Phase 2)
   — or both selectable under `vm.exec_model`?
3. Guest image distribution: prebuilt minimal rootfs artifacts in repo/releases,
   or build-on-first-use from Arch/Alpine base? (size/network/licensing)
4. Is a strengthened `process` backend (bubblewrap/Landlock/namespaces +
   rlimits) wanted before VM work, as fast default for low-risk local runs?
5. Which tools must work inside VM at MVP: exec + fs_read/write/list/grep/tree/
   squeezer/apply_patch/context_yank only, or also term/scripts/relics/feeds?


## Status refresh — 2026-12-18 post round-2 eval

- Confirmed fixed from S-list: exec whitelist token-boundary + shell metachar
  rejection, styled-JSON path extraction probes, `context_yank` source/dest
  validation+rewrite, `apply_patch` Move-to validation+rewrite, tree/squeezer
  path gating, arbitrary absolute symlink writes removed, docker hardening flags
  + build context cleanup (S11 partial/S19 temp fixed), chroot runtime/dry-run
  warning (still accepted by policy as advisory), server CORS allowlist + origin
  gate + constant-time auth + atomic busy claim + body/WS caps.
- Still open / residual (round-2 server+sandbox eval):
  - S15 policy parsing updated: SandboxPolicy now parses params with jsoncpp
    (`parseJsonObject`) for string/bool/argv extraction and rewrite; malformed
    JSON fails closed under sandbox. Residual: rewritePath reserializes target
    field only; deep nested/other key rewrites still limited; TOCTOU pre-open.
  - Process mode is guardrails, not OS confinement (no namespaces/seccomp/
    landlock/cgroups/rlimits); docs rename it admissibility/guardrails.
  - Script/unknown tool names now get generic path-key (path/file/source/src/
    dest/destination/target/root/cwd/dir/output) + URL-key host validation in
    validate(); non-string path fails closed. Residual: rewritePath only rewrites
    the primary path field for known tools (script-tool guest bind paths not
    rewritten); context_yank/apply_patch checks happen pre-open (TOCTOU).
  - `readonly` blocks `fs_write` only, not mutating commands via whitelisted exec.
  - Network policy split: process network informational; docker `out` = bridge;
    net_policy SSRF misses IPv4-mapped IPv6 and some special-use ranges; no
    resolved-IP pinning across redirects.
  - Server: SSE/OpenAI streams buffered in-memory (no chunked sink); WS disconnect
    does not cancel running prompt workers; OpenAI-compat chatcmpl id constant;
    wildcard CORS now ignored unless `LEVIATHAN_CORS_ALLOW_WILDCARD=1`; no TLS/
    rate limiting (local/trusted network + reverse proxy documented).
- VM mode remains design-only pending operator backend/execution-model choice.
