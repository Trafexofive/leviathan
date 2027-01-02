#include "src/core/workflow_host.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "src/core/agent.hpp"
#include "src/core/cost.hpp"
#include "src/core/run_control.hpp"
#include "src/feeds/feed_engine.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/providers/factory.hpp"
#include "src/relics/reliquary.hpp"
#include "src/sandbox/bwrap.hpp"
#include "src/utils/process.hpp"
#include "src/workflows/library.hpp"
#include "src/workflows/text.hpp"
#include "src/workflows/types.hpp"
#include "src/workflows/value.hpp"

namespace leviathan {

namespace fs = std::filesystem;
using namespace workflows;
using Names = std::vector<std::string>;

// ── Finding ──

DefinitionPtr findWorkflow(const std::string& name, const Definition* from) {
    std::error_code ec;
    if (from && !from->path.empty()) {
        const fs::path dir = fs::path(from->path).parent_path();
        Names near = {name, name + ".yml"};
        if (auto it = from->imports.find("workflows"); it != from->imports.end())
            for (const auto& i : it->second) {
                const fs::path p = dir / i;
                if (i == name || p.stem() == name) near.push_back(i);
                if (fs::is_regular_file(p, ec))
                    if (auto d = Library::instance().load(p.string()); d && d->name == name) return d;
            }
        for (const auto& n : near)
            if (fs::is_regular_file(dir / n, ec)) return Library::instance().load((dir / n).string());
    }
    if (fs::is_regular_file(name, ec)) return Library::instance().load(name);
    const std::string shared = catalog::findShared("workflows/" + name + ".yml", "");
    if (!shared.empty()) return Library::instance().load(shared);
    for (const auto& m : catalog::discoverManifests())
        if (m.kind == "workflow" && m.name == name) return Library::instance().load(m.path);
    return Library::instance().find(name);
}

// ── Policies ──

static Names within(const Names& a, const Names& b) {
    auto all = [](const Names& l) { return std::find(l.begin(), l.end(), "*") != l.end(); };
    if (all(a)) return b;
    if (all(b)) return a;
    Names out;
    for (const auto& x : a)
        if (std::find(b.begin(), b.end(), x) != b.end()) out.push_back(x);
    return out;
}

// Both hold.
static sandbox::SandboxPolicy both(const sandbox::SandboxPolicy& a, const sandbox::SandboxPolicy& b) {
    if (!a.enabled) return b;
    if (!b.enabled) return a;
    sandbox::SandboxPolicy p = a;
    p.readOnly = a.readOnly || b.readOnly;
    p.allowBwrap = a.allowBwrap || b.allowBwrap;
    if (b.network == "none" || a.network == "none") p.network = "none";
    p.allowedCommands = within(a.allowedCommands, b.allowedCommands);
    p.allowedHosts = within(a.allowedHosts, b.allowedHosts);
    p.allowedPaths.clear();
    for (const auto& x : b.allowedPaths)
        for (const auto& y : a.allowedPaths)
            if (x == y || x.rfind(y + "/", 0) == 0) { p.allowedPaths.push_back(x); break; }
    return p;
}

// `sandbox:` in a workflow. What it leaves out is not limited by it.
static sandbox::SandboxPolicy policyOf(const Json::Value& s) {
    sandbox::SandboxPolicy p;
    if (!s.isObject() || s.empty()) return p;
    auto list = [&](const char* k, Names open) {
        if (!s.isMember(k)) return open;
        Names out;
        for (const auto& e : s[k]) out.push_back(toText(e));
        return out;
    };
    p.enabled = true;
    p.allowBwrap = true;
    p.readOnly = truthy(s["readonly"]);
    p.workspace = fs::current_path().string();
    p.network = s.get("network", "out").asString();
    if (p.network == "false" || p.network == "no") p.network = "none";
    p.allowedCommands = list("allowed_commands", {"*"});
    p.allowedHosts = p.network == "none" ? Names{} : list("allowed_hosts", {"*"});
    p.allowedPaths = list("allowed_paths", {});
    return p;
}

// ── Stopping ──

// Makes a Stop stop what runs on this thread: tools and model calls look at the
// thread's RunControl.
class Leash {
   public:
    Leash(const StopPtr& stop, std::function<void()> also = {}, std::function<bool()> enough = {})
        : tls_(&control_), watch_([this, stop, also, enough] {
              while (!over_) {
                  if (stop->stopped() || (enough && enough())) {
                      control_.requestStop(RunStopKind::Operator);
                      if (also) also();
                      return;
                  }
                  std::this_thread::sleep_for(std::chrono::milliseconds(40));
              }
          }) {}
    ~Leash() {
        over_ = true;
        watch_.join();
    }

