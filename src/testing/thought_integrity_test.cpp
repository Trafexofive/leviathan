// Thought integrity: streamed thoughts must reach the protocol log verbatim
// regardless of how the provider splits chunks. Live symptom: thoughts "slurped
// midway" (paragraph breaks / trailing spaces eaten per chunk, later thoughts
// overwriting earlier ones, adjacent thoughts fused into one).
#include <atomic>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "src/core/agent.hpp"
#include "src/core/types.hpp"
#include "src/tools/tool.hpp"

using namespace leviathan;

static int passed = 0, failed = 0;

#define CHECK(cond, msg)                                       \
    do {                                                       \
        std::cout << "  " << (msg) << "... ";                  \
        if (cond) { ++passed; std::cout << "PASS\n"; }         \
        else { ++failed; std::cout << "FAIL\n"; }              \
    } while (0)

// Delivers a scripted list of chunks, one generation per script entry.
class ChunkProvider : public ILlmProvider {
   public:
    std::vector<std::vector<std::string>> gens;
    size_t call = 0;
    std::string generate(const ChatMessages&) override { return ""; }
    void generateStream(const ChatMessages&, StreamCallback cb) override {
        abort_.store(false);
        lastStats_ = StreamStats{};
        lastStats_.anyContent = true;
        lastStats_.finishReason = "stop";
        const auto& g = gens[std::min(call, gens.size() - 1)];
        ++call;
        for (size_t i = 0; i < g.size(); ++i) cb(g[i], i + 1 == g.size());
    }
    StreamStats lastStreamStats() const override { return lastStats_; }
    void abortGeneration() override { abort_.store(true); }
    bool generationAborted() const override { return abort_.load(); }
    void setModel(const std::string& m) override { model_ = m; }
    void setTemperature(double t) override { temperature_ = t; }
    void setMaxTokens(int n) override { maxTokens_ = n; }
    void setTopP(double p) override { topP_ = p; }
    std::string getModel() const override { return model_; }
    double getTemperature() const override { return temperature_; }
    int getMaxTokens() const override { return maxTokens_; }
    std::string providerName() const override { return "chunk"; }

   private:
    std::string model_ = "c";
    double temperature_ = 1.0;
    int maxTokens_ = 4096;
    double topP_ = 1.0;
    StreamStats lastStats_{};
    std::atomic<bool> abort_{false};
};

static std::vector<std::string> thoughts(Agent& a) {
    std::vector<std::string> out;
    for (const auto& pe : a.protocolEvents())
        if (pe.kind == ProtocolEventKind::THOUGHT) out.push_back(pe.text);
    return out;
}

static std::vector<std::string> run(const std::vector<std::string>& chunks) {
    auto p = std::make_shared<ChunkProvider>();
    p->gens.push_back(chunks);
    AgentConfig cfg;
    cfg.name = "thought-integrity";
    cfg.provider = "scripted";
    cfg.model = "scripted";
    cfg.iterationCap = 3;
    cfg.runtimeMode = "normal";
    cfg.systemPromptText = "test";
    Agent agent(cfg, p);
    agent.prompt("go", "", true);
    return thoughts(agent);
}

static std::vector<std::string> split(const std::string& s, size_t n) {
    std::vector<std::string> v;
    for (size_t i = 0; i < s.size(); i += n) v.push_back(s.substr(i, n));
    return v;
}

static const char kNative = '\x01';

void test_native_reasoning_keeps_breaks() {
    auto t = run({std::string(1, kNative) + "Alpha.", std::string(1, kNative) + "\n\n",
                  std::string(1, kNative) + "Beta ", std::string(1, kNative) + "gamma",
                  "<response final=\"true\">ok</response>"});
    CHECK(t.size() == 1, "native reasoning is one thought");
    CHECK(!t.empty() && t[0] == "Alpha.\n\nBeta gamma",
          "paragraph break + inner spaces survive chunking");
}

void test_tagged_thought_every_split() {
    const std::string body = "Plan A.\n\nStep one, then step two.\n";
    const std::string whole = "<thought>" + body + "</thought><response final=\"true\">ok</response>";
    bool allOk = true;
    for (size_t n = 1; n <= 7; ++n) {
        auto t = run(split(whole, n));
        std::string want = "Plan A.\n\nStep one, then step two.";
        if (t.size() != 1 || t[0] != want) {
            allOk = false;
            std::cout << "    chunk=" << n << " got " << t.size() << " thoughts";
            if (!t.empty()) std::cout << " first=[" << t[0] << "]";
            std::cout << "\n";
        }
    }
    CHECK(allOk, "tagged thought identical at every byte split 1..7");
}

