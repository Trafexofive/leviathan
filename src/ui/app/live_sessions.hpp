#pragma once
// The sessions that are open, each with its own agent, worker and bridge.
//
// One of them is in front: its SessionState sits in the shared ShellModel, so
// the pages read and write it as they always did. The others wait in a box of
// their own, where their events keep landing and their timeline keeps being
// saved. Opening another session swaps the two states. Agents and workers never
// notice: they only know their bridge.
//
// Everything here runs on the UI thread, except the body of a worker.

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "src/core/agent.hpp"
#include "src/session/controller.hpp"
#include "src/ui/app/agent_launcher.hpp"
#include "src/ui/app/agent_turn.hpp"
#include "src/ui/app/inkcell_runtime.hpp"
#include "src/ui/bridge/agent_bridge.hpp"
#include "src/ui/chat/prompt_history.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/utils/process.hpp"

namespace leviathan::ui {

class LiveSessions final : public SessionHost {
   public:
    // Each open session holds its transcript and an agent in memory.
    static constexpr size_t kMaxOpen = 8;

    LiveSessions(std::shared_ptr<ShellModel> model, AgentBridge& bridge, Agent& agent,
                 SessionFlushGuard& guard, const InkcellAppConfig& cfg, bool noSession)
        : model_(std::move(model)), wakeFd_(bridge.wakeFd()), guard_(guard),
          cliSandbox_(cfg.sandbox), noSession_(noSession) {
        for (const char* key : {"__TOOL_ANSI__", "__DEBUG_MODE__"}) env_.emplace_back(key, agent.getEnv(key));
        model_->agentRef = std::shared_ptr<Agent>(&agent, [](Agent*) {});
        model_->bridge = std::shared_ptr<AgentBridge>(&bridge, [](AgentBridge*) {});
        model_->live = this;
        front_ = std::make_shared<Open>();
        open_.push_back(front_);
    }

    ~LiveSessions() override {
        shutdown();
        model_->live = nullptr;
    }

    std::vector<LiveRow> list() const override {
        std::vector<LiveRow> out;
        for (const auto& o : open_) {
            const SessionState& st = at(*o);
            if (st.activeSessionId.empty()) continue;
            out.push_back({st.activeSessionId, st.agentName, title(st), stateOf(*o), o == front_, o->unseen, st.failed});
        }
        return out;
    }

    LiveState state(const std::string& id) const override {
        const auto o = find(id);
        return o ? stateOf(*o) : LiveState::None;
    }

    bool show(const std::string& id) override {
        const auto o = find(id);
        if (!o) return false;
        bringForward(o);
        return true;
    }

    bool fresh(const std::string& manifest, std::string& err) override {
        const std::string want = manifest.empty() ? model_->activeManifestPath : manifest;
        const bool same = want == model_->activeManifestPath;
        if (same && blank(*front_)) {
            model_->drain(*model_->bridge);
            model_->rootAgent->clearHistory();
            model_->clearTranscript();
            model_->focusComposer();
            return true;
        }
        if (!makeRoom(err)) return false;
        // A running agent may change its own config, so copy what it started with.
        const AgentConfig* like = !same ? nullptr : front_->busy ? &front_->started : &model_->rootAgent->config();
        auto o = std::make_shared<Open>();
        SessionState& st = o->box;
        st.bridge = std::make_shared<AgentBridge>(wakeFd_);
        std::shared_ptr<Agent> agent = buildAgentFromManifest(want, *st.bridge, err, like, cliSandbox_);
        if (!agent) return false;
        for (const auto& [key, value] : env_)
            if (!value.empty()) agent->setEnv(key, value);
        st.agentRef = agent;
        st.rootAgent = agent.get();
        st.agentName = agent->config().name;
        st.agentModel = agent->config().model;
        st.agentProvider = agent->config().provider;
        st.activeManifestPath = want;
        st.promptHistoryIndex = static_cast<int>(model_->promptHistory.size());
        st.cwd = here();
        open_.push_back(o);
        bringForward(o);
        return true;
    }

    bool stop(const std::string& id) override {
        const auto o = find(id);
        return o && stop(*o);
    }