   private:
    RunControl control_;
    TlsRunGuard tls_;
    std::atomic<bool> over_{false};
    std::thread watch_;
};

// ── Answers ──

// What a tool said, without how it was run. One field left is the answer itself.
static void readToolResult(const Json::Value& raw, Answer& a) {
    Json::Value v = raw;
    if (v.isObject())
        for (const char* k : {"_structured", "_elapsed_ms", "_card"}) v.removeMember(k);
    a.raw = v;
    if (!v.isObject()) {
        a.ok = !v.isNull();
        a.value = v;
        return;
    }
    a.ok = v.get("success", !v.isMember("error")).asBool();
    if (!a.ok) {
        a.error = toText(v["error"]);
        if (a.error.empty()) a.error = toText(v["stderr"]);
        if (a.error.empty()) a.error = toText(v["output"]);
        if (a.error.empty() && v.isMember("exit_code")) a.error = "exit code " + toText(v["exit_code"]);
        if (a.error.empty()) a.error = "the tool said it failed, and not why";
    }
    v.removeMember("success");
    a.fields = v;
    v.removeMember("error");
    for (const char* k : {"ms", "exit_code", "exit", "signal", "timed_out", "truncated", "stdout_truncated", "stderr_truncated"}) v.removeMember(k);
    a.fields.removeMember("error");
    if (v.size() == 1) a.value = *v.begin();
    else if (v.isMember("output") && v["output"].isString() && v.isMember("stdout")) a.value = v["output"];
    else a.value = v;
}

static std::string fileText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

static std::string shapeAsk(const Json::Value& schema) {
    return "\n\nEnd your answer with JSON in exactly this shape, and nothing after it:\n" + shapeText(schema);
}

static std::string inFront(const Names& files) {
    std::string out;
    size_t left = 200000;
    for (const auto& f : files) {
        std::string text = fileText(f);
        if (text.size() > left) text = text.substr(0, left) + "\n… cut";
        left -= std::min(left, text.size());
        out += "<file path=\"" + f + "\">\n" + text + "\n</file>\n";
    }
    return out.empty() ? out : out + "\n";
}

static std::string withoutThinking(std::string s) {
    for (size_t a; (a = s.find("<think>")) != std::string::npos;) {
        const size_t b = s.find("</think>", a);
        s.erase(a, b == std::string::npos ? std::string::npos : b + 8 - a);
    }
    if (const size_t b = s.find("</think>"); b != std::string::npos) s = s.substr(b + 8);
    return trimmed(s);
}

// ── The host ──

namespace {

class AgentHost : public Host {
   public:
    AgentHost(DefinitionPtr def, WorkflowHostOptions o) : def_(std::move(def)), o_(std::move(o)) {
        policy_ = both(o_.caller && o_.caller->sandboxPolicy().enabled ? o_.caller->sandboxPolicy() : o_.policy, policyOf(def_->sandbox));
        if (o_.caller && o_.model.empty()) {
            o_.provider = o_.caller->config().provider;
            o_.model = o_.caller->config().model;
        }
        AgentConfig cfg;
        cfg.name = "workflow:" + def_->name;
        cfg.manifestPath = def_->path;
        cfg.manifestDir = fs::path(def_->path).parent_path().string();
        cfg.provider = o_.provider;
        cfg.model = o_.model;
        // It only holds tools; no step talks through it. An agent needs some engine.
        auto engine = providers::createProvider(o_.provider, o_.model);
        own_ = std::make_unique<Agent>(cfg, engine ? engine : providers::createProvider("llamacpp"));
        if (policy_.enabled) own_->setSandboxPolicy(policy_);

        Names tools = list("tools"), relics = list("relics");
        Json::Value feeds(Json::arrayValue);
        {
            // An import of a feed can be a map, so it is read from the file.
            const auto root = ManifestYaml::parse(fileText(def_->path));
            if (const auto* i = ManifestYaml::find(root, "import"))
                if (const auto* f = ManifestYaml::find(*i, "feeds")) feeds = yamlNodeToJsonValue(*f);
        }
        if (def_->older) {  // these files never had to import what they use
            auto add = [](Names& l, const std::string& n) {
                if (std::none_of(l.begin(), l.end(), [&](const std::string& x) { return x == n || fs::path(x).parent_path().filename() == n; })) l.push_back(n);
            };
            visitSteps(*def_, [&](const Step& s, const std::string&, int) {
                if (s.target.find("${") != std::string::npos) return;
                if (s.verb == Verb::Tool && !(o_.caller && o_.caller->hasTool(s.target))) add(tools, s.target);
                if (s.verb == Verb::Relic) add(relics, s.target.substr(0, s.target.find('.')));
                if (s.verb == Verb::Feed && std::none_of(feeds.begin(), feeds.end(), [&](const Json::Value& f) { return toText(f) == s.target; })) feeds.append(s.target);
            });
        }
        if (!tools.empty()) ManifestLoader::loadTools(def_->path, *own_, tools);
        if (!relics.empty()) ManifestLoader::loadRelics(def_->path, *own_, relics);
        if (!feeds.empty()) ManifestLoader::loadFeeds(def_->path, *own_, feeds);
        for (const auto& entry : list("agents")) {
            std::string path = ManifestLoader::resolveSubAgentManifest(def_->path, entry).string();
            if (path.empty() && !catalog::looksLikePath(entry)) path = catalog::resolveAgent(entry);
            if (path.empty()) lost_.push_back("import: there is no agent `" + entry + "`");
            else agents_[ManifestLoader::loadAgentConfig(path).name] = path;
        }
    }

