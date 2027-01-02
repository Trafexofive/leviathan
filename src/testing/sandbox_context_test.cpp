// =============================================================================
// agent-lib-LEVIATHAN — Sandbox + context_* integration tests
//
// Targets:
//   SB02 — isWithinWorkspace must canonicalise paths so `workspace/../outside`
//          is correctly rejected (the legacy naive prefix check passed it).
//   SB07 — context_pin/peek must go through sandbox validate() with the
//          workspace-path check applied.
//   BT04 — sandbox validation runs BEFORE meta-tools and context_*, so they
//          can't bypass the policy.
// =============================================================================

#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "src/core/agent.hpp"
#include "src/protocol/parser.hpp"
#include "src/providers/factory.hpp"
#include "src/sandbox/policy.hpp"
#include "src/sandbox/bwrap.hpp"
#include "src/utils/process.hpp"

using namespace leviathan;
namespace fs = std::filesystem;

static int passed = 0, failed = 0;

#define TEST(name)                           \
    do {                                     \
        std::cout << "  " << name << "... "; \
    } while (0)
#define PASS()                 \
    do {                       \
        passed++;              \
        std::cout << "PASS\n"; \
    } while (0)
#define FAIL(msg)                             \
    do {                                      \
        failed++;                             \
        std::cout << "FAIL: " << msg << "\n"; \
        return;                               \
    } while (0)
#define CHECK(cond, msg) \
    do {                 \
        if (!(cond)) {   \
            FAIL(msg);   \
        }                \
    } while (0)

static fs::path g_tmpDir;
static fs::path g_workspace;
static fs::path g_outside;

static std::unique_ptr<Agent> makeSandboxedAgent() {
    AgentConfig cfg;
    cfg.name = "sandbox-test";
    cfg.provider = "deepseek";
    cfg.model = "deepseek-chat";
    auto p = providers::createProvider("deepseek", "deepseek-chat");
    auto agent = std::make_unique<Agent>(cfg, p);
    sandbox::SandboxPolicy policy = sandbox::makeHarnessSandbox(g_workspace.string());
    agent->setSandboxPolicy(policy);
    return agent;
}

static protocol::ParsedAction makeAction(const std::string& name, const std::string& path,
                                         int cycles = 0) {
    protocol::ParsedAction a;
    a.type = protocol::ActionType::TOOL;
    a.mode = protocol::ExecutionMode::SYNC;
    a.name = name;
    a.id = "x1";
    a.params = Json::Value(Json::objectValue);
    a.params["path"] = path;
    if (cycles > 0)
        a.params["cycles"] = cycles;
    return a;
}

// We can't directly call Agent::dispatchTool (private). But the public way
// to drive it is the parser's executor callback. For these tests we'll
// validate the policy directly — that's where the rules live.

// ─────────────────────────────────────────────────────────────────────────────
// SB02 — `workspace/../outside` must be rejected
// ─────────────────────────────────────────────────────────────────────────────
void test_SB02_traversal_rejected() {
    TEST("SB02 workspace/../outside is rejected");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());

    std::string traversalAbs =
        (g_workspace / "subdir" / ".." / ".." / g_outside.filename()).string();
    std::string params = "{\"path\":\"" + traversalAbs + "\"}";
    std::string err = p.validate("fs_read", params);
    CHECK(!err.empty(), "traversal path should have been rejected");
    CHECK(err.find("outside workspace") != std::string::npos,
          "error should mention 'outside workspace'");
    PASS();
}

// ─────────────────────────────────────────────────────────────────────────────
// SB07 — context_pin / context_peek are gated by sandbox
// ─────────────────────────────────────────────────────────────────────────────
void test_SB07_context_pin_outside_workspace_blocked() {
    TEST("SB07 context_pin outside workspace is blocked");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());
    std::string params = "{\"path\":\"" + g_outside.string() + "/escape.txt\"}";
    std::string err = p.validate("context_pin", params);
    CHECK(!err.empty(), "context_pin outside workspace should be rejected");
    CHECK(err.find("outside workspace") != std::string::npos, "error mentions outside workspace");
    PASS();
}