    std::vector<OpenAgent> agents() override {
        std::vector<OpenAgent> out = {{model_->rootAgent, &at(*front_), true}};
        for (const auto& o : open_)
            if (o != front_) out.push_back({o->box.rootAgent, &o->box, false});
        return out;
    }

    int stopAll() override {
        int n = 0;
        for (const auto& o : open_) n += stop(*o);
        return n;
    }

    void drop(const std::string& id) override {
        const auto o = find(id);
        if (!o || o == front_ || o->busy) return;
        forget(o);
    }

    int running() const {
        return static_cast<int>(std::count_if(open_.begin(), open_.end(), [&](const auto& o) { return isBusy(stateOf(*o)); }));
    }

    // Once a frame: take in what the others said, and start the turns that wait.
    // True when a page that lists sessions has something new to show.
    bool tick() {
        bool news = false;
        for (const auto& o : open_) {
            if (o != front_) news |= takeIn(*o);
            startTurn(*o);
        }
        watchFiles();
        return news;
    }

    // Leaving the app: stop every turn, wait for the workers, save every session.
    void shutdown() {
        if (down_) return;
        down_ = true;
        for (const auto& o : open_) {
            at(*o).bridge->cancelAllAsks();
            if (o->busy) at(*o).rootAgent->requestStop(RunStopKind::Operator);
        }
        for (const auto& o : open_) {
            if (o->worker.joinable()) o->worker.join();
            ShellModel& m = o == front_ ? *model_ : o->box;
            m.drain(*m.bridge);
            save(m);
        }
        session::AsyncUiTimelineWriter::instance().flush();
    }

   private:
    struct Open {
        ShellModel box;       // holds the state while another session is in front
        std::thread worker;
        std::atomic<bool> busy{false};
        AgentConfig started;  // config at the start of the running turn
        std::string dir;      // where the running turn works
        uint64_t trailSeen = 0;
        std::map<const Open*, int> shared;  // what was said about it and another: 1 folder, 2 a file
        bool unseen = false;
        bool stopped = false;  // you stopped it, so its end is no news
        uint64_t used = 0;
        Open() { box.parked = true; }
    };
    using OpenPtr = std::shared_ptr<Open>;

    SessionState& at(Open& o) { return &o == front_.get() ? static_cast<SessionState&>(*model_) : o.box; }
    const SessionState& at(const Open& o) const {
        return &o == front_.get() ? static_cast<const SessionState&>(*model_) : o.box;
    }

    OpenPtr find(const std::string& id) const {
        if (id.empty()) return nullptr;
        for (const auto& o : open_)
            if (at(*o).activeSessionId == id) return o;
        return nullptr;
    }

    LiveState stateOf(const Open& o) const {
        const SessionState& st = at(o);
        if (st.askActive && o.busy) return LiveState::Waiting;
        if (st.running || st.pendingContinue || !st.pendingSubmit.empty()) return LiveState::Running;
        return o.busy ? LiveState::Stopping : LiveState::Idle;
    }

    static std::string here() {
        std::error_code ec;
        return std::filesystem::current_path(ec).string();
    }

    static std::string title(const SessionState& st) {
        for (const auto& row : st.rootRows) {
            if (row.kind != TimelineKind::User) continue;
            return ShellModel::blockOpSnippet(row.body, 60);
        }
        return {};
    }

    // Nothing was said in it yet, so it needs no keeping.
    bool blank(const Open& o) const {
        const SessionState& st = at(o);
        if (o.busy || st.running || !st.pendingSubmit.empty() || st.shellJob || st.analyzeJob) return false;
        if (!st.rootAgent->history().empty()) return false;
        return std::all_of(st.rootRows.begin(), st.rootRows.end(), [](const TimelineRow& r) {
            return r.kind == TimelineKind::Log && r.title == "new session";
        });
    }

    static void swapStates(SessionState& a, SessionState& b) {
        SessionState held = std::move(a);
        a = std::move(b);
        b = std::move(held);
    }

