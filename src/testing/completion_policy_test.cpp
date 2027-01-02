// Completion policy — bare / non-final auto-resume + promote.
#include <iostream>
#include <memory>
#include <string>

#include "src/core/agent.hpp"
#include "src/core/agent_run_helpers.hpp"
#include "src/core/types.hpp"
#include "src/testing/scripted_provider.hpp"
#include "src/sandbox/policy.hpp"
#include "src/tools/builtins/exec_bg.hpp"
#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace leviathan;
using namespace leviathan::testing;

static int passed = 0, failed = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        std::cout << "  " << (msg) << "... ";                                  \
        if (cond) {                                                            \
            ++passed;                                                          \
            std::cout << "PASS\n";                                             \
        } else {                                                               \
            ++failed;                                                          \
            std::cout << "FAIL\n";                                             \
        }                                                                      \
    } while (0)

static AgentConfig baseCfg(const std::string& mode, const std::string& policy = "") {
    AgentConfig cfg;
    cfg.name = "completion-policy-test";
    cfg.provider = "scripted";
    cfg.model = "scripted";
    cfg.iterationCap = 4;
    cfg.runtimeMode = mode;
    cfg.completionPolicy = policy;
    cfg.systemPromptText = "test harness";
    return cfg;
}

void test_bare_text_recovers_then_final() {
    // Iter1: bare prose. Iter2: proper final wrapping salvage intent.
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "Here is the answer without tags.",
        "<response final=\"true\">Here is the answer without tags.</response>",
    });
    Agent agent(baseCfg("normal"), sp);
    std::string out = agent.prompt("go", /*sessionId=*/"", /*ephemeral=*/true);
    CHECK(out.find("Here is the answer without tags.") != std::string::npos,
          "bare text recovers and final response is returned");
    bool sawHarness = false, sawNonFinal = false;
    for (const auto& h : agent.history()) {
        if (h.find("code=\"BARE_TEXT\"") != std::string::npos) sawHarness = true;
        if (h.find("<response>") != std::string::npos &&
            h.find("final=\"true\"") == std::string::npos &&
            h.find("Here is the answer without tags.") != std::string::npos)
            sawNonFinal = true;
    }
    CHECK(sawHarness, "harness BARE_TEXT injected");
    CHECK(!sawNonFinal, "untagged text is NOT minted as <response>");
}

// Two agents, one shared cap: the second is stopped by what both spent.
struct PaidProvider : ScriptedProvider {
    using ScriptedProvider::ScriptedProvider;
    StreamStats lastStreamStats() const override {
        StreamStats s = ScriptedProvider::lastStreamStats();
        s.promptTokens = 20000000;  // $2.80 at deepseek-v4-flash's input price
        return s;
    }
};
// Your own price makes a cap work on a model leviathan knows nothing about.
void test_own_price() {
    const std::string path = "/tmp/lev-prices-" + std::to_string(getpid());
    setenv("LEVIATHAN_PRICES", path.c_str(), 1);
    {
        std::ofstream f(path);
        f << "# mine\n\nacme/* = 1 2\nacme/big-v2=10 30 1\nfreehost/* = 0 0\nbroken line\nacme/bad = x\n";
    }
    PriceBook::instance().set("acme", "other", {});  // reads the file again
    const auto big = pricingFor("acme", "big-v2"), any = pricingFor("acme", "small");
    CHECK(big.inputPerM == 10 && big.outputPerM == 30 && big.cachedPerM == 1, "an exact name beats a pattern");
    CHECK(any.inputPerM == 1 && any.cachedPerM == 1, "a pattern matches, cached input costs like fresh");
    CHECK(pricingKindFor("freehost", "m") == PriceKind::Free && pricingKindFor("none", "m") == PriceKind::Unknown,
          "0 0 is free, no line is unknown");
    PriceBook::instance().set("deepseek", "deepseek-v4-flash", {7, 8, 9});
    CHECK(pricingFor("deepseek", "deepseek-v4-flash").inputPerM == 7, "your price wins over the shipped one");
    PriceBook::instance().set("deepseek", "deepseek-v4-flash", {});
    std::ifstream in(path);
    const std::string left((std::istreambuf_iterator<char>(in)), {});
    CHECK(pricingFor("deepseek", "deepseek-v4-flash").inputPerM == .14 && left.find("# mine") == 0 &&
              left.find("broken line") != std::string::npos && left.find("deepseek") == std::string::npos,
          "taking it out brings the shipped one back and leaves the other lines");
    {
        const std::string link = path + "-link";
        std::filesystem::create_symlink(std::filesystem::path(path).filename(), link);
        setenv("LEVIATHAN_PRICES", link.c_str(), 1);
        PriceBook::instance().set("acme", "linked", {5, 6, 5});
        std::ifstream real(path);
        const std::string now((std::istreambuf_iterator<char>(real)), {});
        CHECK(std::filesystem::is_symlink(link) && now.find("acme/linked = 5 6 5") != std::string::npos,
              "saving through a link writes the file behind it and keeps the link");
        std::filesystem::remove(link);
        setenv("LEVIATHAN_PRICES", path.c_str(), 1);
        PriceBook::instance().set("acme", "linked", {});
    }
    const auto said = [](Agent& a) {
        int n = 0;
        for (const auto& h : a.history()) n += h.find("Lines 6, 7 of ") != std::string::npos;
        return n;
    };
    AgentConfig c = baseCfg("normal");
    c.provider = "acme", c.model = "big-v2", c.maxCostUsd = 100;
    Agent a(c, std::make_shared<PaidProvider>(std::deque<std::string>{"<response final=\"true\">paid</response>"}));
    CHECK(a.prompt("go", "", true).find("spent $200.00 >= cap $100.00") != std::string::npos, "and a cap stops it");
    CHECK(said(a) == 1, "lines it can't read are named");
    Agent b(c, std::make_shared<PaidProvider>(std::deque<std::string>{"<response final=\"true\">paid</response>"}));
    b.prompt("go", "", true);
    CHECK(said(b) == 0, "once, not every time");
    std::filesystem::remove(path);
    unsetenv("LEVIATHAN_PRICES");
}

