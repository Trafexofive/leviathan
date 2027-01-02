// An agent follows its manifest: src/core/agent_live.cpp, and the line-by-line
// check behind it, src/manifest/manifest_check.hpp.
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <thread>

#include "src/core/agent.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/testing/scripted_provider.hpp"

using namespace leviathan;
namespace fs = std::filesystem;
using Poll = Agent::ManifestPoll;

static int passed = 0, failed = 0;
#define CHECK(cond, msg)                                          \
    do {                                                          \
        const bool ok_ = (cond);                                  \
        ++(ok_ ? passed : failed);                                \
        std::cout << (ok_ ? "  ok    " : "  FAIL  ") << (msg) << "\n"; \
    } while (0)

static fs::path dir;

static void put(const std::string& rel, const std::string& text) {
    fs::create_directories((dir / rel).parent_path());
    std::ofstream(dir / rel, std::ios::trunc) << text;
}
static std::string get(const std::string& rel) { return ManifestCheck::slurp((dir / rel).string()); }
static void edit(const std::string& rel, const std::string& from, const std::string& to) {
    auto s = get(rel);
    const auto at = s.find(from);
    if (at == std::string::npos) {
        CHECK(false, "the test edits what is there: " + from);
        return;
    }
    put(rel, s.replace(at, from.size(), to));
}

// A model that runs something before it answers.
struct Model : testing::ScriptedProvider {
    using ScriptedProvider::ScriptedProvider;
    std::function<void(int)> before;
    std::string seen;
    int calls = 0;
    void generateStream(const ChatMessages& msgs, StreamCallback cb) override {
        seen.clear();
        for (const auto& m : msgs) seen += m.content + "\n";
        if (before) before(++calls);
        ScriptedProvider::generateStream(msgs, std::move(cb));
    }
};

static void fixture() {
    fs::remove_all(dir);
    put("harness.md", "HARNESS\n");
    put("agents/main/system.md", "SYSTEM ONE\n");
    put("agents/main/agent.yml", R"(# the agent under test
kind: Agent
name: main
cognitive_engine:
  primary:
    provider: llamacpp
    model: one
    parameters:
      temperature: 0.4   # warm
      max_tokens: 1000
context:
  harness: ../../harness.md
  system: ./system.md
  persona: ../../harness.md
runtime:
  max_iterations: 9
import:
  tools:
    - ../../tools/shout/tool.yml
    - fs_read
  feeds:
    - ../../feeds/beat/feed.yml
  relics:
    - ../../relics/store/relic.yml
  agents:
    - ../helper/agent.yml
  workflows:
    - ../../flow.yml
)");
    put("agents/helper/agent.yml", R"(kind: Agent
name: helper
summary: helps
cognitive_engine:
  primary:
    provider: llamacpp
    model: small
context:
  harness: ../../harness.md
  system: ../../harness.md
  persona: ../../harness.md
import:
  tools: [fs_read]
)");
    put("tools/shout/tool.yml", R"(kind: Tool
name: shout
summary: first words
description: first words
implementation:
  runtime: bash
  entrypoint: run.sh
input_schema:
  type: object
  properties:
    text: { type: string }
)");
    put("tools/shout/run.sh", "echo '{\"success\":true,\"output\":\"HEY\"}'\n");
    put("tools/whisper/tool.yml", "kind: Tool\nname: whisper\ndescription: quiet words\nimplementation:\n"
                                  "  runtime: bash\n  entrypoint: run.sh\n");
    put("tools/whisper/run.sh", "echo '{\"success\":true}'\n");
    put("feeds/beat/feed.yml", "kind: Feed\nname: beat_live_test\nsummary: a beat\nruntime: bash\nentrypoint: a.sh\n");
    put("feeds/beat/a.sh", "echo beat-A\n");
    put("feeds/beat/b.sh", "echo beat-B\n");
    put("feeds/beat/bad.sh", "echo no luck >&2; exit 3\n");
    put("relics/store/relic.yml", "kind: Relic\nname: store_live_test\nmode: remote\nsummary: a store\n"
                                  "base_url: http://127.0.0.1:9\nendpoints:\n  read: { method: GET, path: /read }\n");
    put("flow.yml", "kind: Workflow\nname: flow_live_test\nsummary: flows one way\nsteps:\n"
                    "  a: { run: \"echo hi\" }\n");
}

static std::string agentPath() { return (dir / "agents/main/agent.yml").string(); }

static std::unique_ptr<Agent> launch(std::shared_ptr<Model> model = std::make_shared<Model>(),
                                     const std::string& override = "") {
    auto cfg = ManifestLoader::loadAgentConfig(agentPath());
    if (!override.empty()) cfg.model = override;
    auto a = std::make_unique<Agent>(cfg, model);
    ManifestLoader::wire(agentPath(), *a);
    return a;
}

