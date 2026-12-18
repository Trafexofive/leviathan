// =============================================================================
// agent-lib-LEVIATHAN — HTTP REST Server Implementation
// =============================================================================

#include "server.hpp"

#include <json/json.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <map>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "../providers/factory.hpp"
#include "../providers/generic_openai.hpp"

namespace leviathan::server {

namespace {

constexpr const char* kServerVersion = "3.1.0";

bool constantTimeEquals(const std::string& a, const std::string& b) {
    // Constant-time for equal-length tokens; still scans full max length.
    const size_t n = std::max(a.size(), b.size());
    unsigned char diff = static_cast<unsigned char>(a.size() != b.size());
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
        unsigned char cb = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
        diff |= static_cast<unsigned char>(ca ^ cb);
    }
    return diff == 0;
}

std::vector<std::string> splitOrigins(const std::string& raw) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : raw) {
        if (c == ',' || c == ';') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else if (!std::isspace(static_cast<unsigned char>(c))) {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// Real-time SSE pump: agent prompt runs on a detached worker, tokens are
// queued as SSE frames and consumed by httplib's chunked content provider
// (no whole-response buffering). Disconnect aborts/requestStops the turn.
class SseStream {
   public:
    void push(std::string s) {
        std::lock_guard<std::mutex> lk(mu_);
        if (aborted_ || done_) return;
        constexpr size_t kMaxQueuedBytes = 4 * 1024 * 1024;
        if (queuedBytes_ + s.size() > kMaxQueuedBytes) {
            ++dropped_;
            return;
        }
        queuedBytes_ += s.size();
        q_.push_back(std::move(s));
        cv_.notify_all();
    }
    void finish() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            done_ = true;
        }
        cv_.notify_all();
    }
    void abort() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            aborted_ = true;
            q_.clear();
            queuedBytes_ = 0;
        }
        cv_.notify_all();
    }
    bool aborted() const {
        std::lock_guard<std::mutex> lk(mu_);
        return aborted_;
    }
    // Blocks until a chunk is available or the stream ends. Returns false at
    // end/abort; finished=true marks normal end.
    bool next(std::string& out, bool& finished) {
        std::unique_lock<std::mutex> lk(mu_);
        cv_.wait(lk, [&] { return aborted_ || !q_.empty() || done_; });
        if (aborted_) {
            finished = false;
            return false;
        }
        if (q_.empty()) {
            finished = done_;
            return false;
        }
        out = std::move(q_.front());
        q_.pop_front();
        queuedBytes_ -= out.size();
        finished = false;
        return true;
    }
    size_t dropped() const {
        std::lock_guard<std::mutex> lk(mu_);
        return dropped_;
    }

   private:
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::string> q_;
    size_t queuedBytes_ = 0;
    size_t dropped_ = 0;
    bool done_ = false;
    bool aborted_ = false;
};

using SsePtr = std::shared_ptr<SseStream>;

struct WsTurnTracker {
    std::mutex m;
    bool disconnected = false;
    std::map<std::string, Agent*> active;  // sid -> running agent
};

void installSseProvider(httplib::Response& res, const SsePtr& ch,
                        std::function<void()> onAbort = {}) {
    res.set_chunked_content_provider(
        "text/event-stream",
        [ch](size_t /*offset*/, httplib::DataSink& sink) -> bool {
            for (;;) {
                std::string chunk;
                bool finished = false;
                if (!ch->next(chunk, finished)) {
                    return finished;  // true=normal end, false=aborted
                }
                if (!sink.write(chunk.data(), chunk.size())) {
                    ch->abort();
                    return false;  // client disconnected
                }
            }
        },
        [ch, onAbort](bool success) {
            if (!success || ch->aborted()) {
                ch->abort();
                if (onAbort) onAbort();
            }
            ch->finish();
        });
}

}  // namespace

LeviathanServer::LeviathanServer(ServerConfig cfg) : cfg_(std::move(cfg)) {
    setupRoutes();
}

LeviathanServer::~LeviathanServer() {
    stop();
}

// ═══════════════════════════════════════════════════════════════════════
// Route Setup
// ═══════════════════════════════════════════════════════════════════════