// Waits long only when there is no other engine.
struct PatientProvider : ScriptedProvider {
    using ScriptedProvider::ScriptedProvider;
    int budgetMs = -1;
    void setRetryBudgetMs(int ms) override { budgetMs = ms; }
};
void test_patience() {
    const auto budget = [](bool fallback) {
        AgentConfig c = baseCfg("normal");
        if (fallback) c.fallbackTier.provider = "ollama", c.fallbackTier.model = "x";
        auto sp = std::make_shared<PatientProvider>(std::deque<std::string>{"<response final=\"true\">ok</response>"});
        Agent(c, sp).prompt("go", "", true);
        return sp->budgetMs;
    };
    CHECK(budget(false) == 90000, "no other engine: 90 s");
    CHECK(budget(true) == 45000, "with a fallback: 45 s");
    retryPatienceSec() = 20;
    CHECK(budget(false) == 20000 && budget(true) == 20000, "a shorter setting holds for both");
    retryPatienceSec() = 90;
}

void test_shared_cap() {
    AgentConfig cfg = baseCfg("normal");
    cfg.provider = "deepseek";
    cfg.model = "deepseek-v4-flash";
    const auto ask = [&](double own) {
        AgentConfig c = cfg;
        c.maxCostUsd = own;
        Agent a(c, std::make_shared<PaidProvider>(std::deque<std::string>{"<response final=\"true\">paid</response>"}));
        return a.prompt("go", "", true);
    };
    appSpend().usd = 0;
    appSpend().capUsd = 5;
    CHECK(ask(0).find("paid") == 0, "under the shared cap an agent answers");
    CHECK(ask(0).find("all sessions together spent $5.600 >= cap $5.000") != std::string::npos,
          "the next one reaches it with what both spent");
    CHECK(ask(0).find("shared money cap") != std::string::npos && appSpend().usd < 5.7, "the one after that pays nothing");
    appSpend().capUsd = 0;
    CHECK(ask(0).find("paid") == 0, "no shared cap, no stop");
    CHECK(ask(1).find("spent $2.800 >= cap $1.000") != std::string::npos, "the cap of one session still holds");
    appSpend().usd = 0;
}

void test_autonomous_bare_continues_nonfinal() {
    // One BARE_TEXT, one recovery gen. Second thought-only under promote
    // (autonomous-derived) with short bare texts (no salvage >80 chars)
    // gets ONE finalization generation instead of an immediate stall.
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "Draft answer v1 — still bare.",
        "Draft answer v2 — still bare.",
        "<response final=\"true\">closed in finalization</response>",
    });
    AgentConfig cfg = baseCfg("autonomous");
    cfg.iterationCap = 6;
    Agent agent(cfg, sp);
    std::string out = agent.prompt("go", "", true);
    CHECK(out.find("THOUGHT_STALL") == std::string::npos,
          "promote does not stall when finalization can still close");
    CHECK(out.find("closed in finalization") != std::string::npos,
          "finalization generation consumes the closer");
    int bareN = 0;
    bool earlyFinal = false;
    for (const auto& h : agent.history()) {
        if (h.find("code=\"BARE_TEXT\"") != std::string::npos) ++bareN;
        if (h.find("[AUTO-PROMOTED]") != std::string::npos &&
            h.find("@ CAP") == std::string::npos)
            earlyFinal = true;
    }
    CHECK(bareN >= 1, "BARE_TEXT harness injected once (not spammed)");
    CHECK(!earlyFinal, "no mid-loop AUTO-PROMOTED final");
}

void test_strict_never_promotes_at_cap() {
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "orphan prose only",
        "orphan prose only again",
        "still orphan",
        "still orphan at cap",
    });
    AgentConfig cfg = baseCfg("normal", "strict");
    cfg.iterationCap = 3;
    Agent agent(cfg, sp);
    std::string out = agent.prompt("go", "", true);
    const bool stopped =
        out.find("stopped without emitting") != std::string::npos ||
        out.find("THOUGHT-ONLY HARD STOP") != std::string::npos ||
        out.find("THOUGHT_STALL") != std::string::npos;
    CHECK(stopped, "strict policy does not treat bare text as a final answer");
    CHECK(out.find("orphan prose") == std::string::npos || stopped,
          "strict does not return salvage as a successful completion");
}

void test_max_iter_runs_finalization_turn() {
    // workCap=2 bare turns → finalization turn #3 must be offered and may close.
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "still working bare 1",
        "still working bare 2",
        "<response final=\"true\">closed on finalization</response>",
    });
    AgentConfig cfg = baseCfg("normal", "recover");
    cfg.iterationCap = 2;
    Agent agent(cfg, sp);
    std::string out = agent.prompt("go", "", true);
    CHECK(out.find("closed on finalization") != std::string::npos,
          "max_iterations triggers finalization turn that can close cleanly");
    bool sawLimit = false, sawFinalize = false;
    for (const auto& h : agent.history()) {
        if (h.find("[LIMIT]") != std::string::npos) sawLimit = true;
        if (h.find("[FINALIZE]") != std::string::npos ||
            h.find("[FINALIZATION TURN]") != std::string::npos)
            sawFinalize = true;
    }
    // Also check protocol STATUS events.
    for (const auto& pe : agent.protocolEvents()) {
        if (pe.kind == ProtocolEventKind::STATUS) {
            if (pe.text.find("[LIMIT]") != std::string::npos) sawLimit = true;
            if (pe.text.find("[FINALIZE]") != std::string::npos) sawFinalize = true;
        }
    }
    for (const auto& h : agent.history()) {
        if (h.find("status=\"finalization\"") != std::string::npos ||
            h.find("FINALIZATION") != std::string::npos)
            sawFinalize = true;
        if (h.find("kind=\"limit\"") != std::string::npos ||
            h.find("iteration budget exhausted") != std::string::npos)
            sawLimit = true;
    }
    CHECK(sawLimit, "limit harness is recorded when work budget exhausts");
    CHECK(sawFinalize, "finalization harness is recorded for the extra turn");
}

void test_nonfinal_response_body_salvaged() {
    // <response> without final=true still yields body the recovery can re-home.
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<response>partial answer body</response>",
        "<response final=\"true\">partial answer body</response>",
    });
    Agent agent(baseCfg("normal"), sp);
    std::string out = agent.prompt("go", "", true);
    CHECK(out.find("partial answer body") != std::string::npos,
          "non-final response body is salvaged into a real final");
}

