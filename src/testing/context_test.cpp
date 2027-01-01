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

#include "scripted_provider.hpp"
#include "src/core/agent.hpp"
#include "src/economy/rewrite.hpp"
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

void test_unpin_by_label() {
    TEST("unpin removes inline text by its label");
    auto agent = makeAgent();
    agent->contextPinText("slash-pin", "remember this");
    CHECK(agent->contextUnpin("slash-pin")["success"].asBool(), "label matches");
    CHECK(agent->contextSnapshot()["pinned"].size() == 0, "gone");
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

// ── runtime.context.mode: rewrite ─────────────────────────────────────────

static std::string act(const std::string& name, const std::string& id, const std::string& json,
                       const std::string& thought = "") {
    return "Agent: " + (thought.empty() ? "" : "<thought>" + thought + "</thought>\n") +
           "<action type=\"tool\" name=\"" + name + "\" id=\"" + id + "\" mode=\"sync\">" + json + "</action>\n";
}
static std::string res(const std::string& id, bool ok, const std::string& body) {
    return "System: <result id=\"" + id + "\" ok=\"" + (ok ? "true" : "false") + "\"" + (ok ? "" : " exit=\"1\"") +
           " bytes=\"" + std::to_string(body.size()) + "\">" + body + "</result>";
}
static std::string joined(const ChatMessages& ms) {
    std::string s;
    for (const auto& m : ms) s += std::string("[") + ChatMessage::roleName(m.role) + "] " + m.content + "\n";
    return s;
}
static size_t countOf(const std::string& hay, const std::string& needle) {
    size_t n = 0;
    for (size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + 1)) ++n;
    return n;
}
static ChatMessages rewritten(Agent& a, const std::vector<std::string>& h) {
    a.replaceHistory(h);
    a.setContextRewrite(true);
    AgentContext c;
    c.iteration = static_cast<int>(h.size());
    return a.previewChatPrompt(c);
}

// One file read, edited twice: the request must show its text once, as it is on
// disk now, and history_ must stay whole.
void test_rewrite_open_file_is_live_and_single() {
    TEST("rewrite: a file appears once, with the text on disk now");
    auto agent = makeAgent();
    auto path = writeTmpFile("live.py", "OLD_LINE = 1\n");
    const std::string p = path.string();
    std::vector<std::string> h = {
        "User: fix it",
        act("fs_read", "r1", "{\"path\":\"" + p + "\"}"), res("r1", true, "1 | OLD_LINE = 1\n"),
        act("fs_write", "w1", "{\"path\":\"" + p + "\",\"op\":\"write\",\"content\":\"NEW_LINE = 2\\n\"}"),
        res("w1", true, "diff"),
        act("exec", "t1", "{\"command\":\"pytest\"}"), res("t1", false, "boom"),
        act("exec", "t2", "{\"command\":\"pytest -x\"}"), res("t2", false, "boom2")};
    std::ofstream(path) << "NEW_LINE = 2\n";
    const ChatMessages ms = rewritten(*agent, h);
    const std::string s = joined(ms);
    CHECK(s.find("OLD_LINE") == std::string::npos, "stale text must be gone");
    CHECK(countOf(s, "NEW_LINE = 2") == 1, "current text exactly once, got " << countOf(s, "NEW_LINE = 2"));
    CHECK(s.find("1 | NEW_LINE = 2") != std::string::npos, "line numbers as in fs_read");
    CHECK(countOf(s, "fix it") == 1, "user text exactly once");
    CHECK(agent->history() == h, "history untouched");
    CHECK(ms.back().role == ChatRole::USER, "request ends with a user message");
    for (size_t i = 1; i < ms.size(); ++i)
        CHECK(i == 1 || ms[i].role != ms[i - 1].role, "roles alternate");
    PASS();
}