void LeviathanServer::setupRoutes() {
    // Body/frame caps (defense against pre-auth memory DoS).
    if (cfg_.maxBodyBytes > 0)
        svr_.set_payload_max_length(cfg_.maxBodyBytes);
    // Wildcard CORS is a footgun: only honor it behind an explicit unsafe
    // opt-in env. Otherwise ignore '*' and require explicit origins.
    bool allowWildcardCors = false;
    if (const char* w = std::getenv("LEVIATHAN_CORS_ALLOW_WILDCARD")) {
        allowWildcardCors = (std::string(w) == "1" || std::string(w) == "true" ||
                             std::string(w) == "yes");
    }
    // Extra CORS allowlist origins from env (comma/semicolon-separated).
    if (const char* envOrigins = std::getenv("LEVIATHAN_CORS_ORIGINS")) {
        for (auto& o : splitOrigins(envOrigins)) {
            if (o == "*" && !allowWildcardCors) {
                std::cerr << "[LEVIATHAN] CORS: wildcard '*' ignored "
                             "(set LEVIATHAN_CORS_ALLOW_WILDCARD=1 to opt in)\n";
                continue;
            }
            cfg_.corsAllowOrigins.push_back(o);
        }
    }

    auto originAllowed = [this, allowWildcardCors](const std::string& origin) -> bool {
        if (origin.empty() || !cfg_.cors) return false;
        for (const auto& a : cfg_.corsAllowOrigins) {
            if (a == "*") {
                if (allowWildcardCors) return true;
                continue;
            }
            if (a == origin) return true;
        }
        return false;
    };
    auto applyCorsHeaders = [&](const httplib::Request& req, httplib::Response& res) {
        std::string origin = req.get_header_value("Origin");
        if (!origin.empty() && originAllowed(origin)) {
            res.set_header("Access-Control-Allow-Origin", origin);
            res.set_header("Vary", "Origin");
            res.set_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
            res.set_header("Access-Control-Allow-Headers",
                           "Content-Type, Authorization, X-Api-Key, X-Provider, X-Session-Id");
        }
    };
    svr_.Options(".*", [&](const httplib::Request& req, httplib::Response& res) {
        applyCorsHeaders(req, res);
        std::string origin = req.get_header_value("Origin");
        if (!origin.empty() && !originAllowed(origin)) {
            res.status = 403;
            res.set_content("{\"error\":\"origin not allowed\"}", "application/json");
            return;
        }
        res.status = 204;
    });

    // Auth middleware (constant-time bearer token compare + browser-origin gate).
    auto checkAuth = [this, &originAllowed, &applyCorsHeaders](const httplib::Request& req,
                                                               httplib::Response& res) -> bool {
        // Never let a browser page from an untrusted origin drive the API,
        // even on loopback with apiKey empty (CSRF/CORS RCE class).
        std::string origin = req.get_header_value("Origin");
        if (!origin.empty()) {
            if (!originAllowed(origin)) {
                res.status = 403;
                res.set_content("{\"error\":\"origin not allowed\"}", "application/json");
                return false;
            }
            applyCorsHeaders(req, res);
        }
        if (cfg_.apiKey.empty())
            return true;
        auto auth = req.get_header_value("Authorization");
        if (constantTimeEquals(auth, "Bearer " + cfg_.apiKey))
            return true;
        if (constantTimeEquals(req.get_header_value("X-Api-Key"), cfg_.apiKey))
            return true;
        res.status = 401;
        res.set_content("{\"error\":\"unauthorized\"}", "application/json");
        return false;
    };

    // ── Health ──
    svr_.Get("/health", [](const httplib::Request&, httplib::Response& res) {
        Json::Value h;
        h["status"] = "ok";
        h["version"] = std::string("leviathan-") + kServerVersion;
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), h), "application/json");
    });

    // ── Create agent ──
    svr_.Post("/api/v1/agents", [this, checkAuth](const httplib::Request& req,
                                                  httplib::Response& res) {
        if (!checkAuth(req, res))
            return;

        Json::Value body;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(req.body);
        if (!Json::parseFromStream(reader, ss, &body, &errs)) {
            res.status = 400;
            res.set_content("{\"error\":\"invalid json\"}", "application/json");
            return;
        }

        AgentConfig acfg;
        acfg.name = body.get("name", "agent").asString();
        acfg.provider = body.get("provider", "subq").asString();
        acfg.model = body.get("model", "subq-savant-1.4").asString();
        if (body.isMember("temperature"))
            acfg.temperature = body["temperature"].asDouble();
        if (body.isMember("max_tokens"))
            acfg.maxTokens = body["max_tokens"].asInt();
        if (body.isMember("system_prompt"))
            acfg.systemPromptPath = body["system_prompt"].asString();

        std::string id = createAgent(acfg.name, acfg);

        Json::Value resp;
        resp["id"] = id;
        resp["name"] = acfg.name;
        resp["provider"] = acfg.provider;
        resp["model"] = acfg.model;

        res.set_content(Json::writeString(Json::StreamWriterBuilder(), resp), "application/json");
    });

    // ── List agents ──
    svr_.Get("/api/v1/agents", [this, checkAuth](const httplib::Request& req,
                                                 httplib::Response& res) {
        if (!checkAuth(req, res))
            return;
        Json::Value arr(Json::arrayValue);
        for (auto& id : listAgents())
            arr.append(id);
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), arr), "application/json");
    });

    // ── Prompt handler shared by agents + sessions (non-stream / SSE) ──
    auto doPrompt = [this](const std::string& agentId, const httplib::Request& req,
                           httplib::Response& res, bool stream) {
        Json::Value body;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(req.body);
        if (!Json::parseFromStream(reader, ss, &body, &errs)) {
            res.status = 400;
            res.set_content(stream ? "data: {\"error\":\"invalid json\"}\n\n"
                                   : "{\"error\":\"invalid json\"}",
                            stream ? "text/event-stream" : "application/json");
            return;
        }
        std::string prompt = body.get("prompt", body.get("text", "")).asString();
        std::string sessionId = body.get("session_id", "").asString();
        auto inst = getInstance(agentId);
        Agent* agent = inst && inst->agent ? inst->agent.get() : nullptr;
        if (!inst || !agent) {
            res.status = 404;
            res.set_content(stream ? "data: {\"error\":\"session not found\"}\n\n"
                                   : "{\"error\":\"session not found\"}",
                            stream ? "text/event-stream" : "application/json");
            return;
        }
        if (inst->busy.exchange(true)) {
            res.status = 429;
            res.set_content(stream ? "data: {\"error\":\"session busy\"}\n\n"
                                   : "{\"error\":\"session busy\"}",
                            stream ? "text/event-stream" : "application/json");
            return;
        }
        try {
            if (stream) {
                auto ch = std::make_shared<SseStream>();
                res.set_header("Cache-Control", "no-cache");
                res.set_header("Connection", "keep-alive");
                // Disconnect/abort cancels the turn (requestStop); normal
                // completion lets the worker finish and reset busy.
                installSseProvider(res, ch, [inst, agent]() {
                    if (agent) agent->requestStop(RunStopKind::Operator);
                });
                std::thread([this, ch, inst, agent, prompt, sessionId]() {
                    std::string fullResponse;
                    try {
                        agent->prompt(
                            prompt,
                            [&](const std::string& token, bool isFinal) {
                                if (isFinal || ch->aborted()) return;
                                if (fullResponse.size() < 8 * 1024 * 1024)
                                    fullResponse += token;
                                Json::Value ev;
                                ev["type"] = "token";
                                ev["content"] = token;
                                ch->push("data: " +
                                         Json::writeString(Json::StreamWriterBuilder(), ev) +
                                         "\n\n");
                            },
                            sessionId);
                        if (!ch->aborted()) {
                            Json::Value done;
                            done["type"] = "done";
                            done["response"] = fullResponse;
                            ch->push("data: " +
                                     Json::writeString(Json::StreamWriterBuilder(), done) + "\n\n");
                        }
                    } catch (const std::exception& e) {
                        if (!ch->aborted()) {
                            Json::Value ev;
                            ev["error"] = e.what();
                            ch->push("data: " +
                                     Json::writeString(Json::StreamWriterBuilder(), ev) + "\n\n");
                        }
                    }
                    ch->finish();
                    if (inst) inst->busy.store(false);
                }).detach();
                return;
            } else {
                std::string result = agent->prompt(prompt, sessionId);
                Json::Value resp;
                resp["response"] = result;
                res.set_content(Json::writeString(Json::StreamWriterBuilder(), resp),
                                "application/json");
            }
        } catch (const std::exception& e) {
            inst->busy = false;
            res.status = 500;
            Json::Value err;
            err["error"] = e.what();
            if (stream) res.set_content("data: " + Json::writeString(Json::StreamWriterBuilder(), err) + "\n\n", "text/event-stream");
            else res.set_content(Json::writeString(Json::StreamWriterBuilder(), err), "application/json");
            return;
        }
        inst->busy = false;
    };

    // ── Agents (legacy) prompt endpoints ──
    svr_.Post("/api/v1/agents/([^/]+)/prompt", [this, checkAuth, doPrompt](const httplib::Request& req,
                                                                           httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        doPrompt(req.matches[1], req, res, false);
    });
    svr_.Post("/api/v1/agents/([^/]+)/stream", [this, checkAuth, doPrompt](const httplib::Request& req,
                                                                           httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        doPrompt(req.matches[1], req, res, true);
    });

    // ── OpenAI-compatible /v1/chat/completions (ephemeral or X-Session-Id) ──
    svr_.Post("/v1/chat/completions", [this, checkAuth](const httplib::Request& req,
                                                        httplib::Response& res) {
        if (!checkAuth(req, res)) return;

        Json::Value body;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(req.body);
        if (!Json::parseFromStream(reader, ss, &body, &errs)) {
            res.status = 400;
            res.set_content("{\"error\":\"invalid json\"}", "application/json");
            return;
        }
        std::string model = body.get("model", "subq-savant-1.4").asString();
        std::string provider = body.get("provider", req.get_header_value("X-Provider")).asString();
        if (provider.empty()) {
            if (const char* e = std::getenv("LEVIATHAN_SERVER_PROVIDER"); e && e[0])
                provider = e;
        }
        if (provider.empty()) {
            auto slash = model.find('/');
            provider = slash != std::string::npos ? model.substr(0, slash) : "subq";
        }
        std::string prompt;
        if (body.isMember("messages") && body["messages"].isArray()) {
            // Preserve the full conversation; previously only the last user
            // message survived (silent context drop). Single user message stays
            // raw for compatibility.
            const auto& msgs = body["messages"];
            std::vector<std::pair<std::string, std::string>> convo;
            for (const auto& m : msgs) {
                std::string role = m.get("role", "user").asString();
                std::string content;
                if (m.isMember("content")) {
                    if (m["content"].isString()) content = m["content"].asString();
                    else if (m["content"].isArray()) {
                        for (const auto& part : m["content"])
                            if (part.isObject() && part.get("text", "").isString())
                                content += part["text"].asString();
                    }
                }
                convo.push_back({role, content});
            }
            size_t userCount = 0;
            for (const auto& [r, c] : convo)
                if (r == "user") ++userCount;
            if (convo.size() == 1 && convo[0].first == "user") {
                prompt = convo[0].second;
            } else {
                std::ostringstream os;
                os << "Conversation transcript (preserve all roles/context):\n";
                for (const auto& [r, c] : convo) {
                    os << "[[" << r << "]]\n" << c << "\n\n";
                }
                os << "Respond as the assistant to the final user message.";
                prompt = os.str();
            }
        }
        if (prompt.empty()) prompt = body.get("prompt", "Hello").asString();
        bool stream = body.get("stream", false).asBool();

        std::string sessionHeader = req.get_header_value("X-Session-Id");
        std::unique_ptr<Agent> ephemeral;
        AgentConfig acfg;
        acfg.name = "openai-compat";
        acfg.provider = provider;
        acfg.model = model;
        if (body.isMember("temperature")) acfg.temperature = body["temperature"].asDouble();
        if (body.isMember("max_tokens")) acfg.maxTokens = body["max_tokens"].asInt();
        static std::atomic<unsigned long long> chatcmplSeq{0};
        std::string reqId = "chatcmpl-lev-" +
                            std::to_string(static_cast<unsigned long long>(
                                std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count())) +
                            "-" + std::to_string(chatcmplSeq.fetch_add(1, std::memory_order_relaxed));
        std::shared_ptr<AgentInstance> sessionInst;
        Agent* agent = nullptr;
        if (!sessionHeader.empty()) {
            sessionInst = getInstance(sessionHeader);
            if (sessionInst && sessionInst->agent)
                agent = sessionInst->agent.get();
        }
        if (sessionInst) {
            if (sessionInst->busy.exchange(true)) {
                res.status = 429;
                res.set_content("{\"error\":\"session busy\"}", "application/json");
                return;
            }
        }
        const long long prePromptTokens = agent ? agent->sessionPromptTokens() : 0;
        const long long preCompletionTokens = agent ? agent->sessionCompletionTokens() : 0;
        struct BusyReset {
            std::shared_ptr<AgentInstance> inst;
            bool active = false;
            ~BusyReset() { if (active && inst) inst->busy.store(false); }
            void disarm() { active = false; }
        } busyReset{sessionInst, sessionInst != nullptr};
        if (!agent) {
            auto prov = providers::createProvider(provider, model);
            if (!prov) {
                res.status = 400;
                Json::Value e;
                e["error"] = "unknown provider/model";
                e["provider"] = provider;
                e["model"] = model;
                res.set_content(Json::writeString(Json::StreamWriterBuilder(), e), "application/json");
                return;
            }
            ephemeral = std::make_unique<Agent>(acfg, prov);
            agent = ephemeral.get();
        }
        if (stream) {
            // Keep both ephemeral and session agents alive for the detached
            // worker + response releaser; convert ownership before spawning.
            std::shared_ptr<Agent> keepAgent =
                ephemeral ? std::shared_ptr<Agent>(ephemeral.release())
                          : std::shared_ptr<Agent>(agent, [](Agent*) {});
            auto keepInst = sessionInst;
            if (keepInst) busyReset.disarm();  // worker resets busy at end
            auto ch = std::make_shared<SseStream>();
            res.set_header("Cache-Control", "no-cache");
            res.set_header("Connection", "keep-alive");
            installSseProvider(res, ch, [keepInst, keepAgent]() {
                if (keepAgent) keepAgent->requestStop(RunStopKind::Operator);
            });
            int64_t firstTs = std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
            std::thread([ch, keepInst, keepAgent, prompt, reqId, model, firstTs]() {
                try {
                    keepAgent->prompt(prompt, [&](const std::string& token, bool isFinal) {
                        if (isFinal || ch->aborted()) return;
                        Json::Value chunk;
                        chunk["id"] = reqId;
                        chunk["object"] = "chat.completion.chunk";
                        chunk["created"] = static_cast<Json::Int64>(firstTs);
                        chunk["model"] = model;
                        Json::Value choice;
                        choice["index"] = 0;
                        Json::Value delta;
                        delta["content"] = token;
                        choice["delta"] = delta;
                        choice["finish_reason"] = Json::Value::null;
                        chunk["choices"].append(choice);
                        ch->push("data: " +
                                 Json::writeString(Json::StreamWriterBuilder(), chunk) + "\n\n");
                    });
                    if (!ch->aborted()) ch->push("data: [DONE]\n\n");
                } catch (const std::exception& e) {
                    if (!ch->aborted()) {
                        Json::Value err;
                        err["error"] = e.what();
                        ch->push("data: " +
                                 Json::writeString(Json::StreamWriterBuilder(), err) + "\n\n");
                    }
                }
                ch->finish();
                if (keepInst) keepInst->busy.store(false);
            }).detach();
            return;
        } else {
            std::string result = agent->prompt(prompt);
            Json::Value resp;
            resp["id"] = reqId;
            resp["object"] = "chat.completion";
            resp["model"] = model;
            Json::Value choice;
            Json::Value msg;
            msg["role"] = "assistant";
            msg["content"] = result;
            choice["message"] = msg;
            choice["index"] = 0;
            choice["finish_reason"] = "stop";
            resp["choices"].append(choice);
            Json::Value usage;
            // Per-request delta from session counters (not fake prompt=0).
            const long long pt = std::max(0LL, agent->sessionPromptTokens() - prePromptTokens);
            const long long ct = std::max(0LL, agent->sessionCompletionTokens() - preCompletionTokens);
            usage["prompt_tokens"] = static_cast<Json::Int64>(pt);
            usage["completion_tokens"] = static_cast<Json::Int64>(ct);
            usage["total_tokens"] = static_cast<Json::Int64>(pt + ct);
            resp["usage"] = usage;
            res.set_content(Json::writeString(Json::StreamWriterBuilder(), resp), "application/json");
        }
    });

    // ── Delete agent ──
    svr_.Delete("/api/v1/agents/([^/]+)",
                [this, checkAuth](const httplib::Request& req, httplib::Response& res) {
                    if (!checkAuth(req, res))
                        return;
                    std::string agentId = req.matches[1];
                    auto inst = getInstance(agentId);
                    if (!inst) {
                        res.status = 404;
                        res.set_content("{\"error\":\"not found\"}", "application/json");
                        return;
                    }
                    if (inst->busy.load()) {
                        res.status = 409;
                        res.set_content("{\"error\":\"session busy\"}", "application/json");
                        return;
                    }
                    if (removeAgent(agentId)) {
                        res.set_content("{\"status\":\"deleted\"}", "application/json");
                    } else {
                        res.status = 409;
                        res.set_content("{\"error\":\"busy\"}", "application/json");
                    }
                });

    // ── List providers ──
    svr_.Get("/api/v1/providers", [this, checkAuth](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        Json::Value arr(Json::arrayValue);
        for (const auto& p : providers::availableProviders()) arr.append(p);
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), arr), "application/json");
    });
    // ── WebSocket S1: hello/welcome, attach+since replay, async prompt
    //    worker, bounded per-session queue, steer/cancel, request_id
    //    idempotency (session-scoped), and safe multi-subscriber fan-out.
    svr_.WebSocket("/ws/v1", [this, &originAllowed](const httplib::Request& req,
                                                    httplib::ws::WebSocket& ws) {
        auto sink = std::make_shared<WsSink>();
        sink->bind(&ws);
        std::string wsOrigin = req.get_header_value("Origin");
        if (!wsOrigin.empty() && !originAllowed(wsOrigin)) {
            // Browser cross-origin WebSocket rejected (CSRF/RCE class).
            Json::Value e;
            e["v"] = 1;
            e["type"] = "error";
            e["code"] = "origin_not_allowed";
            e["message"] = "origin not allowed";
            sink->send(Json::writeString(Json::StreamWriterBuilder(), e));
            return;
        }
        auto writeJson = [sink](const Json::Value& v) {
            sink->send(Json::writeString(Json::StreamWriterBuilder(), v));
        };
        auto sendErr = [&writeJson](const std::string& code, const std::string& message) {
            Json::Value e;
            e["v"] = 1;
            e["type"] = "error";
            e["code"] = code;
            e["message"] = message;
            writeJson(e);
        };
        auto headerAuth = [&]() {
            if (cfg_.apiKey.empty()) return true;
            return constantTimeEquals(req.get_header_value("Authorization"),
                                      "Bearer " + cfg_.apiKey) ||
                   constantTimeEquals(req.get_header_value("X-Api-Key"), cfg_.apiKey);
        };
        bool authed = headerAuth();
        std::vector<std::thread> workers;
        std::map<std::string, uint64_t> mySubs;
        auto turnTracker = std::make_shared<WsTurnTracker>();
        std::set<std::string> myPromptSids;
        auto ensureSub = [&](const std::string& sid) {
            if (mySubs.count(sid)) return;
            uint64_t id = addWsSubscriber(sid, [sink](const std::string& line) {
                sink->send(line);
            });
            mySubs[sid] = id;
        };
        std::string msg;
        auto nowMs = []() {
            return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::system_clock::now().time_since_epoch())
                                            .count());
        };
        auto storeIdem = [&](const std::string& key, const std::string& frame) {
            std::lock_guard<std::mutex> il(wsIdempMtx_);
            const int64_t now = nowMs();
            // TTL prune + bounded LRU-ish cap.
            for (auto it = wsIdemp_.begin(); it != wsIdemp_.end();) {
                if (now - it->second.second > 10 * 60 * 1000) it = wsIdemp_.erase(it);
                else ++it;
            }
            if (wsIdemp_.size() >= 512) {
                auto oldest = wsIdemp_.begin();
                for (auto it = wsIdemp_.begin(); it != wsIdemp_.end(); ++it)
                    if (it->second.second < oldest->second.second) oldest = it;
                wsIdemp_.erase(oldest);
            }
            wsIdemp_[key] = {frame, now};
        };
        while (true) {
            int rr = static_cast<int>(ws.read(msg));
            if (rr == 0) break;      // closed / fail
            if (rr == 3) continue;   // read timeout
            if (rr != 1) continue;   // binary ignored
            if (cfg_.maxWsFrameBytes > 0 && msg.size() > cfg_.maxWsFrameBytes) {
                sendErr("frame_too_large", "websocket frame exceeds limit");
                break;
            }
            Json::Value in;
            {
                Json::CharReaderBuilder rb;
                std::string errs;
                std::istringstream ss(msg);
                if (!Json::parseFromStream(rb, ss, &in, &errs) || !in.isObject()) {
                    sendErr("bad_json", "frame is not a JSON object");
                    continue;
                }
            }
            const std::string type = in.get("type", "").asString();
            if (type == "hello") {
                if (!authed && cfg_.apiKey.empty()) authed = true;
                if (!authed && in.isMember("token"))
                    authed = constantTimeEquals(in["token"].asString(), cfg_.apiKey);
                if (!authed) {
                    sendErr("unauthorized", "hello token required");
                    continue;
                }
                Json::Value w;
                w["v"] = 1;
                w["type"] = "welcome";
                w["version"] = std::string("leviathan-") + kServerVersion;
                w["node"] = cfg_.host + ":" + std::to_string(cfg_.port);
                w["session_api"] = "s1-rest-ws";
                w["methods"] = Json::Value(Json::arrayValue);
                for (const char* m : {"hello", "attach", "detach", "prompt", "steer",
                                      "cancel", "ping"})
                    w["methods"].append(m);
                writeJson(w);
                continue;
            }
            if (type == "ping") {
                Json::Value p;
                p["v"] = 1;
                p["type"] = "pong";
                p["ts"] = static_cast<Json::Int64>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
                writeJson(p);
                continue;
            }
            if (!authed) {
                sendErr("unauthorized", "send hello with token first");
                continue;
            }
            if (type == "attach") {
                const std::string sid = in.get("session", "").asString();
                auto inst = getInstance(sid);
                if (!inst) {
                    sendErr("session_not_found", "no such session: " + sid);
                    continue;
                }
                uint64_t since = in.get("since", 0).asUInt64();
                std::vector<std::string> replay;
                uint64_t head = 0;
                {
                    std::lock_guard<std::mutex> wl(inst->wsMtx);
                    head = inst->wsSeq;
                    for (const auto& ev : inst->wsLog) {
                        Json::Value tmp;
                        Json::CharReaderBuilder rb;
                        std::string errs;
                        std::istringstream ss(ev);
                        if (Json::parseFromStream(rb, ss, &tmp, &errs) &&
                            tmp.isMember("seq") && tmp["seq"].asUInt64() > since)
                            replay.push_back(ev);
                    }
                }
                Json::Value a;
                a["v"] = 1;
                a["type"] = "attached";
                a["session"] = sid;
                a["seq"] = static_cast<Json::UInt64>(head);
                a["replayed"] = static_cast<Json::UInt>(replay.size());
                writeJson(a);
                for (const auto& ev : replay) sink->send(ev);
                ensureSub(sid);
                continue;
            }
            if (type == "snapshot") {
                const std::string sid = in.get("session", "").asString();
                Json::Value s;
                s["v"] = 1;
                s["type"] = "snapshot";
                s["session"] = sid;
                auto inst = getInstance(sid);
                if (!inst || !inst->agent) {
                    s["success"] = false;
                    s["error"] = "session_not_found";
                    writeJson(s);
                    continue;
                }
                s["success"] = true;
                s["name"] = inst->name;
                s["busy"] = inst->busy.load();
                s["ws_running"] = inst->wsRunning.load();
                {
                    std::lock_guard<std::mutex> wl(inst->wsMtx);
                    s["seq"] = static_cast<Json::UInt64>(inst->wsSeq);
                    s["queue_depth"] = static_cast<Json::UInt>(inst->wsQueue.size());
                    Json::Value q(Json::arrayValue);
                    for (const auto& t : inst->wsQueue) q.append(t.turn);
                    s["queue_turns"] = q;
                    s["log_tail"] = static_cast<Json::UInt>(inst->wsLog.size());
                }
                s["provider"] = inst->agent->config().provider;
                s["model"] = inst->agent->config().model;
                s["tokens"] = static_cast<Json::Int64>(inst->agent->sessionTotalTokens());
                s["cost_usd"] = inst->agent->sessionCostUsd();
                s["history"] = static_cast<Json::UInt64>(inst->agent->history().size());
                writeJson(s);
                continue;
            }
            if (type == "detach") {
                const std::string sid = in.get("session", "").asString();
                auto sit = mySubs.find(sid);
                if (sit != mySubs.end()) {
                    removeWsSubscriber(sid, sit->second);
                    mySubs.erase(sit);
                }
                Json::Value d;
                d["v"] = 1;
                d["type"] = "ack";
                d["detached"] = true;
                d["session"] = sid;
                writeJson(d);
                continue;
            }
            if (type == "prompt") {
                const std::string sid = in.get("session", "").asString();
                const std::string prompt = in.get("text", in.get("prompt", "")).asString();
                const std::string reqId = in.get("request_id", "").asString();
                if (prompt.empty()) {
                    sendErr("empty_prompt", "prompt text required");
                    continue;
                }
                auto inst = getInstance(sid);
                if (!inst || !inst->agent) {
                    sendErr("session_not_found", "no such session: " + sid);
                    continue;
                }
                // Idempotency is scoped to (session, request_id): length-prefix
                // session so arbitrary request_id bytes cannot collide across
                // sessions. TTL/cap pruning lives in storeIdem.
                const std::string idemKey =
                    std::to_string(sid.size()) + ":" + sid + reqId;
                if (!reqId.empty()) {
                    bool found = false;
                    std::string cached;
                    {
                        std::lock_guard<std::mutex> il(wsIdempMtx_);
                        auto hit = wsIdemp_.find(idemKey);
                        if (hit != wsIdemp_.end()) {
                            const int64_t now = nowMs();
                            if (now - hit->second.second <= 10 * 60 * 1000) {
                                cached = hit->second.first;
                                found = true;
                            } else {
                                wsIdemp_.erase(hit);
                            }
                        }
                    }
                    if (found) {
                        sink->send(cached);
                        continue;
                    }
                }
                std::string turn = "ws-t" + std::to_string(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
                bool startNow = false, nonWsBusy = false, queueFull = false;
                int queuePos = 0;
                {
                    // Claim/queue atomically under wsMtx. Use atomic exchange
                    // (same primitive as REST/OpenAI paths) so REST-vs-WS busy
                    // claim cannot race into two concurrent turns.
                    std::lock_guard<std::mutex> wl(inst->wsMtx);
                    if (!inst->busy.exchange(true)) {
                        inst->wsRunning.store(true);
                        startNow = true;
                    } else if (inst->wsRunning.load()) {
                        if (inst->wsQueue.size() >= 8) {
                            queueFull = true;
                        } else {
                            inst->wsQueue.push_back({prompt, turn});
                            queuePos = static_cast<int>(inst->wsQueue.size());
                        }
                    } else {
                        nonWsBusy = true;
                    }
                }
                if (!startNow) {
                    if (queueFull) sendErr("queue_full", "session prompt queue is full (cap 8)");
                    else if (nonWsBusy) sendErr("session_busy", "session has a non-WS running turn");
                    else {
                        // Queued: ensure the submitting socket receives events
                        // when its turn runs (even without an explicit attach).
                        ensureSub(sid);
                        Json::Value ack;
                        ack["v"] = 1;
                        ack["type"] = "ack";
                        ack["request_id"] = reqId;
                        ack["session"] = sid;
                        ack["turn_id"] = turn;
                        ack["accepted"] = true;
                        ack["queued"] = true;
                        ack["position"] = queuePos;
                        const std::string ackStr =
                            Json::writeString(Json::StreamWriterBuilder(), ack);
                        if (!reqId.empty()) storeIdem(idemKey, ackStr);
                        sink->send(ackStr);
                    }
                    continue;
                }
                ensureSub(sid);
                myPromptSids.insert(sid);
                Json::Value ack;
                ack["v"] = 1;
                ack["type"] = "ack";
                ack["request_id"] = reqId;
                ack["session"] = sid;
                ack["turn_id"] = turn;
                ack["accepted"] = true;
                ack["queued"] = false;
                const std::string ackStr = Json::writeString(Json::StreamWriterBuilder(), ack);
                if (!reqId.empty()) storeIdem(idemKey, ackStr);
                sink->send(ackStr);
                workers.emplace_back([this, inst, sid, turn, prompt, turnTracker]() {
                    Agent* agent = inst->agent.get();
                    if (!agent) {
                        std::lock_guard<std::mutex> wl(inst->wsMtx);
                        inst->busy.store(false);
                        inst->wsRunning.store(false);
                        return;
                    }
                    std::string curPrompt = prompt;
                    std::string curTurn = turn;
                    while (true) {
                        bool disc = false;
                        {
                            std::lock_guard<std::mutex> tl(turnTracker->m);
                            disc = turnTracker->disconnected;
                            if (!disc) turnTracker->active[sid] = agent;
                        }
                        if (disc) {
                            std::lock_guard<std::mutex> wl(inst->wsMtx);
                            inst->wsQueue.clear();
                            inst->busy.store(false);
                            inst->wsRunning.store(false);
                            break;
                        }
                        auto emit = [&](const char* kind, const Json::Value& data) {
                            uint64_t seq;
                            {
                                std::lock_guard<std::mutex> wl(inst->wsMtx);
                                seq = ++inst->wsSeq;
                            }
                            Json::Value env;
                            env["v"] = 1;
                            env["type"] = "event";
                            env["session"] = sid;
                            env["seq"] = static_cast<Json::UInt64>(seq);
                            env["turn"] = curTurn;
                            env["ts"] = static_cast<Json::Int64>(
                                std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch()).count());
                            env["kind"] = kind;
                            env["data"] = data;
                            const std::string line =
                                Json::writeString(Json::StreamWriterBuilder(), env);
                            {
                                std::lock_guard<std::mutex> wl(inst->wsMtx);
                                inst->wsLog.push_back(line);
                                if (inst->wsLog.size() > 256) inst->wsLog.pop_front();
                            }
                            broadcastWsEvent(sid, line, 0);
                        };
                        Json::Value started;
                        started["text"] = curPrompt;
                        started["chan"] = "prompt";
                        emit("turn_started", started);
                        std::string full;
                        try {
                            agent->prompt(curPrompt, [&](const std::string& tok, bool isFinal) {
                                if (isFinal || tok.empty()) return;
                                full += tok;
                                Json::Value td;
                                td["text"] = tok;
                                td["chan"] = "content";
                                emit("token", td);
                            });
                        } catch (const std::exception& e) {
                            Json::Value ed;
                            ed["error"] = e.what();
                            emit("error", ed);
                        }
                        Json::Value fd;
                        fd["reason"] = "stop";
                        fd["response"] = full;
                        fd["usage"] = Json::Value(Json::objectValue);
                        fd["usage"]["total_tokens"] =
                            static_cast<Json::Int64>(agent->sessionTotalTokens());
                        emit("turn_finished", fd);
                        bool disconnected = false;
                        {
                            std::lock_guard<std::mutex> tl(turnTracker->m);
                            turnTracker->active.erase(sid);
                            disconnected = turnTracker->disconnected;
                        }
                        QueuedWsTurn next;
                        bool hasNext = false;
                        {
                            std::lock_guard<std::mutex> wl(inst->wsMtx);
                            if (!disconnected && !inst->wsQueue.empty()) {
                                next = std::move(inst->wsQueue.front());
                                inst->wsQueue.pop_front();
                                hasNext = true;
                            } else {
                                inst->wsQueue.clear();
                                inst->busy.store(false);
                                inst->wsRunning.store(false);
                            }
                        }
                        if (!hasNext) break;
                        curPrompt = std::move(next.text);
                        curTurn = std::move(next.turn);
                    }
                });
                continue;
            }
            if (type == "steer") {
                const std::string sid = in.get("session", "").asString();
                const std::string text = in.get("text", "").asString();
                if (text.empty()) {
                    sendErr("empty_steer", "steer text required");
                    continue;
                }
                auto inst = getInstance(sid);
                if (!inst || !inst->agent) {
                    sendErr("session_not_found", "no such session: " + sid);
                    continue;
                }
                inst->agent->queueSteer(text);
                Json::Value a;
                a["v"] = 1;
                a["type"] = "ack";
                a["session"] = sid;
                a["steered"] = true;
                writeJson(a);
                continue;
            }
            if (type == "cancel") {
                const std::string sid = in.get("session", "").asString();
                auto inst = getInstance(sid);
                if (!inst || !inst->agent) {
                    sendErr("session_not_found", "no such session: " + sid);
                    continue;
                }
                inst->agent->requestStop(RunStopKind::Operator);
                Json::Value a;
                a["v"] = 1;
                a["type"] = "ack";
                a["session"] = sid;
                a["cancelled"] = true;
                writeJson(a);
                continue;
            }
            sendErr("unknown_type", "unknown frame type: " + type);
        }
        // Close the hole before joining workers: any late worker/subscriber
        // send becomes a harmless no-op, then we can safely let ws die.
        sink->close();
        // Client disconnected: stop active WS turns and drop queued prompts for
        // sessions this socket drove (EVAL2-SERVER-006). Worker threads still
        // join, but the prompt aborts promptly instead of burning to completion.
        {
            std::vector<std::pair<std::string, Agent*>> active;
            {
                std::lock_guard<std::mutex> tl(turnTracker->m);
                turnTracker->disconnected = true;
                for (const auto& [sid, ag] : turnTracker->active) active.push_back({sid, ag});
            }
            for (const auto& [sid, ag] : active)
                if (ag) ag->requestStop(RunStopKind::Operator);
            for (const auto& sid : myPromptSids) {
                auto inst = getInstance(sid);
                if (!inst) continue;
                std::lock_guard<std::mutex> wl(inst->wsMtx);
                inst->wsQueue.clear();
            }
        }
        for (auto& w : workers)
            if (w.joinable()) w.join();
        for (const auto& [sid, subId] : mySubs) removeWsSubscriber(sid, subId);
        mySubs.clear();
    });

    // ── Node capability manifest (S1 handshake surface) ──
    svr_.Get("/api/v1/self", [this, checkAuth](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        static const auto boot = std::chrono::steady_clock::now();
        Json::Value v;
        v["node"] = cfg_.host + ":" + std::to_string(cfg_.port);
        v["version"] = std::string("leviathan-") + kServerVersion;
        v["uptime_s"] = static_cast<Json::Int64>(std::chrono::duration_cast<std::chrono::seconds>(
                                                      std::chrono::steady_clock::now() - boot)
                                                      .count());
        v["methods"] = Json::Value(Json::arrayValue);
        for (const char* m : {"rest", "sse", "openai-compat", "session-api"})
            v["methods"].append(m);
        Json::Value provs(Json::arrayValue);
        for (const auto& p : providers::availableProviders()) provs.append(p);
        v["providers"] = provs;
        v["limits"]["queue_per_session"] = 8;
        v["auth"] = cfg_.apiKey.empty() ? "loopback-open" : "bearer";
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), v), "application/json");
    });

    // ── S1 session API backed by agent instances (REST; WS actor next) ──
    svr_.Get("/api/v1/sessions", [this, checkAuth](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        Json::Value arr(Json::arrayValue);
        std::lock_guard<std::mutex> lock(agentsMtx_);
        for (const auto& [id, inst] : agents_) {
            Json::Value o;
            o["id"] = id;
            o["name"] = inst->name;
            o["busy"] = inst->busy.load();
            o["provider"] = inst->agent ? inst->agent->config().provider : "";
            o["model"] = inst->agent ? inst->agent->config().model : "";
            arr.append(o);
        }
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), arr), "application/json");
    });
    svr_.Post("/api/v1/sessions", [this, checkAuth](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        Json::Value body;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(req.body);
        if (!req.body.empty() && !Json::parseFromStream(reader, ss, &body, &errs)) {
            res.status = 400;
            res.set_content("{\"error\":\"invalid json\"}", "application/json");
            return;
        }
        AgentConfig acfg;
        acfg.name = body.get("name", "session").asString();
        acfg.provider = body.get("provider", "subq").asString();
        acfg.model = body.get("model", "subq-savant-1.4").asString();
        if (body.isMember("temperature")) acfg.temperature = body["temperature"].asDouble();
        if (body.isMember("max_tokens")) acfg.maxTokens = body["max_tokens"].asInt();
        std::string id = createAgent(acfg.name, acfg);
        Json::Value resp;
        resp["id"] = id;
        resp["name"] = acfg.name;
        resp["provider"] = acfg.provider;
        resp["model"] = acfg.model;
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), resp), "application/json");
    });
    svr_.Get("/api/v1/sessions/([^/]+)", [this, checkAuth](const httplib::Request& req,
                                                          httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(agentsMtx_);
        auto it = agents_.find(req.matches[1]);
        if (it == agents_.end()) {
            res.status = 404;
            res.set_content("{\"error\":\"session not found\"}", "application/json");
            return;
        }
        Json::Value o;
        o["id"] = it->first;
        o["name"] = it->second->name;
        o["busy"] = it->second->busy.load();
        o["ws_running"] = it->second->wsRunning.load();
        {
            std::lock_guard<std::mutex> wl(it->second->wsMtx);
            o["queue_depth"] = static_cast<Json::UInt>(it->second->wsQueue.size());
            o["seq"] = static_cast<Json::UInt64>(it->second->wsSeq);
        }
        o["provider"] = it->second->agent ? it->second->agent->config().provider : "";
        o["model"] = it->second->agent ? it->second->agent->config().model : "";
        if (it->second->agent) {
            o["tokens"] = static_cast<Json::Int64>(it->second->agent->sessionTotalTokens());
            o["cost_usd"] = it->second->agent->sessionCostUsd();
            o["history"] = static_cast<Json::UInt64>(it->second->agent->history().size());
        }
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), o), "application/json");
    });
    svr_.Get("/api/v1/sessions/([^/]+)/snapshot", [this, checkAuth](const httplib::Request& req,
                                                                  httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        auto inst = getInstance(req.matches[1]);
        if (!inst || !inst->agent) {
            res.status = 404;
            res.set_content("{\"error\":\"session not found\"}", "application/json");
            return;
        }
        Json::Value o;
        o["id"] = inst->id;
        o["name"] = inst->name;
        o["busy"] = inst->busy.load();
        o["ws_running"] = inst->wsRunning.load();
        {
            std::lock_guard<std::mutex> wl(inst->wsMtx);
            o["queue_depth"] = static_cast<Json::UInt>(inst->wsQueue.size());
            o["seq"] = static_cast<Json::UInt64>(inst->wsSeq);
            Json::Value q(Json::arrayValue);
            for (const auto& t : inst->wsQueue) q.append(t.turn);
            o["queue_turns"] = q;
        }
        o["provider"] = inst->agent->config().provider;
        o["model"] = inst->agent->config().model;
        o["tokens"] = static_cast<Json::Int64>(inst->agent->sessionTotalTokens());
        o["cost_usd"] = inst->agent->sessionCostUsd();
        o["history"] = static_cast<Json::UInt64>(inst->agent->history().size());
        res.set_content(Json::writeString(Json::StreamWriterBuilder(), o), "application/json");
    });
    svr_.Delete("/api/v1/sessions/([^/]+)", [this, checkAuth](const httplib::Request& req,
                                                             httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        const std::string sid = req.matches[1];
        auto inst = getInstance(sid);
        if (!inst) {
            res.status = 404;
            res.set_content("{\"error\":\"session not found\"}", "application/json");
            return;
        }
        if (!removeAgent(sid)) {
            res.status = 409;
            res.set_content("{\"error\":\"session busy\"}", "application/json");
            return;
        }
        res.set_content("{\"status\":\"deleted\"}", "application/json");
    });
    svr_.Post("/api/v1/sessions/([^/]+)/prompt", [this, checkAuth, doPrompt](const httplib::Request& req,
                                                                            httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        doPrompt(req.matches[1], req, res, false);
    });
    svr_.Post("/api/v1/sessions/([^/]+)/stream", [this, checkAuth, doPrompt](const httplib::Request& req,
                                                                            httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        doPrompt(req.matches[1], req, res, true);
    });
    svr_.Post("/api/v1/sessions/([^/]+)/cancel", [this, checkAuth](const httplib::Request& req,
                                                                  httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        auto inst = getInstance(req.matches[1]);
        if (!inst || !inst->agent) {
            res.status = 404;
            res.set_content("{\"error\":\"session not found\"}", "application/json");
            return;
        }
        inst->agent->requestStop(RunStopKind::Operator);
        res.set_content("{\"status\":\"cancelled\"}", "application/json");
    });

}