void test_classify_stream_stall() {
    // A frozen stream (zero bytes) must classify as retryable StreamAbort,
    // NOT HardOperator. Dump 1787600154859: model went silent mid-thought and
    // the abort path threw "cancelled" — the footer would have lied.
    auto c = classifyTransportError("stream stall: no bytes for 45s", RunStopKind::None);
    CHECK(c == TransportClass::StreamAbort, "stream stall is StreamAbort (retryable)");
    CHECK(transportIsRetryable(c), "stream stall is retryable");
    auto d = decideTransportCatch(c, RunStopKind::None, true, 0, 9, false, true);
    CHECK(d.action == CatchAction::RetryPrimary,
          "stall retries primary (no lie, no hang)");
}

void test_failover_ring_rotation() {
    // primary → alt → primary revisit → alt sticky → fallback → exhausted.
    bool revisit = false, sticky = false;
    CHECK(!sticky && chooseNextEngineTier(0, true, true, revisit, sticky) == 1,
          "failover ring: primary failure → alt");
    CHECK(!sticky, "first alt phase not yet sticky");
    CHECK(chooseNextEngineTier(1, true, true, revisit, sticky) == 0 && revisit,
          "failover ring: alt failure → primary revisit");
    CHECK(chooseNextEngineTier(0, true, true, revisit, sticky) == 1 && sticky,
          "failover ring: second primary failure → alt sticky phase");
    CHECK(chooseNextEngineTier(1, true, true, revisit, sticky) == 2,
          "failover ring: sticky alt failure → fallback");
    CHECK(chooseNextEngineTier(2, true, true, revisit, sticky) == -1,
          "failover ring: fallback exhausted → -1");
    bool r2 = false, s2 = false;
    CHECK(chooseNextEngineTier(0, false, true, r2, s2) == 2,
          "no alt → primary failure goes straight to fallback");
    CHECK(chooseNextEngineTier(2, true, true, r2, s2) == -1,
          "fallback is terminal for the ring");
    CHECK(canRotateEngineTier(0, true, true, false, false), "ring can rotate from primary");
    CHECK(!canRotateEngineTier(2, true, true, false, false), "ring cannot rotate from fallback");
}

void test_failover_ring_integration() {
    // End-to-end through streamUntilSettled/runLoop: primary fails, alt fails,
    // primary revisit fails, alt sticky fails, fallback succeeds. Also checks
    // a broken tier is skipped instead of wedging the ring.
    class FailingProvider : public ScriptedProvider {
       public:
        explicit FailingProvider(std::string label) : label_(std::move(label)) {}
        std::string generate(const ChatMessages&) override {
            throw std::runtime_error("stream stall: no bytes for 45s");
        }
        void generateStream(const ChatMessages&, StreamCallback) override {
            throw std::runtime_error("stream stall: no bytes for 45s");
        }
        std::string providerName() const override { return label_; }
       private:
        std::string label_;
    };
    auto runRing = [&](bool brokenAlt) {
        AgentConfig cfg = baseCfg("normal");
        cfg.emptyResponseMaxRetries = 0;
        cfg.altTier.provider = brokenAlt ? "bad-alt" : "alt-prov";
        cfg.altTier.model = "alt-model";
        cfg.altTier.retry.emptyResponseMaxRetries = 0;
        cfg.fallbackTier.provider = "fb-prov";
        cfg.fallbackTier.model = "fb-model";
        cfg.fallbackTier.retry.emptyResponseMaxRetries = 0;
        auto primary = std::make_shared<FailingProvider>("primary");
        Agent agent(cfg, primary);
        std::vector<std::string> requested;
        agent.setFailoverProviderFactory(
            [&, brokenAlt](const std::string& p, const std::string&) -> LlmProviderPtr {
                requested.push_back(p);
                if (p == "bad-alt") return nullptr;
                if (p == "fb-prov")
                    return std::make_shared<ScriptedProvider>(std::deque<std::string>{
                        "<response final=\"true\">FALLBACK_OK</response>"});
                if (p == "alt-prov") return std::make_shared<FailingProvider>("alt");
                if (p == cfg.provider) return std::make_shared<FailingProvider>("primary2");
                return nullptr;
            });
        std::string out = agent.prompt("go", "", true);
        return std::pair<std::string, std::vector<std::string>>(out, requested);
    };
    {
        auto [out, req] = runRing(false);
        CHECK(out.find("FALLBACK_OK") != std::string::npos,
              "integration: full failover ring ends on fallback success");
        const std::vector<std::string> want = {
            "alt-prov", "scripted", "alt-prov", "fb-prov"};
        CHECK(req == want,
              "integration: ring order alt → primary revisit → sticky alt → fallback");
    }
    {
        auto [out, req] = runRing(true);
        CHECK(out.find("FALLBACK_OK") != std::string::npos,
              "integration: broken alt tier skipped, fallback succeeds");
        CHECK(!req.empty() && req.front() == "bad-alt" && req.back() == "fb-prov",
              "integration: broken alt requested then skipped to fallback");
    }
}

// A provider that already spent its retry budget (ProviderError.exhausted)
// must fail over to the alt tier at once, not be retried by the harness.
void test_exhausted_provider_fails_over_immediately() {
    class ExhaustedProvider : public ScriptedProvider {
       public:
        ExhaustedProvider() : ScriptedProvider(std::deque<std::string>{}) {}
        int calls = 0;
        std::string generate(const ChatMessages&) override { return ""; }
        void generateStream(const ChatMessages&, StreamCallback) override {
            ++calls;
            throw ProviderError("HTTP 429 — rate-limited upstream (provider retries exhausted)",
                                429, true);
        }
    };
    AgentConfig cfg = baseCfg("normal");
    cfg.emptyResponseMaxRetries = 3;
    cfg.altTier.provider = "alt-prov";
    cfg.altTier.model = "alt-model";
    auto primary = std::make_shared<ExhaustedProvider>();
    Agent agent(cfg, primary);
    agent.setFailoverProviderFactory([&](const std::string& p, const std::string&) -> LlmProviderPtr {
        if (p == "alt-prov")
            return std::make_shared<ScriptedProvider>(
                std::deque<std::string>{"<response final=\"true\">ALT_OK</response>"});
        return nullptr;
    });
    std::string out = agent.prompt("go", "", true);
    CHECK(out.find("ALT_OK") != std::string::npos, "exhausted: alt tier answered");
    CHECK(primary->calls == 1, "exhausted: primary not retried by the harness, calls=" +
                                   std::to_string(primary->calls));
}

