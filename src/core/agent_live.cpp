// An agent follows the files it was made of. See agent.hpp, "Following the
// manifest".
//
// A change is looked at in full before anything is touched: every manifest is
// read line by line, every import is found, a changed feed is run once, a new
// provider is built. Only then are the parts swapped, all in one go, at a point
// where nobody reads the agent. What the operator set by hand (a model, a
// temperature, a cap) stays unless the file itself changed that value.

#include <sys/stat.h>

#include <thread>

#include "src/core/agent.hpp"
#include "src/core/agent_harness.hpp"
#include "src/core/agent_run_helpers.hpp"
#include "src/manifest/manifest_loader.hpp"

namespace leviathan {

namespace {

constexpr auto kSettle = std::chrono::milliseconds(80);   // a file this fresh may still be written
constexpr auto kRescan = std::chrono::milliseconds(1000);  // while refused: an import may have appeared

std::mutex g_safePointMu;
Agent::SafePoint g_safePoint;

using Stamp = long long[4];

void stampOf(const std::string& path, Stamp& out) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    out[0] = st.st_mtim.tv_sec;
    out[1] = st.st_mtim.tv_nsec;
    out[2] = st.st_size;
    out[3] = static_cast<long long>(st.st_ino);
}

bool settled(const Stamp& s) {
    if (!s[0]) return true;
    struct timespec now {};
    ::clock_gettime(CLOCK_REALTIME, &now);
    const long long ms = (now.tv_sec - s[0]) * 1000 + (now.tv_nsec - s[1]) / 1000000;
    return ms < 0 || ms >= kSettle.count();
}

std::string brief(std::string v) {
    for (char& c : v)
        if (c == '\n') c = ' ';
    if (v.size() > 32) v = v.substr(0, 31) + "…";
    return v.empty() ? "unset" : v;
}

// A manifest as `path → value`, and a list as the set of its items.
void flatten(const ManifestYaml::Node& n, const std::string& at, std::map<std::string, std::string>& values,
             std::map<std::string, std::set<std::string>>& lists) {
    if (n.shape == ManifestYaml::Shape::List) {
        auto& items = lists[at];
        for (const auto& c : n.children)
            items.insert(c.children.empty() && c.key.empty() ? c.value : feeds::Feed::compact(yamlNodeToJsonValue(c)));
        return;
    }
    if (n.children.empty()) {
        values[at] = n.value;
        return;
    }
    for (const auto& c : n.children) flatten(c, at.empty() ? c.key : at + "." + c.key, values, lists);
}

// What differs between two versions of an agent.yml, in words.
std::vector<std::string> differences(const std::string& before, const std::string& after) {
    std::map<std::string, std::string> v[2];
    std::map<std::string, std::set<std::string>> l[2];
    flatten(ManifestYaml::parse(before), "", v[0], l[0]);
    flatten(ManifestYaml::parse(after), "", v[1], l[1]);
    std::vector<std::string> out;
    auto leaf = [](const std::string& path) {
        const auto dot = path.rfind('.');
        return dot == std::string::npos ? path : path.substr(dot + 1);
    };
    std::set<std::string> keys;
    for (const auto& side : v)
        for (const auto& [k, _] : side) keys.insert(k);
    bool sandbox = false;
    for (const auto& k : keys) {
        const std::string a = v[0].count(k) ? v[0][k] : "", b = v[1].count(k) ? v[1][k] : "";
        if (a == b) continue;
        if (k.rfind("sandbox", 0) == 0) sandbox = true;
        else out.push_back(leaf(k) + " " + brief(a) + " → " + brief(b));
    }
    keys.clear();
    for (const auto& side : l)
        for (const auto& [k, _] : side) keys.insert(k);
    for (const auto& k : keys) {
        if (k.rfind("sandbox", 0) == 0) {
            sandbox = sandbox || l[0][k] != l[1][k];
            continue;
        }
        std::string one = leaf(k);
        if (k.rfind("import.", 0) == 0 && one.size() > 1 && one.back() == 's') one.pop_back();
        for (const auto& item : l[1][k])
            if (!l[0][k].count(item)) out.push_back("+ " + one + " " + brief(item));
        for (const auto& item : l[0][k])
            if (!l[1][k].count(item)) out.push_back("− " + one + " " + brief(item));
    }
    if (sandbox) out.push_back("sandbox: from the next start");
    return out;
}

// What a change to one of the other files is called.
std::string edited(const std::string& path, const AgentConfig& cfg, const ManifestLoader::Scan& scan) {
    if (path == cfg.systemPromptPath) return "system prompt";
    if (path == cfg.harnessPath) return "harness prompt";
    if (path == cfg.personaPath) return "persona";
    if (path == cfg.userPath) return "operator context";
    for (const auto& m : scan.modules)
        if (m.path == path) return m.kind + " " + (m.kind == "skill" ? m.name : std::filesystem::path(path).stem() == m.kind
                                                       ? std::filesystem::path(path).parent_path().filename().string()
                                                       : std::filesystem::path(path).stem().string());
    return std::filesystem::path(path).filename().string();
}

// The file changed a value only if it says something else than when it was
// loaded; otherwise what runs now stays, whoever set it.
void keepOverrides(AgentConfig& fresh, const AgentConfig& loaded, const AgentConfig& live) {
    auto keep = [&](auto field) {
        if (live.*field != loaded.*field && fresh.*field == loaded.*field) fresh.*field = live.*field;
    };
    if (fresh.provider == loaded.provider && fresh.model == loaded.model) {
        fresh.provider = live.provider;
        fresh.model = live.model;
    }
    keep(&AgentConfig::temperature);
    keep(&AgentConfig::maxTokens);
    keep(&AgentConfig::thinkingLevel);
    keep(&AgentConfig::iterationCap);
    keep(&AgentConfig::maxCostUsd);
    keep(&AgentConfig::actionTimeoutSec);
    keep(&AgentConfig::harnessPath);
    keep(&AgentConfig::systemPromptPath);
    keep(&AgentConfig::systemPromptText);
    keep(&AgentConfig::personaPath);
    keep(&AgentConfig::userPath);
    if (fresh.rewrite.enabled == loaded.rewrite.enabled) fresh.rewrite.enabled = live.rewrite.enabled;
    auto trim = [](const AgentConfig& c) {
        return std::make_tuple(c.trim.enabled, c.trim.filterEnabled, c.trim.tailCap);
    };
    if (trim(live) != trim(loaded) && trim(fresh) == trim(loaded)) fresh.trim = live.trim;
    auto compact = [](const AgentConfig& c) { return std::make_pair(c.compaction.enabled, c.compaction.profile); };
    if (compact(live) != compact(loaded) && compact(fresh) == compact(loaded)) fresh.compaction = live.compaction;
}

}  // namespace