// ═══════════════════════════════════════════════════════════════════════
// Agent Management
// ═══════════════════════════════════════════════════════════════════════

uint64_t LeviathanServer::addWsSubscriber(
    const std::string& session, std::function<void(const std::string&)> send) {
    std::lock_guard<std::mutex> lock(wsSubMtx_);
    uint64_t id = ++wsSubNext_;
    wsSubs_[session].push_back(WsSubscriber{id, std::move(send)});
    return id;
}

void LeviathanServer::removeWsSubscriber(const std::string& session, uint64_t id) {
    std::lock_guard<std::mutex> lock(wsSubMtx_);
    auto it = wsSubs_.find(session);
    if (it == wsSubs_.end()) return;
    auto& v = it->second;
    v.erase(std::remove_if(v.begin(), v.end(),
                           [id](const WsSubscriber& s) { return s.id == id; }),
            v.end());
    if (v.empty()) wsSubs_.erase(it);
}

void LeviathanServer::broadcastWsEvent(const std::string& session, const std::string& line,
                                       uint64_t excludeId) {
    // Copy callbacks under lock, invoke outside (a send may close a dead peer).
    std::vector<WsSubscriber> targets;
    {
        std::lock_guard<std::mutex> lock(wsSubMtx_);
        auto it = wsSubs_.find(session);
        if (it != wsSubs_.end()) {
            targets.reserve(it->second.size());
            for (const auto& s : it->second)
                if (s.id != excludeId) targets.push_back(s);
        }
    }
    for (auto& s : targets) {
        if (s.send) s.send(line);
    }
}