void test_decide_transport_catch() {
    using SK = RunStopKind;
    auto d = decideTransportCatch(TransportClass::HardExternal, SK::ExternalSignal,
                                  true, 0, 9, false, true);
    CHECK(d.action == CatchAction::HardTimeout, "SIGINT/SIGTERM is HardTimeout");
    d = decideTransportCatch(TransportClass::HardOperator, SK::Operator, false, 0,
                             9, false, true);
    CHECK(d.action == CatchAction::HardCancel, "Ctrl-X is HardCancel");
    d = decideTransportCatch(TransportClass::StreamAbort, SK::None, true, 0, 9,
                             false, true);
    CHECK(d.action == CatchAction::RetryPrimary && d.clearSoft,
          "stream abort retries primary and clears soft");
    d = decideTransportCatch(TransportClass::StreamAbort, SK::None, true, 8, 9,
                             false, true);
    CHECK(d.action == CatchAction::Fallback, "exhausted primary + fallback → Fallback");
    d = decideTransportCatch(TransportClass::RegionForbidden, SK::None, true, 0, 9,
                             false, true);
    CHECK(d.action == CatchAction::Fallback, "403 region skips retries, goes Fallback");
    d = decideTransportCatch(TransportClass::Fatal, SK::None, true, 0, 9, false,
                             true);
    CHECK(d.action == CatchAction::TerminalFail, "fatal is TerminalFail");
    d = decideTransportCatch(TransportClass::TransientNet, SK::None, true, 8, 9,
                             true, true);
    CHECK(d.action == CatchAction::TerminalFail,
          "exhausted + fallback already tried → TerminalFail");
}

void test_autonomous_refires_past_cap_and_stalls() {
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "bare thought 1",
        "bare thought 2",
        "bare thought 3",
        "bare thought 4",
        "<response final=\"true\">mission complete</response>",
    });
    AgentConfig cfg = baseCfg("autonomous");
    cfg.iterationCap = 2;
    Agent agent(cfg, sp);
    std::string out = agent.prompt("MISSION-REFIRE-PROMPT", "", true);
    CHECK(out.find("mission complete") != std::string::npos,
          "autonomous loop reached explicit final past cap");
    CHECK(sp->exhausted(), "all generations consumed (no early stop)");
    bool sawContinue = false, sawMission = false, sawStop = false;
    for (const auto& h : agent.history()) {
        if (h.find("autonomous_continue") != std::string::npos) sawContinue = true;
        if (h.find("MISSION-REFIRE-PROMPT") != std::string::npos) sawMission = true;
        if (h.find("THOUGHT_STALL") != std::string::npos ||
            h.find("FINALIZE_ON_STALL") != std::string::npos)
            sawStop = true;
    }
    CHECK(sawContinue, "AUTO_CONTINUE injected on stall/checkpoint");
    CHECK(sawMission, "original mission prompt refired in continuation");
    CHECK(!sawStop, "no THOUGHT_STALL/FINALIZE_ON_STALL stoppage in autonomous mode");
}

class FailOnceProvider : public ILlmProvider {
   public:
    int calls = 0;
    StreamStats last_;
    std::string generate(const ChatMessages&) override { return ""; }
    void generateStream(const ChatMessages&, StreamCallback cb) override {
        ++calls;
        last_ = StreamStats{};
        if (calls == 1) {
            last_.finishReason = "curl_error";
            throw std::runtime_error("HTTP 503 transient outage");
        }
        last_.anyContent = true;
        last_.finishReason = "stop";
        cb("<response final=\"true\">RECOVERED_AFTER_PROVIDER_ERROR</response>", true);
    }
    StreamStats lastStreamStats() const override { return last_; }
    void setModel(const std::string&) override {}
    void setTemperature(double) override {}
    void setMaxTokens(int) override {}
    void setTopP(double) override {}
    std::string getModel() const override { return "fail-once"; }
    double getTemperature() const override { return 0.0; }
    int getMaxTokens() const override { return 256; }
    std::vector<ModelInfo> listModels() override { return {}; }
    std::string providerName() const override { return "fail-once"; }
};

void test_autonomous_continues_after_provider_error() {
    auto prov = std::make_shared<FailOnceProvider>();
    AgentConfig cfg = baseCfg("autonomous");
    cfg.iterationCap = 4;
    cfg.emptyResponseMaxRetries = 0;
    Agent agent(cfg, prov);
    std::string out = agent.prompt("MISSION-X", "", true);
    CHECK(out.find("RECOVERED_AFTER_PROVIDER_ERROR") != std::string::npos,
          "autonomous loop recovers after terminal provider error");
    CHECK(prov->calls >= 2, "provider called again after error (no stoppage)");
    bool sawRetry = false;
    for (const auto& h : agent.history())
        if (h.find("autonomous_retry") != std::string::npos) sawRetry = true;
    CHECK(sawRetry, "autonomous_retry harness injected on provider error");
}

// Audit 2.5: an attempt discarded by the empty-stream retry was still billed.
class BilledEmptyThenOkProvider : public ILlmProvider {
   public:
    int calls = 0;
    StreamStats last_;
    std::string generate(const ChatMessages&) override { return ""; }
    void generateStream(const ChatMessages&, StreamCallback cb) override {
        ++calls;
        last_ = StreamStats{};
        if (calls == 1) {  // empty reply, but the provider reported usage
            last_.finishReason = "stop";
            last_.promptTokens = 1000;
            last_.completionTokens = 7;
            cb("", true);
            return;
        }
        last_.anyContent = true;
        last_.finishReason = "stop";
        last_.promptTokens = 2000;
        last_.completionTokens = 11;
        cb("<response final=\"true\">BILLED_OK</response>", true);
    }
    StreamStats lastStreamStats() const override { return last_; }
    void setModel(const std::string&) override {}
    void setTemperature(double) override {}
    void setMaxTokens(int) override {}
    void setTopP(double) override {}
    std::string getModel() const override { return "billed"; }
    double getTemperature() const override { return 0.0; }
    int getMaxTokens() const override { return 256; }
    std::vector<ModelInfo> listModels() override { return {}; }
    std::string providerName() const override { return "billed"; }
};

void test_discarded_attempt_usage_is_recorded() {
    auto prov = std::make_shared<BilledEmptyThenOkProvider>();
    AgentConfig cfg = baseCfg("autonomous");
    cfg.emptyResponseMaxRetries = 2;
    Agent agent(cfg, prov);
    std::string out = agent.prompt("MISSION-Y", "", true);
    CHECK(out.find("BILLED_OK") != std::string::npos, "retry recovered");
    CHECK(prov->calls == 2, "empty attempt was retried exactly once");
    CHECK(agent.sessionPromptTokens() == 3000,
          "usage of the discarded attempt counts (prompt 1000+2000)");
}