std::string Agent::ManifestNews::line() const {
    std::string out;
    if (state == ManifestPoll::Refused) {
        for (const auto& i : issues)
            if (i.error) {
                out = i.str();
                break;
            }
        const auto n = std::count_if(issues.begin(), issues.end(), [](const auto& i) { return i.error; });
        if (n > 1) out += " (+" + std::to_string(n - 1) + " more)";
        return out;
    }
    size_t n = 0;
    for (const auto& c : changes) {
        if (++n > 5) return out + ", +" + std::to_string(changes.size() - 5) + " more";
        out += (out.empty() ? "" : ", ") + c;
    }
    return out;
}

void Agent::setSafePoint(SafePoint f) {
    std::lock_guard<std::mutex> lock(g_safePointMu);
    g_safePoint = std::move(f);
}

Agent::ManifestNews Agent::manifestNews() const {
    std::lock_guard<std::mutex> lock(newsMu_);
    return news_;
}

bool Agent::takeManifestNews(ManifestNews& out) {
    std::lock_guard<std::mutex> lock(newsMu_);
    if (news_.seq == newsTaken_) return false;
    newsTaken_ = news_.seq;
    out = news_;
    return true;
}

bool Agent::manifestGood(const std::string& path, std::string& text) const {
    // Not worth waiting for: whoever holds it may be waiting for this thread.
    std::unique_lock<std::mutex> lock(liveMu_, std::try_to_lock);
    if (!lock.owns_lock()) return false;
    const auto it = followed_.find(path);
    if (it == followed_.end()) return false;
    text = it->second.text;
    return true;
}

void Agent::followManifest(bool whole) {
    std::lock_guard<std::mutex> lock(liveMu_);
    if (config_.manifestPath.empty()) return;
    followWhole_ = whole;
    const auto scan = ManifestLoader::scan(config_.manifestPath, whole);
    knownIssues_ = scan.issues;
    followed_.clear();
    refused_.clear();
    auto files = scan.files;
    // A prompt that was given on the command line counts like one in the file.
    for (const auto& p : {config_.harnessPath, config_.systemPromptPath, config_.personaPath, config_.userPath})
        if (!p.empty()) files.push_back(p);
    for (const auto& path : files) {
        auto& f = followed_[path];
        stampOf(path, f.stamp);
        f.text = ManifestCheck::slurp(path);
    }
    ManifestLoader::Overhear quiet;
    try {
        loaded_ = ManifestLoader::loadAgentConfig(config_.manifestPath);
        following_ = true;
    } catch (const std::exception&) {
        following_ = false;
    }
}