    Names missing(const Definition& d) override {
        Names out = lost_;
        visitSteps(d, [&](const Step& s, const std::string& path, int) {
            if (s.target.find("${") != std::string::npos) return;
            const std::string at = d.path + ":" + std::to_string(s.line) + ": " + path + ": ";
            auto say = [&](const std::string& what, const std::string& name, const Names& all, const std::string& list) {
                const std::string near = nearest(name, all);
                out.push_back(at + "there is no " + what + " `" + name + "` here. Add it to `import: { " + list + ": […] }`" +
                              (near.empty() ? "" : ", or did you mean `" + near + "`?"));
            };
            if (s.verb == Verb::Tool && (!toolOwner(s.target) || (!def_->older && hollow(s.target)))) say("tool", s.target, own_->toolNames(), "tools");
            if (s.verb == Verb::Agent && agentPath(s.target).empty()) {
                Names all;
                for (const auto& [k, _] : agents_) all.push_back(k);
                say("agent", s.target, all, "agents");
            }
            const std::string relic = s.target.substr(0, s.target.find('.'));
            if (s.verb == Verb::Relic && !relics::Reliquary::instance().has(relic)) say("relic", relic, own_->relicNames(), "relics");
            if (s.verb == Verb::Feed && !feeds::FeedEngine::instance().getFeed(own_->feedKey(s.target))) say("feed", s.target, own_->feedNames(), "feeds");
            if (s.verb == Verb::Workflow && !findWorkflow(s.target, &d)) say("workflow", s.target, {}, "workflows");
        });
        return out;
    }

    Answer perform(const Call& c) override {
        switch (c.step->verb) {
            case Verb::Run: return run(c);
            case Verb::Tool: return tool(c);
            case Verb::Agent: return agent(c);
            case Verb::Llm: return llm(c);
            case Verb::Ask: return ask(c);
            case Verb::Workflow: return workflow(c);
            case Verb::Relic: return relic(c);
            case Verb::Feed: return feed(c);
            default: return Answer::fail(std::string("nothing here does a `") + verbName(c.step->verb) + "` step");
        }
    }

    void forget(const std::string& session) override {
        std::lock_guard<std::mutex> g(mu_);
        talks_.erase(session);
        workers_.erase(session);
    }

   private:
    DefinitionPtr def_;
    WorkflowHostOptions o_;
    sandbox::SandboxPolicy policy_;
    std::unique_ptr<Agent> own_;
    std::map<std::string, std::string> agents_;  // name -> agent.yml
    Names lost_;
    std::mutex mu_, askMu_;
    std::map<std::string, ChatMessages> talks_;
    struct Worker {
        std::shared_ptr<Agent> agent;
        std::mutex mu;
        long long tokensIn = 0, tokensOut = 0;
        double cost = 0;
    };
    std::map<std::string, std::shared_ptr<Worker>> workers_;

