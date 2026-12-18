#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — HTTP REST Server
// Wraps Agent instances behind a REST API (OpenAI-compatible /chat/completions)
// =============================================================================

#include <httplib.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "../core/agent.hpp"

namespace leviathan::server {

struct QueuedWsTurn {
    std::string text;
    std::string turn;
};

// Safe per-connection sink: WS handler owns ws on its stack; worker threads
// and subscriber fan-out hold a shared_ptr<WsSink>. close() blocks until any
// in-flight send completes and prevents any later send from touching ws.
struct WsSink {
    std::mutex mu;
    httplib::ws::WebSocket* ws = nullptr;
    bool closed = false;
    void bind(httplib::ws::WebSocket* w) {
        std::lock_guard<std::mutex> lock(mu);
        ws = w;
        closed = false;
    }
    bool send(const std::string& data) {
        std::lock_guard<std::mutex> lock(mu);
        if (closed || !ws) return false;
        return ws->send(data);
    }
    void close() {
        std::lock_guard<std::mutex> lock(mu);
        closed = true;
        ws = nullptr;
    }
};

struct ServerConfig {
    std::string host = "0.0.0.0";
    int port = 8080;
    int threads = 4;
    std::string apiKey;  // empty = no auth (loopback only)
    bool cors = true;
    // Explicit browser origins allowed to call this API cross-origin.
    // Empty = no cross-origin headers / browser-origin requests rejected.
    // "*" explicitly opts into wildcard (discouraged; never combine with
    // empty apiKey unless you accept browser RCE risk).
    std::vector<std::string> corsAllowOrigins;
    size_t maxBodyBytes = 4 * 1024 * 1024;   // REST JSON body cap
    size_t maxWsFrameBytes = 512 * 1024;     // WS frame cap
};

class LeviathanServer {
   public:
    explicit LeviathanServer(ServerConfig cfg);
    ~LeviathanServer();

    // Start the server (blocking)
    void start();

    // Stop the server
    void stop();

    // Agent management
    std::string createAgent(const std::string& name, AgentConfig agentCfg);
    bool removeAgent(const std::string& id);
    std::vector<std::string> listAgents() const;
    Agent* getAgent(const std::string& id);

   private:
    void setupRoutes();

    ServerConfig cfg_;
    httplib::Server svr_;
    std::atomic<bool> running_{false};

    struct AgentInstance {
        std::string id;
        std::string name;
        LlmProviderPtr provider;
        std::unique_ptr<Agent> agent;
        std::mutex mtx;
        std::atomic<bool> busy{false};
        // S1 session event log (WS attach since cursor + replay).
        std::mutex wsMtx;
        uint64_t wsSeq = 0;
        std::deque<std::string> wsLog;
        std::deque<QueuedWsTurn> wsQueue;   // bounded WS prompt queue
        std::atomic<bool> wsRunning{false}; // a WS worker drains wsQueue
    };

    std::map<std::string, std::shared_ptr<AgentInstance>> agents_;
    mutable std::mutex agentsMtx_;
    std::mutex wsIdempMtx_;
    // (session, request_id) -> {ack frame JSON, created epoch ms}; TTL/cap pruned.
    std::map<std::string, std::pair<std::string, int64_t>> wsIdemp_;
    // Live WS subscribers per session (fan-out to attached clients).
    struct WsSubscriber {
        uint64_t id = 0;
        std::function<void(const std::string&)> send;
    };
    std::mutex wsSubMtx_;
    std::map<std::string, std::vector<WsSubscriber>> wsSubs_;
    uint64_t wsSubNext_ = 0;
    uint64_t addWsSubscriber(const std::string& session,
                             std::function<void(const std::string&)> send);
    void removeWsSubscriber(const std::string& session, uint64_t id);
    void broadcastWsEvent(const std::string& session, const std::string& line,
                          uint64_t excludeId = 0);
    std::shared_ptr<AgentInstance> getInstance(const std::string& id);
    int agentCounter_ = 0;
};

}  // namespace leviathan::server