bool Agent::keepSubAgent(const std::string& manifestPath) {
    for (const auto& [name, child] : subAgents_)
        if (child->config().manifestPath == manifestPath) {
            keptSubAgents_.insert(name);
            return true;
        }
    return false;
}

Agent::ManifestPoll Agent::refuse(std::vector<ManifestIssue> why) {
    std::lock_guard<std::mutex> lock(newsMu_);
    if (news_.state != ManifestPoll::Refused || news_.issues != why) {
        news_.state = ManifestPoll::Refused;
        news_.issues = std::move(why);
        news_.changes.clear();
        ++news_.seq;
    }
    return ManifestPoll::Refused;
}

Agent::ManifestPoll Agent::pollManifest(bool settle, bool force) {
    std::unique_lock<std::mutex> lock(liveMu_, std::try_to_lock);
    if (!lock.owns_lock() || !following_) return ManifestPoll::Same;
    if (!settle && !force && prompting_ > 0) return ManifestPoll::Same;
    const auto now = std::chrono::steady_clock::now();

    // Has a file moved since it was last run, or last turned down?
    const bool wasRefused = news_.state == ManifestPoll::Refused;
    std::map<std::string, Followed> disk;
    bool moved = false, fresh = false;
    for (const auto& [path, f] : followed_) {
        auto& d = disk[path];
        stampOf(path, d.stamp);
        const auto r = refused_.find(path);
        const auto& last = wasRefused && r != refused_.end() ? r->second : f;
        if (std::equal(std::begin(d.stamp), std::end(d.stamp), std::begin(last.stamp))) continue;
        moved = true;
        if (!settled(d.stamp)) fresh = true;
    }
    if (!moved && !force && !(wasRefused && now - lastScan_ >= kRescan)) return ManifestPoll::Same;
    if (fresh) {
        if (!settle && !force) return ManifestPoll::Waiting;
        std::this_thread::sleep_for(kSettle);
        for (auto& [path, d] : disk) stampOf(path, d.stamp);
    }
    // An engine that stands in for the failed one goes back first.
    if (fallbackSwappedThisTurn_ && !force) return ManifestPoll::Waiting;
    lastScan_ = now;

    bool same = true;
    for (auto& [path, d] : disk) {
        d.text = ManifestCheck::slurp(path);
        same = same && d.text == followed_[path].text;
    }
    if (same && !force) {  // touched, or put back
        followed_ = std::move(disk);
        refused_.clear();
        if (wasRefused) {
            std::lock_guard<std::mutex> tell(newsMu_);
            news_ = {news_.seq + 1, ManifestPoll::Same, {}, {}};
        }
        return ManifestPoll::Same;
    }
    refused_ = disk;
    auto why = applyManifest();
    if (why.empty()) return ManifestPoll::Applied;
    if (why.front().text.empty()) return ManifestPoll::Waiting;  // no safe point just now
    return refuse(std::move(why));
}