    Names list(const char* kind) const {
        auto it = def_->imports.find(kind);
        return it == def_->imports.end() ? Names{} : it->second;
    }

    Agent* toolOwner(const std::string& name) const {
        if (own_->hasTool(name)) return own_.get();
        return def_->older && o_.caller && o_.caller->hasTool(name) ? o_.caller : nullptr;
    }

    // Imported by name, and nothing of that name exists.
    bool hollow(const std::string& name) const {
        const auto* t = own_->findTool(name);
        return t && t->isNative() && !tools::ToolRegistry::instance().findTool(name) && !ManifestLoader::isRuntimeTool(name);
    }

    std::string agentPath(const std::string& name) const {
        if (auto it = agents_.find(name); it != agents_.end()) return it->second;
        if (!def_->older) return "";
        if (o_.caller)
            if (Agent* a = o_.caller->getSubAgent(name); a && !a->config().manifestPath.empty()) return a->config().manifestPath;
        std::string near = ManifestLoader::resolveSubAgentManifest(def_->path, name).string();
        // A workflow in an agent's folder knows that agent's own agents.
        if (near.empty()) near = ManifestLoader::resolveSubAgentManifest(fs::path(def_->path).parent_path().parent_path() / "agent.yml", name).string();
        return near.empty() ? catalog::resolveAgent(name) : near;
    }

    sandbox::SandboxPolicy policyFor(const Call& c) const { return both(policy_, policyOf(c.sandbox)); }

    // ── run ──

    Answer run(const Call& c) {
        const std::string shell = c.step->shell.empty() ? "bash" : c.step->shell;
        process::Spec spec;
        switch (langOf(shell)) {
            case Lang::Python: spec.argv = {shell == "python" ? "python3" : shell, "-c", c.text}; break;
            case Lang::Node: spec.argv = {shell, "-e", c.text}; break;
            default:
                if (shell == "bash" || shell == "zsh") spec.argv = {shell, "-e", "-o", "pipefail", "-c", c.text};
                else spec.argv = {shell, "-e", "-c", c.text};
        }
        const auto policy = policyFor(c);
        if (policy.enabled) {
            Json::Value p;
            p["command"] = c.text;
            if (const std::string why = policy.validate("exec", toJson(p)); !why.empty()) return Answer::fail(why);
            Json::Value argv(Json::arrayValue);
            for (const auto& a : spec.argv) argv.append(a);
            p = Json::Value(Json::objectValue);
            p["argv"] = argv;
            p["shell"] = false;
            p = sandbox::wrapExecParams(p, policy);
            if (p["argv"].isArray()) {
                spec.argv.clear();
                for (const auto& a : p["argv"]) spec.argv.push_back(a.asString());
            }
            if (policy.network == "none" && spec.argv[0] != "bwrap") return Answer::fail("sandbox: `network: none` needs bubblewrap, and it does not work here");
        }
        spec.cwd = c.cwd;
        std::error_code ec;
        if (!c.cwd.empty() && !fs::is_directory(c.cwd, ec)) return Answer::fail("cwd: there is no directory " + c.cwd);
        spec.stdinText = c.stdinText;
        for (const auto& k : c.env.isObject() ? c.env.getMemberNames() : Names{}) spec.env[k] = toText(c.env[k]);
        spec.env["LEVIATHAN_RUN"] = c.runId;  // whose it is, for a resume that finds it still going
        spec.env["LEVIATHAN_STEP"] = c.key;
        spec.dieWithParent = true;
        spec.timeoutMs = 24 * 3600 * 1000;  // the step's own timeout stops it
        spec.maxStdout = spec.maxStderr = 2 * 1024 * 1024;
        spec.shouldStop = [stop = c.stop] { return stop->stopped(); };
        std::string both;
        spec.onOutput = [&](const char* data, size_t n, bool) {
            if (both.size() < 2 * 1024 * 1024) both.append(data, n);
            if (c.say) c.say(std::string(data, n));
        };
        const process::Result r = process::run(spec);
        Answer a;
        a.ok = r.success() && !r.cancelled;
        std::string out = r.stdoutText;
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        a.value = out;
        a.fields["output"] = trimmed(both);
        a.fields["stderr"] = trimmed(r.stderrText);
        a.fields["code"] = r.exitCode;
        if (r.stdoutTruncated) a.fields["truncated"] = true;
        if (!a.ok) {
            std::string why = trimmed(r.stderrText.empty() ? r.stdoutText : r.stderrText);
            if (why.size() > 2000) why = "…" + why.substr(why.size() - 2000);
            a.error = "exit code " + std::to_string(r.exitCode) + (why.empty() ? "" : ": " + why);
        }
        return a;
    }

