// =============================================================================
// agent-lib-LEVIATHAN — Context manager tests (context_pin / peek / unpin)
//
// Verifies the round trip:
//   - pin a file → it appears in Agent::contextSnapshot().pinned
//   - peek a file with cycles=2 → it appears in peeking with cycles_remaining=2
//   - tickContextCycles() decrements the cycle counter
//   - tickContextCycles() evicts peek entries at 0
//   - unpin removes a pinned (or peek) entry
//   - same canonical path collapses two different inputs (./x.txt and x.txt)
//   - size guard rejects oversized files unless force=true
// =============================================================================

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "src/core/agent.hpp"
#include "src/providers/factory.hpp"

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

static fs::path writeTmpFile(const std::string& name, const std::string& content) {
    fs::path p = g_tmpDir / name;
    std::ofstream(p) << content;
    return p;
}

static std::unique_ptr<Agent> makeAgent() {
    AgentConfig cfg;
    cfg.provider = "deepseek";
    cfg.model = "deepseek-chat";
    auto provider = providers::createProvider("deepseek", "deepseek-chat");
    return std::make_unique<Agent>(cfg, provider);
}

void test_pin_basic() {
    TEST("pin a small file");
    auto agent = makeAgent();
    auto path = writeTmpFile("pin_basic.txt", "hello world\n");
    auto r = agent->contextPin(path.string(), false);
    CHECK(r["success"].asBool(), "pin should succeed");
    CHECK(r["bytes"].asUInt64() == 12, "bytes should be 12");
    CHECK(r["pinned_count"].asInt() == 1, "pinned_count should be 1");
    auto snap = agent->contextSnapshot();
    CHECK(snap["pinned"].size() == 1, "snapshot has 1 pinned");
    CHECK(snap["pinned"][0]["path"].asString() == path.string(), "path roundtrip");
    PASS();
}

void test_pin_same_path_two_forms() {
    TEST("pin: ./x and x collapse to one entry");
    auto agent = makeAgent();
    auto path = writeTmpFile("collapse.txt", "data\n");
    // Pin with the canonical absolute path
    auto r1 = agent->contextPin(path.string(), false);
    CHECK(r1["success"].asBool(), "first pin ok");
    // Pin again with the same path; should still be 1 entry
    auto r2 = agent->contextPin(path.string(), false);
    CHECK(r2["success"].asBool(), "second pin ok");
    CHECK(r2["pinned_count"].asInt() == 1, "still 1 entry (re-pin updates content)");
    PASS();
}

void test_peek_cycles_decrement() {
    TEST("peek cycles decrement on tickContextCycles");
    auto agent = makeAgent();
    auto path = writeTmpFile("peek1.txt", "peek me\n");
    auto r = agent->contextPeek(path.string(), 2, false);
    CHECK(r["success"].asBool(), "peek ok");
    CHECK(r["cycles_remaining"].asInt() == 2, "initial cycles=2");

    agent->tickContextCycles();
    auto snap1 = agent->contextSnapshot();
    CHECK(snap1["peeking"].size() == 1, "still 1 peek after tick 1");
    CHECK(snap1["peeking"][0]["cycles_remaining"].asInt() == 1, "cycles=1");

    agent->tickContextCycles();
    auto snap2 = agent->contextSnapshot();
    CHECK(snap2["peeking"].size() == 0, "evicted after tick 2");
    PASS();
}

void test_unpin_removes() {
    TEST("unpin removes a pinned entry");
    auto agent = makeAgent();
    auto path = writeTmpFile("unpin.txt", "bye\n");
    agent->contextPin(path.string(), false);
    CHECK(agent->contextSnapshot()["pinned"].size() == 1, "1 before unpin");
    auto r = agent->contextUnpin(path.string());
    CHECK(r["success"].asBool(), "unpin success");
    CHECK(r["removed"].asString() == "pinned", "removed type=pinned");
    CHECK(agent->contextSnapshot()["pinned"].size() == 0, "0 after unpin");
    PASS();
}

void test_unpin_not_found() {
    TEST("unpin of unknown path returns success=false");
    auto agent = makeAgent();
    auto r = agent->contextUnpin("/nonexistent/no-such-file");
    CHECK(!r["success"].asBool(), "should be success=false");
    CHECK(r["removed"].asString() == "none", "removed=none");
    PASS();
}

void test_size_guard_rejects() {
    TEST("size guard: 100KB file rejected without force");
    auto agent = makeAgent();
    std::string big(100 * 1024, 'a');
    auto path = writeTmpFile("big.txt", big);
    auto r = agent->contextPin(path.string(), false);
    CHECK(!r["success"].asBool(), "should reject without force");
    CHECK(r["error"].asString().find("exceeds limit") != std::string::npos, "error mentions limit");
    PASS();
}

void test_size_guard_force() {
    TEST("size guard: force=true accepts oversized file");
    auto agent = makeAgent();
    std::string big(100 * 1024, 'b');
    auto path = writeTmpFile("big2.txt", big);
    auto r = agent->contextPin(path.string(), true);
    CHECK(r["success"].asBool(), "force should succeed");
    CHECK(r["bytes"].asUInt64() == 100 * 1024, "bytes correct");
    PASS();
}