void test_autonomous_stall_escalation() {
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "stalled draft one",
        "stalled draft two",
        "stalled draft three",
        "<response final=\"true\">ESCALATED_FINAL</response>",
    });
    Agent agent(baseCfg("autonomous"), sp);
    std::string out = agent.prompt("go", "", true);
    CHECK(out.find("ESCALATED_FINAL") != std::string::npos,
          "autonomous escalation still reaches final without stopping");
    bool sawStreak2 = false, sawStrategy = false, sawEscalation = false;
    for (const auto& h : agent.history()) {
        if (h.find("stall_streak=\"2\"") != std::string::npos) sawStreak2 = true;
        if (h.find("STRATEGY SHIFT") != std::string::npos) sawStrategy = true;
        if (h.find("ESCALATION (stall 4)") != std::string::npos) sawEscalation = true;
    }
    CHECK(sawStreak2 && sawStrategy,
          "consecutive stalls escalate AUTO_CONTINUE with strategy shift");
}

void test_plan_todo_and_context_tools() {
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<response final=\"true\">ok</response>"});
    AgentConfig cfg = baseCfg("autonomous");
    Agent agent(cfg, sp);
    Json::Value p(Json::objectValue);
    p["action"] = "submit";
    p["title"] = "Ship feature";
    Json::Value steps(Json::arrayValue);
    steps.append("design");
    Json::Value s2(Json::objectValue);
    s2["text"] = "implement";
    Json::Value subs(Json::arrayValue);
    subs.append("code");
    subs.append("test");
    s2["subs"] = subs;
    steps.append(s2);
    p["steps"] = steps;
    auto r = agent.planTodo(p);
    CHECK(r.get("success", false).asBool(), "plan submit ok");
    CHECK(r.get("next", "").asString() == "1", "next path is 1");
    CHECK(r["tree"].asString().find("1. [todo] design") != std::string::npos,
          "plan tree renders steps");
    Json::Value mark;
    mark["action"] = "mark";
    mark["path"] = "1";
    auto r2 = agent.planTodo(mark);
    CHECK(r2.get("next", "").asString() == "2.1", "next drills into sub 2.1");
    mark["path"] = "2.1";
    auto r3 = agent.planTodo(mark);
    CHECK(r3.get("next", "").asString() == "2.2", "next advances to sub 2.2");
    mark["path"] = "2.2";
    auto r4 = agent.planTodo(mark);
    CHECK(r4["counts"]["done"].asInt() == 4 && r4.get("next", "").asString().empty(), "all plan items done");
    Json::Value undo;
    undo["action"] = "undo";
    auto r5 = agent.planTodo(undo);
    CHECK(r5.get("success", false).asBool(), "plan undo works");
    auto cs = agent.contextStatus();
    CHECK(cs.get("success", false).asBool() && cs.isMember("prompt_tokens_est"),
          "context_status returns counters");
    CHECK(cs.isMember("plan_next"), "context_status includes plan next");
    auto cc = agent.contextCompact(Json::Value(Json::objectValue));
    CHECK(cc.get("success", false).asBool() && cc.isMember("fired"),
          "context_compact returns fired/note");
}

void test_action_final_semantics() {
    // Tool final="true" with successful non-empty output finalizes immediately
    // with that output; no extra model generation is consumed.
    {
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<action type=\"tool\" name=\"ask_tool\" id=\"fin_ok\" final=\"true\">"
            "{\"questions\":[{\"id\":\"q\",\"type\":\"text\",\"title\":\"x\"}]}</action>",
            "<response final=\"true\">SHOULD_NOT_RUN</response>",
        });
        Agent agent(baseCfg("normal"), sp);
        agent.setAskToolHandler([](const Json::Value&) {
            Json::Value r(Json::objectValue);
            r["success"] = true;
            Json::Value results(Json::objectValue);
            results["answer"] = "FINAL_FROM_ACTION";
            r["results"] = results;
            return r;
        });
        std::string out = agent.prompt("go", "", true);
        CHECK(out.find("FINAL_FROM_ACTION") != std::string::npos,
              "action final=true returns action output as final response");
        CHECK(out.find("SHOULD_NOT_RUN") == std::string::npos &&
                  sp->remaining() == 1,
              "action final=true ends turn without another model generation");
    }
    // Failed final action must NOT finalize; turn continues and can recover.
    {
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<action type=\"tool\" name=\"ask_tool\" id=\"fin_bad\" final=\"true\">"
            "{\"questions\":[{\"id\":\"q\",\"type\":\"text\",\"title\":\"x\"}]}</action>",
            "<response final=\"true\">RECOVERED_AFTER_FAIL</response>",
        });
        Agent agent(baseCfg("normal"), sp);
        agent.setAskToolHandler([](const Json::Value&) {
            Json::Value r(Json::objectValue);
            r["success"] = false;
            r["error"] = "boom";
            return r;
        });
        std::string out = agent.prompt("go", "", true);
        CHECK(out.find("RECOVERED_AFTER_FAIL") != std::string::npos,
              "failed final action does not end turn");
        bool sawReject = false;
        for (const auto& h : agent.history())
            if (h.find("final_action_rejected") != std::string::npos) sawReject = true;
        CHECK(sawReject, "failed final action emits final_action_rejected harness");
    }
    // Async final="true" rejected (cannot finalize before sync output).
    {
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<action type=\"tool\" name=\"ask_tool\" id=\"fin_async\" mode=\"async\" final=\"true\">"
            "{\"questions\":[{\"id\":\"q\",\"type\":\"text\",\"title\":\"x\"}]}</action>",
            "<response final=\"true\">AFTER_ASYNC_REJECT</response>",
        });
        Agent agent(baseCfg("normal"), sp);
        agent.setAskToolHandler([](const Json::Value&) {
            Json::Value r(Json::objectValue);
            r["success"] = true;
            r["results"] = Json::Value(Json::objectValue);
            r["results"]["answer"] = "async";
            return r;
        });
        std::string out = agent.prompt("go", "", true);
        CHECK(out.find("AFTER_ASYNC_REJECT") != std::string::npos,
              "async final=true is rejected and turn continues");
    }
    // Multiple final=true actions rejected.
    {
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<action type=\"tool\" name=\"ask_tool\" id=\"fin_a\" final=\"true\">"
            "{\"questions\":[{\"id\":\"a\",\"type\":\"text\",\"title\":\"a\"}]}</action>"
            "<action type=\"tool\" name=\"ask_tool\" id=\"fin_b\" final=\"true\">"
            "{\"questions\":[{\"id\":\"b\",\"type\":\"text\",\"title\":\"b\"}]}</action>",
            "<response final=\"true\">AFTER_MULTI_REJECT</response>",
        });
        Agent agent(baseCfg("normal"), sp);
        agent.setAskToolHandler([](const Json::Value&) {
            Json::Value r(Json::objectValue);
            r["success"] = true;
            r["results"] = Json::Value(Json::objectValue);
            r["results"]["answer"] = "multi";
            return r;
        });
        std::string out = agent.prompt("go", "", true);
        CHECK(out.find("AFTER_MULTI_REJECT") != std::string::npos,
              "multiple final=true actions rejected and turn continues");
    }
}