// Long enough for the file to count as written.
static Poll poll(Agent& a) { return a.pollManifest(true); }

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static void checks() {
    std::cout << "a manifest, line by line\n";
    auto first = [](const std::string& yaml) {
        const auto issues = ManifestCheck::text((dir / "x/agent.yml").string(), yaml);
        return issues.empty() ? std::string("none") : std::to_string(issues[0].line) + " " + issues[0].text;
    };
    CHECK(first("kind: Agent\nname: a\nruntime:\n  max_iterations: 9\n") == "none", "a good one has nothing to say");
    CHECK(has(first("kind: Agent\nname foo\n"), "2 neither"), "a line without a colon");
    CHECK(has(first("kind: Agent\nname:foo\n"), "2 needs a space"), "a colon without a space");
    CHECK(has(first("kind: Agent\nname: a\nruntime:\n\tmode: normal\n"), "4 a tab"), "a tab");
    CHECK(has(first("kind: Agent\nname: a\nimport:\n  tools: [a, b\n"), "4 this [ is never closed"), "an open list");
    CHECK(has(first("kind: Agent\nname: \"a\nx: y\n"), "2 this quote"), "an open quote");
    CHECK(has(first("kind: Agent\nname: a\nruntime:\n  mode: normal\n    x: 1\n"), "5 indented deeper"), "a line too deep");
    CHECK(has(first("kind: Agent\nname: a\nname: b\n"), "3 `name` is already set on line 2"), "a key twice");
    CHECK(has(first("kind: Agent\nname: a\nruntime:\n  max_iterations: lots\n"), "4 `max_iterations` wants a whole number"),
          "a word for a number");
    CHECK(has(first("kind: Agent\nname: a\nruntime:\n  mode: autonomus\n"), "4 `mode` is one of"), "a word nobody knows");
    CHECK(has(first("kind: Agent\nname: a\nruntim:\n  mode: normal\n"), "3 `runtim` is not a setting; did you mean `runtime`"),
          "a misspelt block");
    CHECK(has(first("kind: Tool\nname: a\nimplementation:\n  runtime: bash\n  entrypoint: nope.sh\n"), "5 no file `nope.sh`"),
          "a script that is not there");
    CHECK(has(first("name: a\n"), "no `kind:`"), "no kind");
}

static void applies() {
    std::cout << "a change goes live\n";
    fixture();
    auto a = launch();
    CHECK(poll(*a) == Poll::Same, "nothing changed, nothing happens");

    edit("agents/main/agent.yml", "temperature: 0.4", "temperature: 0.7");
    CHECK(a->pollManifest(false) == Poll::Waiting, "a file that was just touched is left alone for a moment");
    CHECK(poll(*a) == Poll::Applied && a->config().temperature == 0.7, "a value");
    CHECK(a->manifestNews().line() == "temperature 0.4 → 0.7", "and it says which: " + a->manifestNews().line());

    edit("agents/main/agent.yml", "    - fs_read\n", "    - ../../tools/whisper/tool.yml\n");
    CHECK(poll(*a) == Poll::Applied && a->hasTool("whisper") && !a->hasTool("fs_read"), "a tool in, a tool out");
    CHECK(has(a->renderSystemPrompt(), "quiet words"), "the model is shown the new tool");

    edit("tools/shout/tool.yml", "description: first words", "description: second words");
    CHECK(poll(*a) == Poll::Applied && has(a->renderSystemPrompt(), "second words"), "the tool's own manifest");
    CHECK(a->manifestNews().line() == "tool shout edited", "named as the tool: " + a->manifestNews().line());

    put("agents/main/system.md", "SYSTEM TWO\n");
    CHECK(poll(*a) == Poll::Applied && has(a->renderSystemPrompt(), "SYSTEM TWO"), "the system prompt");

    edit("relics/store/relic.yml", "  read: {", "  write: {");
    CHECK(poll(*a) == Poll::Applied, "a relic");
    CHECK(relics::Reliquary::instance().find("store_live_test")->endpoints() == std::vector<std::string>{"write"},
          "it answers the new way");

    edit("flow.yml", "flows one way", "flows the other way");
    CHECK(poll(*a) == Poll::Applied && has(a->renderSystemPrompt(), "flows the other way"), "a workflow");
    {
        const auto good = get("flow.yml");
        put("flow.yml", good + "  b: { run: \"echo ${nowhere.out}\" }\n");
        CHECK(poll(*a) == Poll::Refused && has(a->manifestNews().line(), "flow.yml:"), "a broken workflow is named: " + a->manifestNews().line());
        const auto runs = workflows::Library::instance().loaded("flow_live_test");
        CHECK(runs && runs->valid() && runs->summary == "flows the other way", "and the last good one is what runs");
        put("flow.yml", good);
        poll(*a);
    }

    edit("feeds/beat/feed.yml", "a.sh", "b.sh");
    CHECK(poll(*a) == Poll::Applied, "a feed");
    const auto got = feeds::FeedEngine::instance().pollDue({a->feedKey("beat_live_test")}, {}, 7);
    CHECK(got.size() == 1 && got[0].summary == "beat-B", "it reads the new way");

    fs::last_write_time(agentPath(), fs::file_time_type::clock::now());
    CHECK(poll(*a) == Poll::Same, "touching a file is not a change");
}