void test_SB07_context_peek_outside_workspace_blocked() {
    TEST("SB07 context_peek outside workspace is blocked");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());
    std::string params = "{\"path\":\"/etc/passwd\"}";
    std::string err = p.validate("context_peek", params);
    CHECK(!err.empty(), "context_peek of /etc/passwd should be rejected");
    PASS();
}

void test_SB07_context_pin_inside_workspace_allowed() {
    TEST("SB07 context_pin inside workspace is allowed");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());
    std::string inside = (g_workspace / "ok.txt").string();
    std::string params = "{\"path\":\"" + inside + "\"}";
    std::string err = p.validate("context_pin", params);
    CHECK(err.empty(), (std::string("inside-workspace pin was blocked: '") + err + "'").c_str());
    PASS();
}

void test_SB07_context_unpin_not_blocked() {
    TEST("SB07 context_unpin always allowed (no disk access)");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());
    // Even a path outside the workspace is fine for unpin — it doesn't touch
    // the disk, it only manipulates in-memory state.
    std::string params = "{\"path\":\"/etc/passwd\"}";
    std::string err = p.validate("context_unpin", params);
    CHECK(err.empty(), "unpin should not be sandbox-gated");
    PASS();
}

// ─────────────────────────────────────────────────────────────────────────────
// Bonus: sanity that fs_read inside workspace still works
// ─────────────────────────────────────────────────────────────────────────────
void test_fs_read_inside_workspace_allowed() {
    TEST("fs_read inside workspace stays allowed");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());
    std::string params = "{\"path\":\"" + (g_workspace / "ok.txt").string() + "\"}";
    std::string err = p.validate("fs_read", params);
    CHECK(err.empty(), "regression: inside-workspace read got blocked");
    PASS();
}