std::string LeviathanServer::createAgent(const std::string& name, AgentConfig agentCfg) {
    std::lock_guard<std::mutex> lock(agentsMtx_);
    std::string id = name + "-" + std::to_string(++agentCounter_);

    auto prov = providers::createProvider(agentCfg.provider, agentCfg.model);
    if (!prov) {
        agentCfg.provider = "subq";
        if (agentCfg.model.empty()) agentCfg.model = "subq-savant-1.4";
        prov = providers::createProvider(agentCfg.provider, agentCfg.model);
    }

    auto inst = std::make_shared<AgentInstance>();
    inst->id = id;
    inst->name = name;
    inst->provider = prov;
    inst->agent = std::make_unique<Agent>(agentCfg, prov);

    agents_[id] = std::move(inst);
    return id;
}

bool LeviathanServer::removeAgent(const std::string& id) {
    std::lock_guard<std::mutex> lock(agentsMtx_);
    auto it = agents_.find(id);
    if (it == agents_.end()) return false;
    // A WS/REST turn worker holds the AgentInstance pointer; deleting a busy
    // session would dangle it. Clients must cancel/await completion first.
    if (it->second->busy.load()) return false;
    agents_.erase(it);
    return true;
}

std::vector<std::string> LeviathanServer::listAgents() const {
    std::lock_guard<std::mutex> lock(agentsMtx_);
    std::vector<std::string> ids;
    for (auto& [id, _] : agents_)
        ids.push_back(id);
    return ids;
}

Agent* LeviathanServer::getAgent(const std::string& id) {
    auto inst = getInstance(id);
    return inst && inst->agent ? inst->agent.get() : nullptr;
}

std::shared_ptr<LeviathanServer::AgentInstance> LeviathanServer::getInstance(const std::string& id) {
    std::lock_guard<std::mutex> lock(agentsMtx_);
    auto it = agents_.find(id);
    return (it != agents_.end()) ? it->second : nullptr;
}

// ═══════════════════════════════════════════════════════════════════════
// Start / Stop
// ═══════════════════════════════════════════════════════════════════════

void LeviathanServer::start() {
    if (cfg_.apiKey.empty() && cfg_.host != "127.0.0.1" && cfg_.host != "localhost" &&
        cfg_.host != "::1") {
        std::cerr << "[LEVIATHAN] refusing non-loopback bind without API key\n";
        running_ = false;
        return;
    }
    running_ = true;
    std::cout << "[LEVIATHAN] Server listening on " << cfg_.host << ":" << cfg_.port << "\n";
    svr_.listen(cfg_.host.c_str(), cfg_.port);
}

void LeviathanServer::stop() {
    running_ = false;
    svr_.stop();
}

}  // namespace leviathan::server