    void bringForward(const OpenPtr& to) {
        if (to == front_) return;
        const OpenPtr from = front_;
        model_->persistUiTimeline();
        model_->cwd = here();
        from->used = ++clock_;
        swapStates(*model_, from->box);
        swapStates(*model_, to->box);
        front_ = to;
        to->unseen = false;
        if (!model_->cwd.empty() && ::chdir(model_->cwd.c_str()) != 0)
            model_->dashboard.flashNotice("its directory is gone: " + model_->cwd);
        session::activeSession().set(model_->activeSessionId, noSession_);
        guard_.rebind(*model_->rootAgent, model_->activeSessionId);
        if (blank(*from) && from->box.composer.value.empty()) {
            if (model_->dashboard.armedSessionId == from->box.activeSessionId) model_->dashboard.armedSessionId.clear();
            forget(from);
        }
        model_->markProjFull();
        model_->forceFullProject_ = true;
        model_->transcriptWrapCache.invalidate();
        model_->transcriptVersion = (versions_ += 1u << 20);  // caches key on it
        model_->rebuildViews();
    }

    bool makeRoom(std::string& err) {
        if (open_.size() < kMaxOpen) return true;
        OpenPtr oldest;
        for (const auto& o : open_) {
            if (o == front_ || stateOf(*o) != LiveState::Idle || o->box.shellJob || o->box.analyzeJob) continue;
            if (!oldest || std::make_pair(o->unseen, o->used) < std::make_pair(oldest->unseen, oldest->used)) oldest = o;
        }
        if (!oldest) {
            err = std::to_string(open_.size()) + " sessions are running. Stop one first";
            return false;
        }
        save(oldest->box);
        forget(oldest);
        return true;
    }

    void save(ShellModel& m) const {
        if (m.activeSessionId.empty() || noSession_ || session::activeSession().isEphemeral()) return;
        m.persistUiTimeline();
        m.rootAgent->saveSession(m.activeSessionId);
    }

    void forget(const OpenPtr& o) {
        if (o->worker.joinable()) o->worker.join();
        open_.erase(std::remove(open_.begin(), open_.end(), o), open_.end());
    }

    bool stop(Open& o) {
        SessionState& st = at(o);
        if (!o.busy && !st.running && st.pendingSubmit.empty()) return false;
        o.stopped = true;
        st.pendingSubmit.clear();
        st.pendingContinue = false;
        st.bridge->cancelAllAsks();
        if (st.askActive) {
            st.askDialog.cancelled = true;
            st.askActive = false;
            (&o == front_.get() ? *model_ : o.box).closeModalFocus("ask");
        }
        st.rootAgent->requestStop(RunStopKind::Operator);
        st.status = "cancelling";
        return true;
    }

    // Events of a session that isn't in front.
    bool takeIn(Open& o) {
        ShellModel& m = o.box;
        m.showThoughts = model_->showThoughts;
        m.showRaw = model_->showRaw;
        m.streamingMode = model_->streamingMode;
        const bool ran = m.running, asked = m.askActive;
        m.drain(*m.bridge);
        // Its question waits for you: no clock runs on a card you can't see.
        if (m.askActive) m.bridge->touchAsk();
        if (m.askActive && !asked) {
            tell(o, "has a question", "warn");
            return true;
        }
        if (ran && !m.running && m.pendingSubmit.empty()) {
            if (!o.stopped) {
                o.unseen = true;
                tell(o, m.failed ? "failed" : "is done", m.failed ? "error" : "info");
            }
            return true;
        }
        return ran != m.running || asked != m.askActive;
    }

    // Two running sessions that write in one folder can undo each other's work.
    // Only said, never prevented: once for the folder, once more for a file.
    void watchFiles() {
        if (!model_->warnSharedFiles) return;
        bool news = false;
        for (const auto& o : open_) {
            const uint64_t v = at(*o).rootAgent->fileTrail().version();
            news |= o->busy && std::exchange(o->trailSeen, v) != v;
        }
        if (!news) return;
        for (size_t i = 0; i < open_.size(); ++i)
            for (size_t j = i + 1; j < open_.size(); ++j) compareFiles(*open_[i], *open_[j]);
    }