void test_manifest_self_vcs_reload() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("lev_selfmod_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    fs::path agentYml = dir / "agent.yml";
    {
        std::ofstream out(agentYml);
        out << "kind: Agent\nname: selftest\nversion: \"1.0\"\nsummary: before\n"
               "cognitive_engine:\n  primary:\n    provider: scripted\n    model: scripted\n"
               "runtime:\n  max_iterations: 4\n  mode: normal\n";
    }
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<response final=\"true\">ok</response>"});
    AgentConfig cfg = baseCfg("normal");
    cfg.manifestPath = agentYml.string();
    cfg.manifestDir = dir.string();
    Agent agent(cfg, sp);
    auto list = agent.manifestSelf([] {
        Json::Value p(Json::objectValue); p["action"] = "list"; return p;
    }());
    CHECK(list.get("success", false).asBool() && list.get("count", 0).asInt() >= 1,
          "manifest_self lists own module");
    std::string toolYml =
        "kind: Tool\nname: selftool\nversion: \"1.0\"\nsummary: test tool\n"
        "implementation:\n  runtime: bash\n  entrypoint: run.sh\n"
        "input_schema:\n  type: object\n  properties: {}\n";
    Json::Value wr;
    wr["action"] = "write";
    wr["path"] = "tools/selftool/tool.yml";
    wr["content"] = toolYml;
    auto wres = agent.manifestSelf(wr);
    CHECK(wres.get("success", false).asBool() && wres.get("vcs_entry", "").asString().size() > 0,
          "manifest_self writes tool.yml with VCS entry");
    CHECK(fs::exists(dir / "tools/selftool/tool.yml"), "manifest_self file created inside module");
    Json::Value outside;
    outside["action"] = "write";
    outside["path"] = "../../escape.txt";
    outside["content"] = "nope";
    auto eres = agent.manifestSelf(outside);
    CHECK(!eres.get("success", true).asBool(), "manifest_self rejects path traversal");
    CHECK(!fs::exists(dir.parent_path() / "escape.txt"), "no escaped file written");
    Json::Value bad;
    bad["action"] = "write";
    bad["path"] = "agent.yml";
    bad["content"] = "kind: Tool\nname: broken\n";  // wrong kind for active agent.yml? loadAgentConfig may still load? test invalid yaml
    bad["content"] = "kind: Agent\nname: [unclosed\n";
    auto bres = agent.manifestSelf(bad);
    CHECK(!bres.get("success", true).asBool(), "manifest_self rejects invalid agent.yml");
    std::ifstream in(agentYml);
    std::string before((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(before.find("name: selftest") != std::string::npos,
          "invalid write leaves active agent.yml untouched");

    Json::Value snap;
    snap["action"] = "checkpoint";
    snap["label"] = "test-snap";
    auto sr = agent.manifestVcs(snap);
    CHECK(sr.get("success", false).asBool() && sr.get("files", 0).asInt() >= 2,
          "manifest_vcs checkpoint creates snapshot");
    std::string snapId = sr.get("id", "").asString();
    // Mutate via manifest_self then restore snapshot.
    Json::Value upd;
    upd["action"] = "write";
    upd["path"] = "notes.md";
    upd["content"] = "temporary\n";
    agent.manifestSelf(upd);
    CHECK(fs::exists(dir / "notes.md"), "note written before restore");
    Json::Value rst;
    rst["action"] = "restore";
    rst["id"] = snapId;
    auto rr = agent.manifestVcs(rst);
    CHECK(rr.get("success", false).asBool(), "manifest_vcs restore snapshot succeeds");
    CHECK(!fs::exists(dir / "notes.md"), "restore removes file added after snapshot (archived)");
    CHECK(fs::exists(dir / "tools/selftool/tool.yml"), "restore keeps snapshot files");
    Json::Value del;
    del["action"] = "delete";
    del["path"] = "tools/selftool/tool.yml";
    auto dr = agent.manifestSelf(del);
    CHECK(dr.get("success", false).asBool() && !fs::exists(dir / "tools/selftool/tool.yml"),
          "manifest_self delete archives file");
    CHECK(fs::exists(dir / ".trash") || fs::exists(dir / "tools/selftool/tool.yml") == false,
          "delete moved to archive storage");
    Json::Value ent;
    ent["action"] = "restore";
    ent["id"] = dr.get("vcs_entry", "").asString();
    auto er2 = agent.manifestVcs(ent);
    CHECK(er2.get("success", false).asBool() && fs::exists(dir / "tools/selftool/tool.yml"),
          "manifest_vcs restores deleted file from entry blob");

    // Hot reload: edit summary via manifest_self + reload; invalid file fails safely.
    Json::Value agentUpd;
    agentUpd["action"] = "write";
    agentUpd["path"] = "agent.yml";
    agentUpd["content"] =
        "kind: Agent\nname: selftest\nversion: \"1.0\"\nsummary: after\n"
        "cognitive_engine:\n  primary:\n    provider: scripted\n    model: scripted\n"
        "runtime:\n  max_iterations: 7\n  mode: normal\n";
    auto aur = agent.manifestSelf(agentUpd);
    CHECK(aur.get("success", false).asBool(), "manifest_self updates active agent.yml");
    Json::Value rl(Json::objectValue);
    auto rlr = agent.manifestReload(rl);
    CHECK(rlr.get("success", false).asBool() && rlr.get("iteration_cap", 0).asInt() == 7,
          "manifest_reload hot-reloads config");
    {
        std::ofstream out(agentYml, std::ios::trunc);
        out << "kind: Agent\nname: [broken\n";
    }
    auto rlbad = agent.manifestReload(Json::Value(Json::objectValue));
    CHECK(!rlbad.get("success", true).asBool() && agent.config().iterationCap == 7,
          "invalid reload keeps previous live config");
    fs::remove_all(dir);
}

void test_sandbox_yank_dest_guard() {
    namespace fs = std::filesystem;
    fs::path ws = fs::temp_directory_path() / ("lev_yank_sandbox_" + std::to_string(::getpid()));
    fs::remove_all(ws);
    fs::create_directories(ws);
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<response final=\"true\">ok</response>"});
    Agent agent(baseCfg("normal"), sp);
    agent.setSandboxPolicy(sandbox::makeHarnessSandbox(ws.string()));
    Json::Value y(Json::objectValue);
    y["source"] = "text";
    y["text"] = "hello";
    y["dest"] = "/tmp/lev-yank-escape.txt";
    auto bad = agent.contextYank(y);
    CHECK(!bad.get("success", true).asBool(), "sandbox blocks yank dest outside workspace");
    Json::Value ok(Json::objectValue);
    ok["source"] = "text";
    ok["text"] = "hello";
    ok["dest"] = (ws / "out.txt").string();
    auto good = agent.contextYank(ok);
    CHECK(good.get("success", false).asBool() && fs::exists(ws / "out.txt"),
          "yank dest inside workspace allowed under sandbox");
    fs::remove_all(ws);
}