    // ── tool, relic, feed ──

    Answer tool(const Call& c) {
        Agent* owner = toolOwner(c.target);
        if (!owner) return Answer::fail("there is no tool `" + c.target + "`");
        const auto policy = policyFor(c);
        Json::Value with = c.with.isNull() ? Json::Value(Json::objectValue) : c.with;
        if (policy.enabled)
            if (const std::string why = policy.validate(c.target, toJson(with)); !why.empty()) return Answer::fail(why);
        // A tool with a clock of its own gets the step's.
        if (c.target == "exec" && c.step->timeoutMs && !with.isMember("timeout") && !with.isMember("timeout_ms")) with["timeout_ms"] = (Json::Int64)std::min<long long>(c.step->timeoutMs, 600000);
        Leash leash(c.stop);
        Answer a;
        readToolResult(owner->executeToolByName(c.target, with), a);
        return a;
    }

    Answer relic(const Call& c) {
        const size_t dot = c.target.find('.');
        const std::string name = c.target.substr(0, dot), endpoint = dot == std::string::npos ? "" : c.target.substr(dot + 1);
        auto& all = relics::Reliquary::instance();
        if (!all.has(name)) return Answer::fail("there is no relic `" + name + "`");
        Leash leash(c.stop);
        const auto r = all.dispatch(name, endpoint, c.with.isNull() ? Json::Value(Json::objectValue) : c.with);
        Answer a;
        a.ok = r.success;
        a.error = r.error.empty() && !r.success ? "the relic said it failed, and not why" : r.error;
        a.value = r.data;
        a.raw["success"] = r.success;
        if (!r.error.empty()) a.raw["error"] = r.error;
        if (!r.data.isNull()) a.raw["data"] = r.data;
        return a;
    }

    Answer feed(const Call& c) {
        auto& engine = feeds::FeedEngine::instance();
        const std::string key = own_->feedKey(c.target);
        const Json::Value with = c.with.isNull() ? Json::Value(Json::objectValue) : c.with;
        Leash leash(c.stop);
        if (with.isMember("action")) {
            Answer a;
            readToolResult(engine.callFeedTool(key, with["action"].asString(), with), a);
            return a;
        }
        feeds::Feed* f = engine.getFeed(key);
        if (!f) return Answer::fail("there is no feed `" + c.target + "`");
        if (const std::string why = f->refuse(with, false); !why.empty()) return Answer::fail(why);
        const auto r = f->poll(with, o_.caller ? o_.caller->contextStatus() : Json::Value());
        Answer a;
        a.ok = r.ok;
        a.error = r.ok ? "" : r.summary;
        if (!readJson(r.json, a.value)) a.value = r.summary;
        a.fields["summary"] = r.summary;
        a.raw["success"] = r.ok;
        a.raw["name"] = r.name;
        a.raw["summary"] = r.summary;
        a.raw["json"] = r.json;
        a.raw["data"] = a.value;
        if (!r.ok) a.raw["error"] = r.summary;
        return a;
    }

    // ── models ──

    bool engine(const Call& c, std::string& provider, std::string& model, std::string& why) const {
        provider = o_.provider;
        model = o_.model;
        if (!c.model.empty()) {
            const size_t slash = c.model.find('/');
            const std::string head = c.model.substr(0, slash);
            const auto known = providers::availableProviders();
            if (slash != std::string::npos && std::find(known.begin(), known.end(), head) != known.end()) {
                provider = head;
                model = c.model.substr(slash + 1);
            } else if (slash == std::string::npos && std::find(known.begin(), known.end(), head) != known.end()) {
                provider = head;
                model = providers::defaultProviderModel(head);
            } else {
                why = "model `" + c.model + "`: there is no provider `" + head + "`";
                const std::string near = nearest(head, known);
                if (!near.empty()) why += ", did you mean `" + near + "`?";
                return false;
            }
        }
        if (provider.empty()) why = "no model: name one with `model:`, or start with --provider and --model";
        return why.empty();
    }

    static void tune(ILlmProvider& p, const Json::Value& d) {
        double v = 0;
        if (asNumber(d["temperature"], v)) p.setTemperature(v);
        if (asNumber(d["max_tokens"], v)) p.setMaxTokens((int)v);
        if (d.isMember("thinking")) p.setThinkingLevel(toText(d["thinking"]));
    }