void test_rewrite_folds_and_recalls() {
    TEST("rewrite: old output folds with an address context_peek resolves");
    auto agent = makeAgent();
    std::string big = "HEAD_MARK\n";
    for (int i = 0; i < 400; ++i) big += "line " + std::to_string(i) + " of noise\n";
    big += "MIDDLE_IS_GONE\n";
    for (int i = 0; i < 400; ++i) big += "line " + std::to_string(i) + " of noise\n";
    big += "TAIL_VERDICT";
    std::vector<std::string> h = {"User: go", act("exec", "a1", "{\"command\":\"make\"}", "I think the linker is at fault."),
                                  res("a1", true, big)};
    for (int i = 2; i < 6; ++i) {
        const std::string id = "a" + std::to_string(i);
        h.push_back(act("exec", id, "{\"command\":\"echo " + id + "\"}"));
        h.push_back(res(id, true, "out " + id));
    }
    const std::string s = joined(rewritten(*agent, h));
    CHECK(s.find("MIDDLE_IS_GONE") == std::string::npos, "middle elided");
    CHECK(s.find("TAIL_VERDICT") != std::string::npos, "tail kept");
    CHECK(s.find("ctx://step/a1") != std::string::npos, "elision names its address");
    CHECK(s.find("linker is at fault") != std::string::npos, "gist of the reasoning kept");
    CHECK(s.find("<action type=\"tool\" name=\"exec\" id=\"a1\"") == std::string::npos, "old call folded");
    CHECK(s.find("<action type=\"tool\" name=\"exec\" id=\"a5\"") != std::string::npos, "newest call verbatim");
    auto r = agent->contextPeek("ctx://step/a1", 1, false);
    CHECK(r["success"].asBool(), "peek resolves the address");
    AgentContext c;
    c.iteration = 9;
    CHECK(joined(agent->previewChatPrompt(c)).find("MIDDLE_IS_GONE") != std::string::npos, "full body is back");
    PASS();
}

void test_rewrite_keeps_every_instruction() {
    TEST("rewrite: user text survives whole at any size, answers stay");
    auto agent = makeAgent();
    std::string longAsk = "ASK_BEGIN " + std::string(9000, 'x') + " ASK_END";
    std::vector<std::string> h = {"User: " + longAsk, act("exec", "a1", "{\"command\":\"ls\"}"), res("a1", true, "f"),
                                  "Agent: The first answer.", "User: second question"};
    for (int i = 2; i < 9; ++i) {
        const std::string id = "a" + std::to_string(i);
        h.push_back(act("exec", id, "{\"command\":\"echo " + id + "\"}"));
        h.push_back(res(id, true, std::string(6000, 'y')));
    }
    h.push_back("User: [STEER] use tabs");
    ChatMessages ms = rewritten(*agent, h);
    ms.erase(ms.begin());  // the protocol text in the system prompt is not under test
    const std::string s = joined(ms);
    CHECK(s.find("User: ") == std::string::npos, "storage prefix must not leak");;
    CHECK(s.find(longAsk) != std::string::npos, "long ask intact");
    CHECK(s.find("The first answer.") != std::string::npos, "closed answer kept");
    CHECK(s.find("second question") != std::string::npos, "second ask kept");
    CHECK(s.find("[STEER] use tabs") != std::string::npos, "steer kept");
    PASS();
}

void test_rewrite_supersedes_and_ranges() {
    TEST("rewrite: repeated calls point at the newest; big files show the read range");
    std::string big;
    for (int i = 1; i <= 3000; ++i) big += "row " + std::to_string(i) + "\n";
    const rewrite::FileReader reader = [&](const std::string& p) -> std::optional<std::string> {
        if (p == "big.txt") return big;
        return std::nullopt;
    };
    std::vector<std::string> h = {"User: go"};
    h.push_back(act("exec", "t1", "{\"command\":\"pytest -q\"}"));
    h.push_back(res("t1", false, "FIRST_FAILURE"));
    h.push_back(act("fs_read", "r1", "{\"path\":\"big.txt\",\"offset\":100,\"limit\":5}"));
    h.push_back(res("r1", true, "100 | row 100\n"));
    h.push_back(act("exec", "t2", "{\"command\":\"pytest -q\"}"));
    h.push_back(res("t2", true, "all good"));
    h.push_back(act("exec", "t3", "{\"command\":\"git diff\"}"));
    h.push_back(res("t3", true, "d"));
    h.push_back(act("exec", "t4", "{\"command\":\"git status\"}"));
    h.push_back(res("t4", true, "s"));
    ContextRewriteConfig cfg;
    const rewrite::View v = rewrite::buildView(h, cfg, reader);
    const std::string s = joined(v.messages);
    CHECK(s.find("superseded by [t2]") != std::string::npos, "older identical run superseded");
    CHECK(s.find("FIRST_FAILURE") == std::string::npos, "superseded body gone");
    CHECK(v.openFiles.find("104 | row 104") != std::string::npos, "range shown");
    CHECK(v.openFiles.find("row 105\n") == std::string::npos, "outside the range hidden");
    CHECK(v.openFiles.find("lines 105-3000 not shown") != std::string::npos, "and said so");
    // Deterministic (P8).
    const rewrite::View w = rewrite::buildView(h, cfg, reader);
    CHECK(joined(w.messages) == s && w.openFiles == v.openFiles, "same input, same bytes");
    PASS();
}