// Called with liveMu_ held. Empty: the files on disk run now.
std::vector<ManifestIssue> Agent::applyManifest() {
    const std::string path = config_.manifestPath;
    const auto scan = ManifestLoader::scan(path, followWhole_);
    std::vector<ManifestIssue> why;
    for (const auto& i : scan.issues)
        if (i.error && std::find(knownIssues_.begin(), knownIssues_.end(), i) == knownIssues_.end()) why.push_back(i);
    if (!why.empty()) return why;

    ManifestLoader::Overhear said;
    auto& engine = feeds::FeedEngine::instance();
    const auto lineOf = [&](std::initializer_list<const char*> keys) {
        const auto root = ManifestYaml::parse(ManifestCheck::slurp(path));
        const ManifestYaml::Node* n = &root;
        int line = 0;
        for (const char* k : keys) {
            if (!(n = ManifestYaml::find(*n, k))) break;
            line = n->line;
        }
        return line;
    };

    // Try out what can still fail.
    std::vector<feeds::FeedEngine::Draft> drafts;
    for (const auto& m : scan.modules)
        if (m.kind == "feed" && !m.path.empty() && engine.changedOnDisk(m.path)) {
            auto d = engine.draftFeedManifest(m.path, m.with);
            if (!d.mr.success) return {{m.path, 0, d.mr.error, true}};
            drafts.push_back(std::move(d));
        }
    AgentConfig next;
    const AgentConfig old = config_;
    AgentConfig fromFile;
    try {
        fromFile = ManifestLoader::loadAgentConfig(path);
        next = fromFile;
        ManifestLoader::loadEnv(path, next);
    } catch (const std::exception& e) {
        return {{path, 0, std::string("does not load: ") + e.what(), true}};
    }
    next.manifestPath = old.manifestPath;
    if (next.manifestDir.empty()) next.manifestDir = old.manifestDir;
    keepOverrides(next, loaded_, old);
    LlmProviderPtr engineNow = provider_;
    if (provider_ && next.provider != old.provider) {
        try {
            engineNow = providers::createProvider(next.provider, next.model);
        } catch (const std::exception&) {
            engineNow = nullptr;
        }
        if (!engineNow)
            return {{path, lineOf({"cognitive_engine", "primary", "provider"}), "no provider called " + next.provider, true}};
    }
    std::vector<std::string> looked;
    next.harnessPath = findHarnessPath(next.harnessPath, looked);
    if (next.harnessPath.empty()) return {{path, lineOf({"context", "harness"}), "no harness prompt", true}};
    std::string harness;
    {
        std::istringstream in(ManifestCheck::slurp(next.harnessPath));
        for (std::string l; std::getline(in, l);) harness += "    " + l + "\n";
    }
    const auto text = [](const std::string& p) { return p.empty() ? std::string() : ManifestCheck::slurp(p); };
    const std::string system = next.systemPromptText.empty() ? text(next.systemPromptPath) : next.systemPromptText;
    const std::string persona = text(next.personaPath), user = text(next.userPath);

    // The names of what changed, before the old text goes.
    std::map<std::string, Followed> files;
    std::vector<std::string> changes;
    auto paths = scan.files;
    for (const auto& p : {next.harnessPath, next.systemPromptPath, next.personaPath, next.userPath})
        if (!p.empty()) paths.push_back(p);
    for (const auto& p : paths) {
        if (files.count(p)) continue;
        auto& f = files[p];
        stampOf(p, f.stamp);
        f.text = ManifestCheck::slurp(p);
        const auto was = followed_.find(p);
        if (was == followed_.end() || was->second.text == f.text) continue;
        if (p == path) {
            for (auto& d : differences(was->second.text, f.text)) changes.push_back(std::move(d));
        } else {
            changes.push_back(edited(p, next, scan) + " edited");
        }
    }

    std::string failed;
    const auto swap = [&] {
        ManifestLoader::Overhear here;  // this may be the interface's thread
        const auto tools = tools_;
        const auto feedsWas = feeds_, relicsWas = relics_;
        const auto children = subAgents_;
        const auto env = env_;
        const std::string was[] = {systemPrompt_, personaText_, userText_, harnessText_};
        const auto provider = provider_;
        try {
            for (auto& d : drafts) engine.commit(std::move(d), true);
            for (const auto& m : scan.modules) {
                if (m.path.empty()) continue;
                const auto f = followed_.find(m.path);
                if (f == followed_.end() || f->second.text == files[m.path].text) continue;
                if (m.kind == "relic")
                    relics::Reliquary::instance().reloadDockerRelic(std::filesystem::path(m.path).parent_path().string());
                else if (m.kind == "workflow")
                    workflows::WorkflowEngine::instance().reload(m.path);
            }
            config_ = next;
            systemPrompt_ = system;
            personaText_ = persona;
            userText_ = user;
            harnessText_ = harness;
            for (const auto& [k, v] : next.environment) env_[k] = v;
            if (engineNow) {
                provider_ = engineNow;
                provider_->setModel(config_.model);
                provider_->setTemperature(config_.temperature);
                provider_->setMaxTokens(config_.maxTokens > 0 ? config_.maxTokens : provider_->getMaxTokens());
                provider_->setThinkingLevel(config_.thinkingLevel);
                provider_->setTopP(config_.topP);
                provider_->setTopK(config_.topK);
                provider_->setPresencePenalty(config_.presencePenalty);
                provider_->setFrequencyPenalty(config_.frequencyPenalty);
                provider_->setStreamStallTimeoutSec(config_.streamStallTimeoutSec);
                if (!lastCacheKey_.empty()) provider_->setPromptCacheKey(lastCacheKey_);
                if (retryHandler_) provider_->setRetryCallback(retryHandler_);
                if (silenceTerminal_) provider_->setQuietLogs(true);
                applyProviderRetryPolicy(config_.primaryRetry);
            }
            tools_.clear();
            relics_.clear();
            feeds_.clear();
            engine.offer(feedsWas);
            keptSubAgents_.clear();
            ManifestLoader::wireOwn(path, *this);
            if (followWhole_) {
                ManifestLoader::loadSubAgents(path, *this, config_.provider);
                for (auto it = subAgents_.begin(); it != subAgents_.end();)
                    it = children.count(it->first) && !keptSubAgents_.count(it->first) ? subAgents_.erase(it) : std::next(it);
                setEnv("__WORKFLOW_XML__", ManifestLoader::loadWorkflows(path));
            }
            for (const auto& name : disabledBuiltins_) tools_.erase(name);
            std::set<std::string> gone;
            for (const auto& name : feedsWas)
                if (!feeds_.count(name)) gone.insert(name);
            engine.release(gone);
            said.lines.insert(said.lines.end(), here.lines.begin(), here.lines.end());
        } catch (const std::exception& e) {
            failed = e.what();
            config_ = old;
            systemPrompt_ = was[0];
            personaText_ = was[1];
            userText_ = was[2];
            harnessText_ = was[3];
            provider_ = provider;
            if (provider_) provider_->setModel(config_.model);
            tools_ = tools;
            feeds_ = feedsWas;
            relics_ = relicsWas;
            subAgents_ = children;
            env_ = env;
        }
    };
    SafePoint at;
    {
        std::lock_guard<std::mutex> g(g_safePointMu);
        at = g_safePoint;
    }
    if (at) {
        if (!at(swap)) return {{path, 0, "", true}};
    } else {
        swap();
    }
    if (!failed.empty()) return {{path, 0, failed, true}};

    knownIssues_ = scan.issues;
    for (const auto& l : said.lines) knownIssues_.push_back({path, 0, l, false});
    followed_ = std::move(files);
    refused_.clear();
    loaded_ = std::move(fromFile);
    std::lock_guard<std::mutex> tell(newsMu_);
    news_ = {news_.seq + 1, ManifestPoll::Applied, std::move(changes), {}};
    for (const auto& i : scan.issues)
        if (!i.error) news_.issues.push_back(i);
    return {};
}