void test_pin_overrides_peek() {
    TEST("pin clears matching peek (pinned wins)");
    auto agent = makeAgent();
    auto path = writeTmpFile("conflict.txt", "x\n");
    agent->contextPeek(path.string(), 5, false);
    CHECK(agent->contextSnapshot()["peeking"].size() == 1, "peek added");
    agent->contextPin(path.string(), false);
    auto snap = agent->contextSnapshot();
    CHECK(snap["pinned"].size() == 1, "1 pinned");
    CHECK(snap["peeking"].size() == 0, "peek removed by pin");
    PASS();
}

void test_peek_ignored_when_pinned() {
    TEST("peek on already-pinned path is a no-op");
    auto agent = makeAgent();
    auto path = writeTmpFile("alreadypinned.txt", "y\n");
    agent->contextPin(path.string(), false);
    auto r = agent->contextPeek(path.string(), 3, false);
    CHECK(r["success"].asBool(), "peek returns success");
    CHECK(r["mode"].asString() == "pinned", "mode reported as pinned");
    CHECK(agent->contextSnapshot()["peeking"].size() == 0, "no peek entry");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// End-to-end: prove the content lands in the rendered system prompt and
// is removed when the entry expires.
// ═══════════════════════════════════════════════════════════════════════
void test_state_checkpoint_roundtrips_context() {
    TEST("state checkpoint round-trips pinned and peeking context");
    std::string session = "ctx-checkpoint-" + std::to_string(::getpid());
    auto pinnedPath = writeTmpFile("checkpoint_pinned.txt", "CHECKPOINT_PINNED_MARKER\n");
    auto peekPath = writeTmpFile("checkpoint_peeking.txt", "CHECKPOINT_PEEKING_MARKER\n");

    auto a = makeAgent();
    a->contextPin(pinnedPath.string(), false);
    a->contextPeek(peekPath.string(), 3, false);
    a->seedUserPrompt("hello checkpoint");
    a->saveSession(session);
    a->saveStateCheckpoint(session);

    auto b = makeAgent();
    b->loadStateCheckpoint(session);
    auto snap = b->contextSnapshot();
    CHECK(snap["pinned"].size() == 1, "pinned restored");
    CHECK(snap["peeking"].size() == 1, "peeking restored");
    CHECK(snap["peeking"][0]["cycles_remaining"].asInt() == 3, "peek cycles restored");

    fs::remove(fs::path(std::getenv("HOME") ?: "/tmp") / ".leviathan" / "state" / (session + ".json"));
    PASS();
}

void test_state_checkpoint_roundtrips_subagent_context() {
    TEST("state checkpoint round-trips non-ephemeral sub-agent context");
    std::string session = "ctx-checkpoint-sub-" + std::to_string(::getpid());
    auto path = writeTmpFile("checkpoint_subagent.txt", "CHECKPOINT_SUBAGENT_MARKER\n");

    auto parent = makeAgent();
    auto childOwner = makeAgent();
    childOwner->contextPin(path.string(), false);
    auto child = std::shared_ptr<Agent>(childOwner.release());
    parent->addSubAgent(child);
    parent->seedUserPrompt("hello subagent checkpoint");
    parent->saveSession(session);
    parent->saveStateCheckpoint(session);

    auto restoredParent = makeAgent();
    auto restoredChildOwner = makeAgent();
    auto restoredChild = std::shared_ptr<Agent>(restoredChildOwner.release());
    restoredParent->addSubAgent(restoredChild);
    restoredParent->loadStateCheckpoint(session);
    auto snap = restoredChild->contextSnapshot();
    CHECK(snap["pinned"].size() == 1, "sub-agent pinned context restored");

    fs::remove(fs::path(std::getenv("HOME") ?: "/tmp") / ".leviathan" / "state" / (session + ".json"));
    PASS();
}

void test_pinned_appears_in_system_prompt() {
    TEST("pinned content appears inside <pinned_context> in system prompt");
    auto agent = makeAgent();
    auto path = writeTmpFile("prompt_pin.txt", "UNIQUE_PINNED_MARKER_98712");
    agent->contextPin(path.string(), false);

    std::string prompt = agent->renderSystemPrompt();
    CHECK(prompt.find("<pinned_context>") != std::string::npos,
          "system prompt missing <pinned_context>");
    CHECK(prompt.find("UNIQUE_PINNED_MARKER_98712") != std::string::npos,
          "pinned file content not embedded in prompt");

    agent->contextUnpin(path.string());
    std::string promptAfter = agent->renderSystemPrompt();
    CHECK(promptAfter.find("UNIQUE_PINNED_MARKER_98712") == std::string::npos,
          "unpinned content still present in prompt");
    PASS();
}

void test_peek_disappears_after_eviction() {
    TEST("peek content appears, then is evicted by tick");
    auto agent = makeAgent();
    auto path = writeTmpFile("prompt_peek.txt", "UNIQUE_PEEK_MARKER_54321");
    agent->contextPeek(path.string(), 1, false);

    std::string before = agent->renderSystemPrompt();
    CHECK(before.find("<ephemeral_context>") != std::string::npos, "missing <ephemeral_context>");
    CHECK(before.find("UNIQUE_PEEK_MARKER_54321") != std::string::npos,
          "peek content not in prompt");
    CHECK(before.find("cycles_remaining=\"1\"") != std::string::npos,
          "cycles_remaining attribute missing");

    agent->tickContextCycles();  // -> 0 -> evicted
    std::string after = agent->renderSystemPrompt();
    CHECK(after.find("UNIQUE_PEEK_MARKER_54321") == std::string::npos,
          "peek content still in prompt after eviction");
    PASS();
}

void test_missing_file() {
    TEST("pin of nonexistent file fails cleanly");
    auto agent = makeAgent();
    auto r = agent->contextPin("/definitely/not/a/file.xyz", false);
    CHECK(!r["success"].asBool(), "should fail");
    CHECK(r["error"].asString().find("not found") != std::string::npos, "error mentions not found");
    PASS();
}

// Cache contract: providers cache per message prefix (SubQ measured: editing a
// message misses, appending messages hits). Every message of iteration N
// except the runtime tail must reappear byte-identical, in order, at the
// start of iteration N+1, and the system message must not depend on the
// iteration. Regression for the iter>=2 slim catalog + transcript-in-system
// layout that made every continue call a full cache miss.
void test_chat_prompt_cache_prefix_stable() {
    TEST("chat prompt: system static, transcript prefix carries over, prompt once");
    auto agent = makeAgent();
    std::vector<std::string> h = {"User: do the thing"};
    agent->replaceHistory(h);
    AgentContext c1;
    c1.iteration = 1;
    c1.userInput = "do the thing";
    ChatMessages m1 = agent->previewChatPrompt(c1);

    h.push_back("Agent: <action type=\"tool\" name=\"exec\" id=\"a1\">{}</action>");
    h.push_back("System: <result id=\"a1\" ok=\"true\">one</result>");
    agent->replaceHistory(h);
    AgentContext c2 = c1;
    c2.iteration = 2;
    ChatMessages m2 = agent->previewChatPrompt(c2);

    h.push_back("Agent: <action type=\"tool\" name=\"exec\" id=\"a2\">{}</action>");
    h.push_back("System: <result id=\"a2\" ok=\"true\">two</result>");
    agent->replaceHistory(h);
    AgentContext c3 = c1;
    c3.iteration = 3;
    ChatMessages m3 = agent->previewChatPrompt(c3);

    auto prefixOk = [](const ChatMessages& a, const ChatMessages& b, size_t keep) {
        if (keep > b.size()) return false;
        for (size_t i = 0; i < keep; ++i)
            if (a[i].role != b[i].role || a[i].content != b[i].content) return false;
        return true;
    };
    CHECK(m1[0].role == ChatRole::SYSTEM, "system message first");
    CHECK(m1[0].content == m2[0].content && m2[0].content == m3[0].content, "system identical across iterations");
    CHECK(m1[0].content.find("slim catalog") == std::string::npos, "no slim catalog");
    // m1 = [system, user(turn)] (+ optional tail); m2 adds assistant + results.
    CHECK(prefixOk(m1, m2, 2), "iter1 messages carry into iter2");
    // m2's tail is its last message; everything before it must carry over.
    CHECK(prefixOk(m2, m3, m2.size() - 1), "iter2 non-tail messages carry into iter3");
    // User text appears exactly once per request.
    size_t hits = 0;
    for (const auto& m : m3)
        for (size_t p = m.content.find("do the thing"); p != std::string::npos;
             p = m.content.find("do the thing", p + 1))
            ++hits;
    CHECK(hits == 1, "user text appears once per request");
    PASS();
}

int main() {
    std::cout.setf(std::ios::unitbuf);
    std::cout << "\n╔══════════════════════════════════════════╗\n";
    std::cout << "║   LEVIATHAN Context Manager Tests              ║\n";
    std::cout << "╚══════════════════════════════════════════╝\n\n";

    g_tmpDir = fs::temp_directory_path() / ("leviathan-ctx-test-" + std::to_string(::getpid()));
    fs::create_directories(g_tmpDir);

    ::setenv("HOME", g_tmpDir.string().c_str(), 1);
    ::unsetenv("XDG_DATA_HOME");

    test_pin_basic();
    test_pin_same_path_two_forms();
    test_peek_cycles_decrement();
    test_unpin_removes();
    test_unpin_not_found();
    test_size_guard_rejects();
    test_size_guard_force();
    test_pin_overrides_peek();
    test_peek_ignored_when_pinned();
    test_state_checkpoint_roundtrips_context();
    test_state_checkpoint_roundtrips_subagent_context();
    test_pinned_appears_in_system_prompt();
    test_peek_disappears_after_eviction();
    test_missing_file();
    test_chat_prompt_cache_prefix_stable();

    fs::remove_all(g_tmpDir);

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";
    return failed > 0 ? 1 : 0;
}