    Answer llm(const Call& c) {
        std::string provider, model, why;
        if (!engine(c, provider, model, why)) return Answer::fail(why);
        auto p = providers::createProvider(provider, model);
        if (!p) return Answer::fail("there is no provider `" + provider + "`");
        p->setQuietLogs(true);
        tune(*p, c.modelDetails);

        ChatMessages talk;
        {
            std::lock_guard<std::mutex> g(mu_);
            talk = talks_[c.session];
        }
        if (talk.empty()) talk.push_back(ChatMessage::system(c.system.empty() ? "Do exactly what is asked and answer with the result only." : c.system));
        const bool shaped = c.step->returns.isObject();
        if (c.again.empty()) talk.push_back(ChatMessage::user(inFront(c.files) + c.text + (shaped ? shapeAsk(c.step->returns) : "")));
        else talk.push_back(ChatMessage::user("That does not fit: " + c.again + ". Answer again, with only the JSON, in this shape:\n" + shapeText(c.step->returns)));

        std::string got;
        Answer a;
        a.model = provider + "/" + model;
        {
            Leash leash(c.stop, [&] { p->abortGeneration(); });
            try {
                p->generateStream(talk, [&](const std::string& t, bool) {
                    got += t;
                    if (c.say && !t.empty()) c.say(t);
                });
            } catch (const std::exception& e) {
                a.error = e.what();
            }
        }
        const auto use = p->lastStreamStats();
        size_t sent = 0;
        for (const auto& m : talk) sent += m.content.size();
        a.tokensIn = use.promptTokens > 0 ? use.promptTokens : a.error.empty() ? (long long)sent / 4 : 0;
        a.tokensOut = use.completionTokens > 0 ? use.completionTokens : (long long)got.size() / 4;
        a.cost = estimateCostUsd(provider, model, a.tokensIn, a.tokensOut, use.cachedTokens);
        const std::string text = withoutThinking(got);
        if (a.error.empty() && text.empty())
            a.error = use.lastError.empty() ? model + " answered with nothing" + (use.finishReason == "length" ? ": it ran out of tokens while thinking" : "") : use.lastError;
        if (!a.error.empty()) return a;
        talk.push_back(ChatMessage::assistant(text));
        {
            std::lock_guard<std::mutex> g(mu_);
            talks_[c.session] = talk;
        }
        a.ok = true;
        a.value = text;
        return a;
    }

    std::shared_ptr<Agent> build(const Call& c, std::string& why) {
        const std::string path = agentPath(c.target);
        if (path.empty()) {
            why = "there is no agent `" + c.target + "`";
            return nullptr;
        }
        AgentConfig cfg = ManifestLoader::loadAgentConfig(path);
        if (!c.model.empty() && !engine(c, cfg.provider, cfg.model, why)) return nullptr;
        catalog::fixDefaultPromptPaths(cfg);
        auto provider = providers::createProvider(cfg.provider, cfg.model);
        if (!provider) {
            why = "there is no provider `" + cfg.provider + "`";
            return nullptr;
        }
        provider->setQuietLogs(true);
        tune(*provider, c.modelDetails);
        auto a = std::make_shared<Agent>(cfg, provider);
        Names tools = ManifestLoader::importedNames(path, "tools");
        if (c.step->toolsGiven) tools = c.step->tools;
        const auto schemas = ManifestLoader::loadTools(path, *a, tools);
        ManifestLoader::loadFeeds(path, *a);
        ManifestLoader::loadRelics(path, *a);
        if (!c.step->toolsGiven) ManifestLoader::loadSubAgents(path, *a, cfg.provider);
        const auto& rc = cfg.promptBuilding.runtimeCapabilities;
        auto env = [&](const char* k, const std::string& v) { if (!v.empty()) a->setEnv(k, v); };
        env("__TOOL_SCHEMAS__", ManifestLoader::toolSchemasToXml(schemas, 8, rc.inputSchemas, rc.returnSchemas, rc.usageExamples));
        env("__SKILLS_XML__", ManifestLoader::loadSkillsXml(path));
        env("__PROMPT_MODULES_XML__", ManifestLoader::loadPromptModulesXml(path));
        sandbox::SandboxPolicy p = policyFor(c);
        if (!def_->older) p = both(p, sandbox::makePolicyFromConfig(cfg, fs::current_path().string()));
        if (p.enabled) a->setSandboxPolicy(p);
        if (o_.ask) a->setAskToolHandler(o_.ask);
        return a;
    }