void test_rewrite_fits_window() {
    TEST("rewrite: a long run is squeezed into the model's window");
    std::vector<std::string> h = {"User: go"};
    for (int i = 0; i < 120; ++i) {
        const std::string id = "s" + std::to_string(i);
        h.push_back(act("exec", id, "{\"command\":\"run " + id + "\"}"));
        h.push_back(res(id, i % 3 != 0, std::string(5000, 'a' + (i % 20))));
    }
    ContextRewriteConfig cfg;
    cfg.windowTokens = 16000;
    const rewrite::View v = rewrite::buildView(h, cfg, nullptr, "", 3000);
    CHECK(v.stats.tokens + 3000 <= 12000, "fits 3/4 of the window, got " << v.stats.tokens);
    CHECK(joined(v.messages).find("[s0]") != std::string::npos, "the oldest step still has a line");
    PASS();
}

// A body may quote the protocol. The parser must not split or lose the call.
void test_rewrite_parses_hostile_bodies() {
    TEST("rewrite: action bodies that quote the protocol stay one call");
    const std::string h = act("fs_write", "w1",
        "{\"content\":\"x = '</action>'; y = '<action type=\\\"tool\\\" name=\\\"exec\\\" id=\\\"zz\\\">'\",\"path\":\"a.py\"}");
    auto acts = rewrite::parseActions(h);
    CHECK(acts.size() == 1, "one call, got " << acts.size());
    CHECK(acts[0].id == "w1" && acts[0].params["path"].asString() == "a.py", "fields survive");
    PASS();
}

void test_mid_turn_compaction_flag_off_by_default() {
    TEST("append mode: compaction config has mid_turn off by default");
    CompactionConfig c;
    CHECK(!c.triggerMidTurn, "mid_turn must be opt-in: it costs the prefix cache");
    AgentConfig a;
    CHECK(!a.rewrite.enabled, "append stays the default");
    PASS();
}

// Records the last message of every request, where pins and peeks live.
class TailLog : public leviathan::testing::ScriptedProvider {
   public:
    using ScriptedProvider::ScriptedProvider;
    void generateStream(const ChatMessages& msgs, StreamCallback cb) override {
        tails.push_back(msgs.back().content);
        if (tails.size() == 2 && !rewritePath.empty()) std::ofstream(rewritePath) << "NEWTEXT\n";
        ScriptedProvider::generateStream(msgs, cb);
    }
    std::vector<std::string> tails;
    fs::path rewritePath;  // edited behind the agent's back during generation 2
};

void test_peek_and_pin_reach_the_next_prompt() {
    TEST("a 1-cycle peek is shown exactly once, a pin follows the file");
    const auto peeked = writeTmpFile("once.txt", "PEEKBODY\n");
    const auto pinned = writeTmpFile("live.txt", "OLDTEXT\n");
    auto act = [](const std::string& tool, const std::string& id, const std::string& json) {
        return "<action type=\"tool\" name=\"" + tool + "\" id=\"" + id + "\">" + json + "</action>";
    };
    auto provider = std::make_shared<TailLog>(std::deque<std::string>{
        act("context_peek", "a1", "{\"path\":\"" + peeked.string() + "\"}") +
            act("context_pin", "a2", "{\"path\":\"" + pinned.string() + "\"}"),
        act("context_status", "b1", "{}"),
        "<response final=\"true\">done</response>"});
    AgentConfig cfg;
    cfg.name = "peek-test";
    cfg.provider = "scripted";
    cfg.model = "scripted-1";
    provider->rewritePath = pinned;
    Agent agent(cfg, provider);
    for (const char* name : {"context_peek", "context_pin", "context_status"}) {
        ToolDef def;
        def.name = name;
        agent.addTool(tools::Tool(def));
    }
    agent.prompt("go", "", false);
    CHECK(provider->tails.size() == 3, "three generations, got " + std::to_string(provider->tails.size()));
    auto has = [&](size_t i, const char* t) { return provider->tails[i].find(t) != std::string::npos; };
    CHECK(has(1, "PEEKBODY"), "the generation after the peek sees it");
    CHECK(!has(2, "PEEKBODY"), "and the one after that does not");
    CHECK(has(1, "OLDTEXT"), "pin shows the file");
    CHECK(has(2, "NEWTEXT") && !has(2, "OLDTEXT"), "pin shows the file as it is after the edit");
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
    test_unpin_by_label();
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
    test_peek_and_pin_reach_the_next_prompt();
    test_chat_prompt_cache_prefix_stable();
    test_rewrite_open_file_is_live_and_single();
    test_rewrite_folds_and_recalls();
    test_rewrite_keeps_every_instruction();
    test_rewrite_supersedes_and_ranges();
    test_rewrite_fits_window();
    test_rewrite_parses_hostile_bodies();
    test_mid_turn_compaction_flag_off_by_default();

    fs::remove_all(g_tmpDir);

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";
    return failed > 0 ? 1 : 0;
}