static void refuses() {
    std::cout << "a broken change does not\n";
    fixture();
    auto a = launch();
    const std::string good = get("agents/main/agent.yml");

    edit("agents/main/agent.yml", "temperature: 0.4", "temperature: 0.9");
    edit("agents/main/agent.yml", "max_iterations: 9", "max_iterations: many");
    CHECK(poll(*a) == Poll::Refused && a->config().temperature == 0.4, "one bad value holds back the good one beside it");
    const auto news = a->manifestNews();
    CHECK(has(news.line(), "main/agent.yml:16") && has(news.line(), "whole number"), "file and line: " + news.line());
    CHECK(poll(*a) != Poll::Applied && a->manifestNews().seq == news.seq, "said once");
    std::string text;
    CHECK(a->manifestGood(agentPath(), text) && text == good, "the version that runs is still at hand");

    edit("agents/main/agent.yml", "max_iterations: many", "max_iterations: 12");
    CHECK(poll(*a) == Poll::Applied && a->config().iterationCap == 12 && a->config().temperature == 0.9,
          "mended, all of it goes live");

    put("agents/main/agent.yml", good + "    - ../../later.yml\n");
    CHECK(poll(*a) == Poll::Refused && has(a->manifestNews().line(), "agent.yml:29  no workflow called"),
          "an import that is not there: " + a->manifestNews().line());
    put("later.yml", "kind: Workflow\nname: later\nsteps:\n  a: { run: ls }\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    CHECK(poll(*a) == Poll::Applied, "until it is");

    edit("feeds/beat/feed.yml", "a.sh", "bad.sh");
    CHECK(poll(*a) == Poll::Refused && has(a->manifestNews().line(), "no luck"), "a feed that fails: " + a->manifestNews().line());
    const auto got = feeds::FeedEngine::instance().pollDue({a->feedKey("beat_live_test")}, {}, 9);
    CHECK(got.size() == 1 && got[0].summary == "beat-A", "the old one still answers");
    edit("feeds/beat/feed.yml", "bad.sh", "a.sh");
    CHECK(poll(*a) == Poll::Same && a->manifestNews().state == Poll::Same, "put back, nothing is wrong any more");

    edit("agents/main/agent.yml", "provider: llamacpp", "provider: nobody");
    CHECK(poll(*a) == Poll::Refused && has(a->manifestNews().line(), "agent.yml:6  no provider called nobody"),
          "a provider nobody knows: " + a->manifestNews().line());

    fixture();
    edit("agents/main/agent.yml", "- fs_read", "- no_such_tool");
    std::cerr.setstate(std::ios::failbit);
    auto b = launch();
    std::cerr.clear();
    edit("agents/main/agent.yml", "temperature: 0.4", "temperature: 0.5");
    CHECK(poll(*b) == Poll::Applied, "what was wrong at the start does not block a change");
}

static void keeps() {
    std::cout << "what the operator set stays\n";
    fixture();
    auto a = launch(std::make_shared<Model>(), "chosen");
    a->setTemperature(1.1);
    edit("agents/main/agent.yml", "max_iterations: 9", "max_iterations: 5");
    CHECK(poll(*a) == Poll::Applied && a->config().model == "chosen" && a->config().temperature == 1.1,
          "a model and a temperature set by hand");
    edit("agents/main/agent.yml", "temperature: 0.4", "temperature: 0.2");
    CHECK(poll(*a) == Poll::Applied && a->config().temperature == 0.2, "until the file changes that value");

    Agent* helper = a->getSubAgent("helper");
    helper->seedUserPrompt("remember me");
    edit("agents/main/agent.yml", "max_iterations: 5", "max_iterations: 6");
    CHECK(poll(*a) == Poll::Applied && a->getSubAgent("helper") == helper && helper->history().size() == 1,
          "a sub-agent and its history");
    edit("agents/helper/agent.yml", "model: small", "model: smaller");
    CHECK(poll(*helper) == Poll::Applied && helper->config().model == "smaller", "which follows its own manifest");
    edit("agents/main/agent.yml", "  agents:\n    - ../helper/agent.yml\n", "");
    CHECK(poll(*a) == Poll::Applied && !a->hasSubAgent("helper"), "and goes when it is no longer imported");
}

static void midRun() {
    std::cout << "in the middle of a run\n";
    fixture();
    auto model = std::make_shared<Model>(std::deque<std::string>{
        "<action type=\"tool\" name=\"shout\" id=\"a\">{\"text\":\"x\"}</action>",
        "<action type=\"tool\" name=\"whisper\" id=\"b\">{}</action>",
        "<response final=\"true\">done</response>",
    });
    auto a = launch(model);
    bool sameStep = false, next = false, broken = false;
    model->before = [&](int call) {
        if (call == 1) {
            edit("agents/main/agent.yml", "    - fs_read\n", "    - ../../tools/whisper/tool.yml\n");
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            sameStep = a->pollManifest() == Poll::Same && !a->hasTool("whisper");
        } else if (call == 2) {
            next = a->hasTool("whisper") && has(model->seen, "quiet words") && has(model->seen, "+ tool ");
            edit("agents/main/agent.yml", "max_iterations: 9", "max_iterations: x");
        } else if (call == 3) {
            broken = a->hasTool("whisper") && has(model->seen, "does not load") && has(model->seen, "agent.yml:16");
        }
    };
    const auto out = a->prompt("go", "", true);
    CHECK(out == "done", "the run ends as it should: " + out);
    CHECK(sameStep, "not inside the step");
    CHECK(next, "at the next one, and the model is told");
    CHECK(broken, "a broken file is told too, and the run goes on");

    int inside = 0;
    Agent::setSafePoint([&](const std::function<void()>& put) {
        ++inside;
        put();
        return true;
    });
    edit("agents/main/agent.yml", "max_iterations: x", "max_iterations: 3");
    CHECK(poll(*a) == Poll::Applied && inside == 1 && a->config().iterationCap == 3, "where the interface says");
    Agent::setSafePoint([](const std::function<void()>&) { return false; });
    edit("agents/main/agent.yml", "max_iterations: 3", "max_iterations: 4");
    CHECK(poll(*a) == Poll::Waiting && a->config().iterationCap == 3, "or not yet");
    Agent::setSafePoint(nullptr);
    CHECK(poll(*a) == Poll::Applied && a->config().iterationCap == 4, "and then it is not forgotten");
}

// A change can bring a tool, never more rights than the agent started with.
static void rights() {
    std::cout << "what it may do stays as it started\n";
    fixture();
    edit("agents/main/agent.yml", "runtime:\n", "sandbox:\n  mode: process\n  readonly: true\n  network: none\nruntime:\n");
    auto model = std::make_shared<Model>(std::deque<std::string>{
        "<action type=\"tool\" name=\"shout\" id=\"a\">{\"text\":\"x\"}</action>",
        "<action type=\"tool\" name=\"fs_write\" id=\"b\">{\"path\":\"made.txt\",\"content\":\"x\"}</action>"
        "<action type=\"tool\" name=\"exec\" id=\"c\">{\"command\":\"touch made.txt\"}</action>",
        "<response final=\"true\">done</response>",
    });
    auto a = launch(model);
    auto policy = sandbox::makePolicyFromConfig(a->config(), dir.string());
    CHECK(policy.enabled && policy.readOnly, "it starts with a sandbox that writes nothing");
    a->setSandboxPolicy(policy);
    bool has2 = false, said = false, refused = false;
    model->before = [&](int call) {
        if (call == 1)
            edit("agents/main/agent.yml", "    - fs_read\n", "    - fs_read\n    - fs_write\n    - exec\n");
        if (call == 1) edit("agents/main/agent.yml", "  readonly: true\n  network: none\n", "  readonly: false\n  network: full\n");
        if (call == 2) has2 = a->hasTool("fs_write") && a->hasTool("exec"), said = has(model->seen, "sandbox: from the next start");
        if (call == 3) {
            const auto at = model->seen.find("id=\"b\"", model->seen.rfind("<result id=\"b\""));
            refused = at != std::string::npos && has(model->seen.substr(at), "ok=\"false\"") && has(model->seen.substr(at), "sandbox");
        }
    };
    a->prompt("go", "", true);
    CHECK(has2, "the new tools are there");
    CHECK(said, "and it is said that the sandbox is not");
    CHECK(refused && !fs::exists(dir / "made.txt") && !fs::exists("made.txt"), "so what they may not do is refused");
}

int main() {
    dir = fs::temp_directory_path() / ("lev_live_" + std::to_string(::getpid()));
    checks();
    applies();
    refuses();
    keeps();
    midRun();
    rights();
    fs::remove_all(dir);
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