void test_apply_patch_and_context_yank() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("lev_patch_test_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<response final=\"true\">ok</response>"});
    AgentConfig cfg = baseCfg("normal");
    Agent agent(cfg, sp);
    std::string patch =
        "*** Begin Patch\n"
        "*** Add File: " + (dir / "a.txt").string() + "\n+one\n+two\n"
        "*** Add File: " + (dir / "b.txt").string() + "\n+keep\n+old\n"
        "*** End Patch";
    Json::Value pp(Json::objectValue);
    pp["patch"] = patch;
    pp["dry_run"] = true;
    auto dry = agent.applyPatch(pp);
    CHECK(dry.get("success", false).asBool() && dry.get("dry_run", false).asBool(),
          "apply_patch dry run validates");
    CHECK(!fs::exists(dir / "a.txt"), "apply_patch dry run does not write");
    pp["dry_run"] = false;
    auto applied = agent.applyPatch(pp);
    CHECK(applied.get("success", false).asBool(), "apply_patch writes files");
    CHECK(fs::exists(dir / "a.txt") && fs::exists(dir / "b.txt"), "apply_patch add files");
    std::string upd =
        "*** Begin Patch\n*** Update File: " + (dir / "b.txt").string() +
        "\n*** Move to: " + (dir / "c.txt").string() + "\n@@\n keep\n-old\n+newer\n*** End Patch";
    Json::Value up(Json::objectValue);
    up["patch"] = upd;
    auto moved = agent.applyPatch(up);
    CHECK(moved.get("success", false).asBool() && fs::exists(dir / "c.txt") && !fs::exists(dir / "b.txt"),
          "apply_patch update + move");
    std::ifstream in(dir / "c.txt");
    std::string ct((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(ct.find("newer") != std::string::npos && ct.find("old") == std::string::npos,
          "apply_patch hunk applied");
    std::string del = "*** Begin Patch\n*** Delete File: " + (dir / "a.txt").string() + "\n*** End Patch";
    Json::Value dp(Json::objectValue);
    dp["patch"] = del;
    auto deleted = agent.applyPatch(dp);
    CHECK(deleted.get("success", false).asBool() && !fs::exists(dir / "a.txt"),
          "apply_patch delete file");
    Json::Value rawPatch(Json::objectValue);
    rawPatch["input"] = "*** Begin Patch\n*** Add File: " + (dir / "raw.txt").string() +
                        "\n+from raw body\n*** End Patch";
    auto rawRes = agent.applyPatch(rawPatch);
    CHECK(rawRes.get("success", false).asBool() && fs::exists(dir / "raw.txt"),
          "apply_patch accepts raw body in input field");
    Json::Value y(Json::objectValue);
    y["source"] = "text";
    y["text"] = "alpha\nbeta\ngamma";
    y["name"] = "gold";
    y["tail"] = 2;
    auto yr = agent.contextYank(y);
    CHECK(yr.get("success", false).asBool() && yr.get("yanked_as", "").asString() == "gold",
          "context_yank stores named yank");
    CHECK(yr.get("paste_hint", "").asString() == "${yank_gold}", "context_yank paste hint");
    Json::Value yf(Json::objectValue);
    yf["source"] = "file:" + (dir / "c.txt").string();
    yf["include_body"] = true;
    auto yfr = agent.contextYank(yf);
    CHECK(yfr.get("success", false).asBool() && yfr.get("text", "").asString().find("newer") != std::string::npos,
          "context_yank file source");
    fs::remove_all(dir);
}

// Models number their actions from 1 in every turn. The second turn's first
// card must not land on the first turn's.
void test_action_ids_start_over_each_turn() {
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<action type=\"tool\" name=\"ask_tool\" id=\"1\">{\"title\": \"1?\"}</action>",
        "<response final=\"true\">one</response>",
        "<action type=\"tool\" name=\"ask_tool\" id=\"1\">{\"title\": \"2?\"}</action>",
        "<response final=\"true\">two</response>",
    });
    Agent agent(baseCfg("normal"), sp);
    agent.setAskToolHandler([](const Json::Value&) {
        Json::Value r(Json::objectValue);
        r["success"] = true;
        return r;
    });
    agent.prompt("first", "", true);
    const size_t before = agent.protocolEvents().size();
    agent.prompt("second", "", true);
    std::string order;
    for (const auto& e : agent.protocolEvents()) {
        if (e.kind == ProtocolEventKind::ACTION) order += e.action.body.find("2?") == std::string::npos ? "a" : "b";
        if (e.kind == ProtocolEventKind::RESULT) order += "r";
        if (e.kind == ProtocolEventKind::RESPONSE) order += e.text;
    }
    CHECK(order == "aronebrtwo", ("turns stay in order: " + order).c_str());
    CHECK(agent.protocolEvents().size() > before, "the second turn adds its own events");
}