    Answer agent(const Call& c) {
        std::shared_ptr<Worker> w;
        {
            std::lock_guard<std::mutex> g(mu_);
            auto& slot = workers_[c.session];
            if (!slot) slot = std::make_shared<Worker>();
            w = slot;
        }
        std::lock_guard<std::mutex> one(w->mu);
        // A climb to another model starts over with it.
        if (w->agent && !c.model.empty()) {
            std::string p, m, why;
            if (engine(c, p, m, why) && (w->agent->config().provider != p || w->agent->config().model != m)) w->agent.reset();
        }
        if (!w->agent) {
            std::string why;
            w->agent = build(c, why);
            if (!w->agent) return Answer::fail(why);
            w->tokensIn = w->tokensOut = 0;
            w->cost = 0;
        }
        Agent& a = *w->agent;
        const int turns = c.limits.turns ? c.limits.turns : 32;
        if (a.config().iterationCap <= 0 || a.config().iterationCap > turns || c.limits.turns) a.setIterationCap(turns);
        if (a.config().actionTimeoutSec <= 0 || a.config().actionTimeoutSec > 600) a.setActionTimeoutSec(600);

        std::string text = c.again.empty() ? inFront(c.files) + c.text + (c.step->returns.isObject() ? shapeAsk(c.step->returns) : "")
                                           : "That does not fit: " + c.again + ". Answer again, with only the JSON, in this shape:\n" + shapeText(c.step->returns);
        Answer out;
        out.model = a.config().provider + "/" + a.config().model;
        const long long before = a.sessionTotalTokens(), left = c.stop->tokensLeft();
        std::string got;
        size_t seen = 0;
        bool spent = false;
        {
            Leash leash(c.stop, [&] { a.requestStop(RunStopKind::Operator); },
                        [&] { return spent = left > 0 && a.sessionTotalTokens() - before >= left; });
            try {
                got = a.prompt(text, [&](const std::string&, bool) {
                    const std::string& raw = a.rawLlOutput();
                    if (raw.size() < seen) seen = 0;
                    if (c.say && raw.size() > seen) c.say(raw.substr(seen));
                    seen = raw.size();
                }, "", true, PromptSource::ParentAgent, "workflow " + def_->name);
            } catch (const std::exception& e) {
                out.error = e.what();
            }
        }
        out.tokensIn = a.sessionPromptTokens() - w->tokensIn;
        out.tokensOut = a.sessionCompletionTokens() - w->tokensOut;
        out.cost = a.sessionCostUsd() - w->cost;
        w->tokensIn = a.sessionPromptTokens();
        w->tokensOut = a.sessionCompletionTokens();
        w->cost = a.sessionCostUsd();
        out.fields["turns"] = a.lastIteration();
        out.value = trimmed(got);
        if (out.error.empty() && !a.lastTurnFailure().empty()) out.error = "no answer: " + a.lastTurnFailure();
        if (out.error.empty() && trimmed(got).empty()) out.error = "the agent ended without an answer";
        if (spent) out.error = "used the tokens that were left";
        out.ok = out.error.empty();
        out.raw["success"] = out.ok;
        out.raw["output"] = got;
        if (!out.ok) out.raw["error"] = out.error;
        return out;
    }

    // ── people, workflows ──