void Agent::pollSubAgents() {
    for (const auto& [name, child] : subAgents_) {
        std::mutex* mu = nullptr;
        {
            std::lock_guard<std::mutex> lock(subAgentMuMapMu_);
            auto& slot = subAgentRunMus_[name];
            if (!slot) slot = std::make_unique<std::mutex>();
            mu = slot.get();
        }
        std::unique_lock<std::mutex> lock(*mu, std::try_to_lock);
        if (lock.owns_lock()) child->pollManifest();  // a running one looks for itself
    }
}

// The agent's own way to ask for it: answers in the same turn.
Json::Value Agent::manifestReload(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    r["success"] = false;
    if (config_.manifestPath.empty()) {
        r["error"] = "no active manifest path";
        return r;
    }
    {
        std::lock_guard<std::mutex> lock(liveMu_);
        following_ = true;  // an agent built by hand has not been following
    }
    if (params.get("backup", false).asBool()) checkpointManifest("pre-reload", r);
    const auto poll = pollManifest(true, true);
    const auto news = manifestNews();
    if (poll != ManifestPoll::Applied) {
        r["error"] = "validation failed; previous live state kept: " +
                     (poll == ManifestPoll::Refused ? news.line() : std::string("busy, try again"));
        for (const auto& i : news.issues) {
            Json::Value e;
            e["file"] = i.file;
            e["line"] = i.line;
            e["text"] = i.text;
            r["issues"].append(e);
        }
        return r;
    }
    r["success"] = true;
    r["manifest"] = config_.manifestPath;
    r["provider"] = config_.provider;
    r["model"] = config_.model;
    r["tools"] = static_cast<int>(tools_.size());
    r["tool_names"] = Json::Value(Json::arrayValue);
    for (const auto& kv : tools_) r["tool_names"].append(kv.first);
    r["subagents"] = static_cast<int>(subAgents_.size());
    r["thinking_level"] = config_.thinkingLevel;
    r["iteration_cap"] = config_.iterationCap;
    r["runtime_mode"] = config_.runtimeMode;
    r["changes"] = Json::Value(Json::arrayValue);
    for (const auto& c : news.changes) r["changes"].append(c);
    for (const auto& i : news.issues) r["warnings"].append(i.str());
    return r;
}

}  // namespace leviathan