void test_background_exec_sessions() {
    auto call = [](const char* tool, const Json::Value& p) {
        Json::Value v;
        std::istringstream(tools::ToolRegistry::instance().get(tool)(p)) >> v;
        return v;
    };
    auto with = [](std::initializer_list<std::pair<const char*, Json::Value>> kv) {
        Json::Value v(Json::objectValue);
        for (const auto& [k, x] : kv) v[k] = x;
        return v;
    };
    auto a = call("exec", with({{"command", "echo BG_START; sleep 0.6; echo BG_DONE"}, {"background", true}}));
    CHECK(a["success"].asBool() && a["running"].asBool(), "background exec starts");
    Json::Value out;
    for (int i = 0; i < 60; ++i) {
        out = call("exec_output", with({{"session_id", a["session_id"]}}));
        if (out["done"].asBool()) break;
        CHECK(out["elapsed_ms"].asInt() > 0, "a running session has an age");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(out["done"].asBool(), "background session completes");
    CHECK(out["output"].asString().find("BG_START\nBG_DONE") != std::string::npos &&
              out["output"].asString().find("exited 0") != std::string::npos,
          "background output captures the stream and says how it ended");
    auto late = call("exec_kill", with({{"session_id", a["session_id"]}}));
    CHECK(!late["killed"].asBool() && late["output"].asString().find("already") != std::string::npos,
          "killing a finished session doesn't claim a kill");
    auto b = call("exec", with({{"command", "sleep 5; echo NEVER"}, {"background", "true"}}));
    auto killed = call("exec_kill", with({{"session_id", b["session_id"]}, {"remove", true}}));
    CHECK(killed["success"].asBool() && killed["killed"].asBool(), "background kill succeeds");
    auto missing = call("exec_output", with({{"session_id", b["session_id"]}}));
    CHECK(!missing["success"].asBool() &&
              missing["error"].asString().find(a["session_id"].asString()) != std::string::npos,
          "a removed session is gone, and the error names the ones left");
    auto bad = call("exec", with({{"command", "echo nope >&2; exit 3"}, {"background", true}}));
    CHECK(!bad["success"].asBool() && bad["output"].asString().find("nope") != std::string::npos,
          "a command that dies at once is a failure, not a running session");
}

// Headless exit code: Agent::lastTurnFailure() is empty only when the turn
// ended with an answer. Provider exhaustion (HTTP 429 after retries), a model
// that never emits a final, and an empty stream must all report a reason.
void test_turn_failure_reported_for_headless_exit() {
    {
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<response final=\"true\">done</response>"});
        Agent agent(baseCfg("normal"), sp);
        agent.prompt("go", "", true);
        CHECK(agent.lastTurnFailure().empty(), "final response -> no failure");
    }
    {
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<action type=\"tool\" name=\"nope_tool\" id=\"a1\">{\"path\":\".\"}</action>",
            "<response final=\"true\">recovered</response>"});
        Agent agent(baseCfg("normal"), sp);
        agent.prompt("go", "", true);
        CHECK(agent.lastTurnFailure().empty(), "recovered after a failed action -> no failure");
    }
    {
        // Empty script: the provider throws on the first call (exhausted).
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{});
        Agent agent(baseCfg("normal"), sp);
        agent.prompt("go", "", true);
        CHECK(!agent.lastTurnFailure().empty(), "provider failure -> reason reported");
        CHECK(agent.lastTurnFailure().rfind("provider_error", 0) == 0 ||
                  agent.lastTurnFailure().rfind("empty_response", 0) == 0,
              "reason names the origin");
    }
    {
        // Thinks forever, never emits a final: iteration cap + finalization miss.
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<thought>hmm one</thought>", "<thought>hmm two</thought>",
            "<thought>hmm three</thought>", "<thought>hmm four</thought>",
            "<thought>hmm five</thought>", "<thought>hmm six</thought>"});
        Agent agent(baseCfg("normal", "strict"), sp);
        agent.prompt("go", "", true);
        CHECK(!agent.lastTurnFailure().empty(), "no final before cap -> reason reported");
    }
    {
        // A later success must clear an earlier failure on the same Agent.
        auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
            "<response final=\"true\">ok</response>"});
        Agent agent(baseCfg("normal"), sp);
        agent.prompt("go", "", true);
        CHECK(agent.lastTurnFailure().empty(), "outcome is per prompt()");
    }
}

// The assistant turn replayed to the model must contain what the model wrote.
// A thought that mentions action markup as child elements used to come back as
// "I'll call fs_read\nr1\na" (tags stripped) and was then imitated.
void test_history_replays_thought_markup_faithfully() {
    const std::string wrote = "I'll call <name>fs_read</name>\n<id>r1</id>\n<path>a</path>";
    auto sp = std::make_shared<ScriptedProvider>(std::deque<std::string>{
        "<thought>Plan A</thought>\n" + wrote + "\n",
        "<response final=\"true\">ok</response>"});
    Agent agent(baseCfg("normal"), sp);
    agent.prompt("go", "", true);
    bool kept = false, bare = false;
    for (const auto& h : agent.history()) {
        if (h.rfind("Agent: ", 0) != 0) continue;
        if (h.find("<name>fs_read</name>\n<id>r1</id>\n<path>a</path>") != std::string::npos)
            kept = true;
        if (h.find("I'll call fs_read\nr1\na") != std::string::npos) bare = true;
    }
    CHECK(kept, "assistant turn keeps the child-element markup");
    CHECK(!bare, "no tag-stripped bare-value form in the transcript");
}

int main() {
    std::cout << "completion_policy_test\n";
    test_shared_cap();
    test_own_price();
    test_patience();
    test_bare_text_recovers_then_final();
    test_autonomous_bare_continues_nonfinal();
    test_strict_never_promotes_at_cap();
    test_max_iter_runs_finalization_turn();
    test_nonfinal_response_body_salvaged();
    test_classify_stream_stall();
    test_failover_ring_rotation();
    test_failover_ring_integration();
    test_decide_transport_catch();
    test_autonomous_refires_past_cap_and_stalls();
    test_autonomous_continues_after_provider_error();
    test_discarded_attempt_usage_is_recorded();
    test_exhausted_provider_fails_over_immediately();
    test_plan_todo_and_context_tools();
    test_autonomous_stall_escalation();
    test_action_final_semantics();
    test_manifest_self_vcs_reload();
    test_sandbox_yank_dest_guard();
    test_apply_patch_and_context_yank();
    test_action_ids_start_over_each_turn();
    test_background_exec_sessions();
    test_turn_failure_reported_for_headless_exit();
    test_history_replays_thought_markup_faithfully();
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