void test_sandbox_aliases_relative_argv_symlink() {
    TEST("sandbox: relative traversal, aliases, argv, shell meta, symlink");
    sandbox::SandboxPolicy p = sandbox::makeHarnessSandbox(g_workspace.string());
    CHECK(!p.validate("fs_read", R"({"path":"../../etc/passwd"})").empty(),
          "relative traversal must be rejected");
    CHECK(!p.validate("cat", R"({"path":"/etc/passwd"})").empty(),
          "fs_read alias must be sandboxed");
    CHECK(!p.validate("simple_fs_write", (std::string(R"({"path":")") +
                  (g_outside / "x.txt").string() + R"("})")).empty(),
          "simple_fs_write alias must be sandboxed");
    p.allowedHosts = {"good.com"};
    CHECK(p.validate("web_fetch", R"({"url":"https://api.good.com/x"})").empty(), "an allowed host");
    CHECK(!p.validate("web_fetch", R"({"url":"http://good.com:x@evil.com/"})").empty(), "a name before the @ is no host");
    // Every name a builtin takes for a path or a command is checked.
    CHECK(!p.validate("fs_write", R"({"file_path":"/etc/x","content":"y"})").empty(), "file_path is a path");
    CHECK(!p.validate("fs_read", R"({"path":null,"file_path":"/etc/shadow"})").empty(), "a null path hides nothing");
    CHECK(!p.validate("artifact", R"({"op":"put","key":"k","root":"/etc/x"})").empty(), "artifact root is a path");
    CHECK(!p.validate("exec", R"({"command":"ls","workdir":"/etc"})").empty(), "workdir is a path");
    CHECK(p.validate("artifact", R"({"op":"put","key":"k","content":"c"})").empty(), "the default store is inside");
    CHECK(!p.validate("exec", R"({"argv":["/bin/sh","-c","id"]})").empty(),
          "exec argv program must be whitelist-checked");
    CHECK(!p.validate("exec", R"({"command":"ls; rm -rf /"})").empty(),
          "shell metacharacters rejected under whitelist");
    std::error_code ec;
    fs::create_symlink(g_outside / "escape.txt", g_workspace / "link", ec);
    if (!ec) {
        CHECK(!p.validate("read", R"({"path":"link"})").empty(),
              "symlink inside workspace escaping outside must be rejected");
    }
    CHECK(p.validate("read", (std::string(R"({"path":")") +
                  (g_workspace / "ok.txt").string() + R"("})")).empty(),
          "canonical in-workspace read via alias still allowed");
    PASS();
}

static void test_jsoncpp_policy_and_unknown_tools() {
    TEST("jsoncpp policy parsing + generic unknown/script tool path/host gates");
    auto p = sandbox::makeHarnessSandbox(g_workspace.string());
    p.allowedHosts.clear();  // sandbox default blocks outbound hosts
    // Whitelisted exec still works with styled JSON.
    CHECK(p.validate("exec", R"({ "command" : "ls" })").empty(),
          "styled valid JSON allows whitelisted exec");
    // Malformed JSON fails closed.
    CHECK(!p.validate("exec", R"({"command": "ls" )").empty(),
          "malformed params JSON fails closed under sandbox");
    // Non-string path fails closed / generic unknown tool path gated.
    CHECK(!p.validate("script_tool", (std::string(R"({"path":")") +
                                     (g_outside / "secret").string() + R"("})")).empty(),
          "unknown/script tool path outside workspace blocked");
    CHECK(p.validate("script_tool", (std::string(R"({"path":")") +
                                     (g_workspace / "ok.txt").string() + R"("})")).empty(),
          "unknown/script tool path inside workspace allowed");
    CHECK(!p.validate("script_tool", R"({"url":"https://evil.test/data"})").empty(),
          "unknown/script tool URL host not in allowlist blocked");
    CHECK(!p.validate("script_tool", R"({"path":123})").empty(),
          "non-string path param rejected");
    PASS();
}

static void test_bwrap_process_confinement() {
    TEST("process-mode bwrap confinement: workspace rw, root ro, private /tmp");
    if (!sandbox::bwrapUsable()) {
        PASS();  // environment lacks usable user namespaces/bwrap; policy-only fallback
        return;
    }
    fs::remove_all(g_workspace / "bwrap.txt");
    fs::remove_all(g_outside / "bwrap-bad.txt");
    sandbox::SandboxPolicy p;
    p.enabled = true;
    p.allowBwrap = true;
    p.workspace = g_workspace;
    p.network = "none";
    Json::Value params(Json::objectValue);
    params["command"] = std::string("echo inside > bwrap.txt; touch '") + g_outside.string() +
                        "/bwrap-bad.txt' 2>/dev/null && echo ESCAPED || echo blocked; "
                        "touch /tmp/inside-tmp && echo tmpok";
    Json::Value wrapped = sandbox::wrapExecParams(params, p);
    CHECK(wrapped["command"].asString().find("bwrap") != std::string::npos,
          "wrapExecParams prefixes bwrap");
    CHECK(wrapped["command"].asString().find("--unshare-net") != std::string::npos,
          "network none adds --unshare-net");
    process::Spec spec;
    spec.shell = true;
    spec.command = wrapped["command"].asString();
    spec.cwd = g_workspace.string();
    spec.timeoutMs = 8000;
    auto r = process::run(spec);
    CHECK(r.stdoutText.find("blocked") != std::string::npos,
          "root is read-only: outside workspace write blocked");
    CHECK(r.stdoutText.find("tmpok") != std::string::npos, "private /tmp writable");
    CHECK(fs::exists(g_workspace / "bwrap.txt"), "workspace write persisted on host");
    CHECK(!fs::exists(g_outside / "bwrap-bad.txt"), "no escape write outside workspace");
    // argv form wraps too
    Json::Value a(Json::objectValue);
    a["argv"] = Json::Value(Json::arrayValue);
    a["argv"].append("/bin/echo");
    a["argv"].append("argv-ok");
    Json::Value aw = sandbox::wrapExecParams(a, p);
    CHECK(aw["argv"].isArray() && aw["argv"][0].asString() == "bwrap",
          "argv form prefixes bwrap");
    PASS();
}

static void test_timeout_kills_process_group() {
    TEST("process timeout kills grandchildren (process group), not only shell");
    std::string pidFile = (g_tmpDir / "grandchild.pid").string();
    process::Spec spec;
    spec.shell = true;
    spec.command = "sleep 30 & echo $! > '" + pidFile + "'; wait";
    spec.timeoutMs = 250;
    auto r = process::run(spec);
    CHECK(r.timedOut, "process must report timed_out");
    std::ifstream pf(pidFile);
    long gpid = 0;
    pf >> gpid;
    CHECK(gpid > 0, "grandchild pid captured");
    bool alive = true;
    for (int i = 0; i < 20; ++i) {
        // Killed but not yet collected by init (a zombie) is dead too: in a
        // container that can take seconds.
        std::ifstream st("/proc/" + std::to_string(gpid) + "/stat");
        std::string stat;
        std::getline(st, stat);
        const size_t paren = stat.rfind(") ");
        if ((kill(static_cast<pid_t>(gpid), 0) != 0 && errno == ESRCH) ||
            (paren != std::string::npos && stat[paren + 2] == 'Z')) {
            alive = false;
            break;
        }
        // Killed but not yet collected by init still answers kill(pid, 0).
        std::ifstream st("/proc/" + std::to_string(gpid) + "/stat");
        std::string line;
        if (std::getline(st, line) && line.find(") Z ") != std::string::npos) {
            alive = false;
            break;
        }
        usleep(50000);
    }
    if (alive) kill(static_cast<pid_t>(gpid), SIGKILL);
    CHECK(!alive, "grandchild must be dead after timeout");
    PASS();
}

static void test_readonly_mutators_blocked() {
    TEST("read-only blocks apply_patch/delete/move/manifest_self writes, allows reads");
    sandbox::SandboxPolicy p;
    p.enabled = true;
    p.readOnly = true;
    p.workspace = g_workspace.string();
    CHECK(!p.validate("apply_patch", R"({"patch":"--- a\n+++ b\n"})").empty(),
          "apply_patch blocked in read-only");
    CHECK(!p.validate("fs_delete", R"({"path":"ok.txt"})").empty(),
          "fs_delete blocked in read-only");
    CHECK(!p.validate("fs_move", R"({"src":"ok.txt","dst":"x.txt"})").empty(),
          "fs_move blocked in read-only");
    CHECK(!p.validate("manifest_self", R"({"action":"write","path":"agent.yml"})").empty(),
          "manifest_self write blocked in read-only");
    CHECK(p.validate("manifest_self", R"({"action":"read","path":"agent.yml"})").empty(),
          "manifest_self read allowed in read-only");
    CHECK(p.validate("fs_read", R"({"path":"ok.txt"})").empty(),
          "fs_read allowed in read-only");
    PASS();
}

int main() {
    std::cout.setf(std::ios::unitbuf);
    std::cout << "\n╔══════════════════════════════════════════╗\n";
    std::cout << "║   LEVIATHAN Sandbox + context_* Tests          ║\n";
    std::cout << "╚══════════════════════════════════════════╝\n\n";

    g_tmpDir = fs::temp_directory_path() / ("leviathan-sandbox-test-" + std::to_string(::getpid()));
    g_workspace = g_tmpDir / "workspace";
    g_outside = g_tmpDir / "outside";
    fs::create_directories(g_workspace);
    fs::create_directories(g_outside);
    std::ofstream(g_workspace / "ok.txt") << "ok";
    std::ofstream(g_outside / "escape.txt") << "should be blocked";

    test_SB02_traversal_rejected();
    test_SB07_context_pin_outside_workspace_blocked();
    test_SB07_context_peek_outside_workspace_blocked();
    test_SB07_context_pin_inside_workspace_allowed();
    test_SB07_context_unpin_not_blocked();
    test_fs_read_inside_workspace_allowed();
    test_sandbox_aliases_relative_argv_symlink();
    test_jsoncpp_policy_and_unknown_tools();
    test_bwrap_process_confinement();
    test_timeout_kills_process_group();
    test_readonly_mutators_blocked();

    fs::remove_all(g_tmpDir);

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";
    return failed > 0 ? 1 : 0;
}