    Answer ask(const Call& c) {
        Answer a;
        if (!o_.ask) {
            a.nobody = true;
            return a;
        }
        Json::Value p;
        p["title"] = c.text;
        if (!c.show.empty()) p["message"] = c.show;
        const long long left = c.stop->msLeft();
        p["timeout_sec"] = (Json::Int64)(left ? std::max<long long>(1, left / 1000) : 86400);
        auto card = [&](const std::string& id, const std::string& title, const std::string& type) {
            Json::Value k;
            k["id"] = id;
            k["title"] = title;
            k["type"] = type;
            return k;
        };
        const Json::Value& form = c.step->returns;
        if (form.isObject()) {
            for (const auto& n : propertyOrder(form)) {
                const Json::Value& f = form["properties"][n];
                const std::string t = f["type"].asString();
                Json::Value k = card(n, f.get("description", n).asString(), f["enum"].isArray() ? "choice" : t == "boolean" ? "confirm" : t == "integer" || t == "number" ? "number" : "text");
                if (f["enum"].isArray()) k["options"] = f["enum"];
                if (f.isMember("default")) k["defaultValue"] = f["default"];
                p["cards"].append(k);
            }
        } else {
            Json::Value k = card("response", c.text, c.options.empty() ? "text" : "choice");
            if (!c.show.empty()) k["message"] = c.show;
            for (const auto& o : c.options) k["options"].append(o);
            if (c.step->hasFallback) k["defaultValue"] = c.step->fallback;
            p["cards"].append(k);
        }
        std::lock_guard<std::mutex> one(askMu_);  // one question at a time
        const Json::Value r = o_.ask(p);
        if (!r.get("success", false).asBool()) {
            // Closed is not answered: the run waits, and can be answered later.
            if (r.get("cancelled", false).asBool()) c.stop->sleep(400);  // a stop takes the card down a moment before it gets here
            a.nobody = r.get("cancelled", false).asBool() && !c.stop->stopped();
            a.error = r.get("timed_out", false).asBool() ? "nobody answered" : r.get("cancelled", false).asBool() ? "the question was closed" : toText(r["error"]);
            a.final = true;
            return a;
        }
        a.ok = true;
        a.value = form.isObject() ? r["results"] : r["results"]["response"];
        if (a.value.isNull() && r["results"].size() == 1) a.value = *r["results"].begin();
        return a;
    }

    Answer workflow(const Call& c) {
        const DefinitionPtr d = findWorkflow(c.target, def_.get());
        if (!d) return Answer::fail("there is no workflow `" + c.target + "`");
        auto host = makeWorkflowHost(d, o_);
        RunOptions o;
        o.input = c.with;
        o.startedBy = "workflow " + def_->name;
        o.under = c.stop;
        o.depth = c.depth + 1;
        o.resume = c.childRun;
        if (!c.childRun.empty()) o.answers = c.answers;
        if (c.forward)
            o.onEvent = [&](const Event& e) { c.forward(e); };
        const RunResult r = runWorkflow(d, *host, o);
        Answer a;
        a.ok = r.ok();
        a.value = r.output;
        a.fields["run"] = r.id;
        a.error = r.error.empty() && !a.ok ? r.status : r.error;
        if (r.status == "waiting") {
            a.nobody = true;
            a.error = r.waitingFor;
            a.fields["options"] = r.waitingOptions;
        }
        a.raw["success"] = a.ok;
        a.raw["outputs"] = Json::Value(Json::objectValue);
        for (const auto& k : r.steps.isObject() ? r.steps.getMemberNames() : Names{}) a.raw["outputs"][k] = plain(r.steps[k]);
        return a;
    }
};

}  // namespace

std::unique_ptr<Host> makeWorkflowHost(DefinitionPtr def, WorkflowHostOptions options) {
    return std::make_unique<AgentHost>(std::move(def), std::move(options));
}

// ── Cards ──

static std::string escaped(const std::string& s) {
    std::string out;
    for (char c : s) out += c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '&' ? "&amp;" : std::string(1, c);
    return out;
}

std::string workflowCard(const Definition& d) {
    std::string out = "<workflow name=\"" + d.name + "\">\n";
    const std::string about = d.summary.empty() ? d.description.substr(0, d.description.find('\n')) : d.summary;
    if (!about.empty()) out += "  <summary>" + escaped(about) + "</summary>\n";
    if (d.input.isObject() && !d.input["properties"].empty()) {
        out += "  <params>\n";
        for (const auto& n : propertyOrder(d.input)) {
            const Json::Value& p = d.input["properties"][n];
            out += "    " + n + ": " + escaped(typeText(p)) + (isRequired(d.input, n) ? "  (required)" : "");
            if (p.isMember("description")) out += "  " + escaped(p["description"].asString());
            out += "\n";
        }
        out += "  </params>\n";
    }
    std::string spine;
    for (const auto& s : d.steps.steps) spine += (spine.empty() ? "" : " → ") + s.id + "(" + verbName(s.verb) + ")";
    out += "  <steps>" + escaped(spine) + "</steps>\n";
    if (!d.output.empty()) {
        std::string names;
        for (const auto& [k, _] : d.output) names += (names.empty() ? "" : ", ") + k;
        out += "  <returns>" + names + "</returns>\n";
    }
    return out + "</workflow>\n";
}

}  // namespace leviathan