    void compareFiles(Open& a, Open& b) {
        int& said = a.shared[&b];
        if (!a.busy || !b.busy || said == 2) return;
        // One inside the other counts as shared: the inner one.
        const std::string inner = a.dir.size() >= b.dir.size() ? a.dir : b.dir;
        const std::string& outer = a.dir.size() >= b.dir.size() ? b.dir : a.dir;
        if (inner.empty() || (inner + "/").rfind(outer == "/" ? outer : outer + "/", 0) != 0) return;
        const auto fa = at(a).rootAgent->fileTrail().files(), fb = at(b).rootAgent->fileTrail().files();
        std::vector<std::string> both;
        std::set_intersection(fa.begin(), fa.end(), fb.begin(), fb.end(), std::back_inserter(both));
        const auto within = [&](const auto& files) {
            return std::any_of(files.begin(), files.end(), [&](const std::string& f) { return f.rfind(inner + "/", 0) == 0; });
        };
        const int level = !both.empty() ? 2 : within(fa) && within(fb) ? 1 : 0;
        if (level <= said) return;
        said = level;
        const std::string what = level == 2 ? " both changed " + std::filesystem::path(both.front()).filename().string()
                                            : " are both changing files in " + std::filesystem::path(inner).filename().string();
        say("files:" + at(a).activeSessionId + at(b).activeSessionId, label(a) + " and " + label(b) + what, "warn");
    }

    void tell(const Open& o, const std::string& what, const std::string& severity) {
        say("live:" + at(o).activeSessionId, label(o) + " " + what, severity);
    }

    std::string label(const Open& o) const {
        std::string name = title(at(o));
        if (name.size() > 32) {
            size_t cut = 32;
            while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) --cut;
            name = name.substr(0, cut) + "…";
        }
        if (name.empty()) name = at(o).agentName;
        return "\"" + name + "\"";
    }

    void say(const std::string& id, const std::string& text, const std::string& severity) {
        model_->dashboard.flashNotice(text, 6000);
        chat::Notification n;
        n.id = id;
        n.source = "session";
        n.severity = severity;
        n.title = text;
        n.lifetimeMs = 6000;
        model_->notificationStack.push(std::move(n));
    }

    void startTurn(Open& o) {
        SessionState& st = at(o);
        if (o.busy || down_ || (!st.pendingContinue && st.pendingSubmit.empty())) return;
        if (o.worker.joinable()) o.worker.join();
        // /continue runs on the history alone: an empty prompt, no YOU row.
        const std::string prompt = std::exchange(st.pendingContinue, false) ? std::string() : st.pendingSubmit;
        st.pendingSubmit.clear();
        Agent& agent = *st.rootAgent;
        if (!prompt.empty()) {
            chat::savePromptHistory(model_->promptHistory);
            // Typed while the last turn wound down, so it isn't on record yet.
            const auto& h = agent.history();
            if (!session::activeSession().isEphemeral() && (h.empty() || h.back() != "User: " + prompt)) {
                agent.seedUserPrompt(prompt);
                agent.saveSession(st.activeSessionId);
            }
        }
        o.started = agent.config();
        o.stopped = false;
        o.shared.clear();
        agent.fileTrail().clear();
        o.busy = true;
        st.bridge->setTurnActive(true);
        st.running = true;
        st.done = st.failed = false;
        st.status = "running";
        st.lastPersistMs = 0;
        const std::string cwd = &o == front_.get() ? here() : st.cwd;
        o.dir = cwd;
        o.worker = std::thread([&busy = o.busy, agentRef = st.agentRef, bridge = st.bridge, prompt,
                                sid = st.activeSessionId, noSession = noSession_, cwd] {
            process::ownWorkingDir(cwd);
            std::atomic<bool> done{false};
            runAgentTurn(*bridge, *agentRef, prompt, sid, noSession, done);
            bridge->setTurnActive(false);
            busy.store(false, std::memory_order_release);
            bridge->wakeNow();
        });
    }

    std::shared_ptr<ShellModel> model_;
    int wakeFd_;
    SessionFlushGuard& guard_;
    sandbox::CliSandbox cliSandbox_;
    bool noSession_;
    std::vector<std::pair<std::string, std::string>> env_;
    std::vector<OpenPtr> open_;
    OpenPtr front_;
    uint64_t clock_ = 0;
    uint64_t versions_ = 0;
    bool down_ = false;
};

}  // namespace leviathan::ui