void test_two_thoughts_stay_separate() {
    const std::string whole =
        "<thought>first idea</thought><thought>second idea</thought>"
        "<response final=\"true\">ok</response>";
    auto t = run(split(whole, 3));
    CHECK(t.size() == 2, "adjacent thoughts are two rows");
    CHECK(t.size() == 2 && t[0] == "first idea" && t[1] == "second idea",
          "adjacent thoughts keep their own text");
}

void test_thought_response_thought() {
    const std::string whole =
        "<thought>alpha</thought><response>mid</response><thought>beta</thought>"
        "<response final=\"true\">ok</response>";
    auto t = run(split(whole, 5));
    CHECK(t.size() == 2 && t[0] == "alpha" && t[1] == "beta",
          "later thought does not overwrite earlier one across a response");
}

// A turn that narrates, runs a tool and then answers must log the answer after
// the tool. It used to be appended to the narration, so the chat showed the
// final answer above every tool card of the turn.
void test_answer_lands_after_the_tool() {
    auto p = std::make_shared<ChunkProvider>();
    p->gens.push_back(split("<response>Checking.</response>\n<action type=\"tool\" name=\"no_such_tool\" id=\"e1\" "
                            "mode=\"sync\">{}</action>", 9));
    p->gens.push_back(split("<response final=\"true\">THE ANSWER</response>", 9));
    AgentConfig cfg;
    cfg.name = "answer-order";
    cfg.provider = "scripted";
    cfg.model = "scripted";
    cfg.iterationCap = 4;
    cfg.runtimeMode = "normal";
    cfg.systemPromptText = "test";
    Agent agent(cfg, p);
    agent.prompt("go", "", true);
    int narration = -1, action = -1, answer = -1, i = 0;
    for (const auto& pe : agent.protocolEvents()) {
        if (pe.kind == ProtocolEventKind::RESPONSE && pe.text.find("Checking.") != std::string::npos) narration = i;
        if (pe.kind == ProtocolEventKind::ACTION && action < 0) action = i;
        if (pe.kind == ProtocolEventKind::RESPONSE && pe.text.find("THE ANSWER") != std::string::npos) answer = i;
        ++i;
    }
    CHECK(narration >= 0 && action > narration, "narration is logged before the tool");
    CHECK(answer > action, "the final answer is logged after the tool, as its own block");
}

void test_unclosed_thought_at_end() {
    auto t = run(split("<thought>never closed but real", 4));
    bool has = false;
    for (auto& s : t) if (s.find("never closed but real") != std::string::npos) has = true;
    CHECK(has, "unclosed thought at stream end is kept in full");
}

void test_thought_then_action_same_generation() {
    const std::string whole =
        "<thought>about to list</thought>"
        "<action type=\"tool\" name=\"nonexistent\" id=\"a1\">{}</action>";
    auto t = run(split(whole, 6));
    bool has = false;
    for (auto& s : t) if (s == "about to list") has = true;
    CHECK(has, "thought preceding an action survives intact");
}

void test_failed_tool_result_keeps_stderr() {
    auto p = std::make_shared<ChunkProvider>();
    p->gens.push_back({"<action type=\"tool\" name=\"boom\" id=\"b1\">{}</action>"});
    p->gens.push_back({"<response final=\"true\">ok</response>"});
    AgentConfig cfg;
    cfg.name = "stderr-card";
    cfg.provider = "scripted";
    cfg.model = "scripted";
    cfg.iterationCap = 4;
    cfg.runtimeMode = "normal";
    cfg.systemPromptText = "test";
    Agent agent(cfg, p);
    ToolDef def;
    def.name = "boom";
    def.description = "fails like exec";
    def.isNative = true;
    agent.addTool(tools::Tool(def, [](const Json::Value&) {
        Json::Value r;
        r["success"] = false;
        r["error"] = "exit code 2";
        r["exit_code"] = 2;
        r["stderr"] = "ls: cannot access '/nonexistent_zz': No such file or directory\n";
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        return Json::writeString(w, r);
    }));
    agent.prompt("go", "", true);
    std::string summary;
    for (const auto& pe : agent.protocolEvents())
        if (pe.kind == ProtocolEventKind::RESULT && pe.result.id == "b1") summary = pe.result.summary;
    CHECK(summary.find("No such file or directory") != std::string::npos,
          "failed exec-like result carries stderr into the card");
}

int main() {
    std::cout << "thought_integrity_test\n";
    test_native_reasoning_keeps_breaks();
    test_tagged_thought_every_split();
    test_two_thoughts_stay_separate();
    test_thought_response_thought();
    test_answer_lands_after_the_tool();
    test_unclosed_thought_at_end();
    test_thought_then_action_same_generation();
    test_failed_tool_result_keeps_stderr();
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
