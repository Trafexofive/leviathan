#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — HTTP REST Server
// Wraps Agent instances behind a REST API (OpenAI-compatible /chat/completions)
// =============================================================================

#include <httplib.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "../core/agent.hpp"

namespace leviathan::server {

struct ServerConfig {
    std::string host = "0.0.0.0";
    int port = 8080;
    int threads = 4;
    std::string apiKey;  // empty = no auth
    bool cors = true;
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
    };

    std::map<std::string, std::unique_ptr<AgentInstance>> agents_;
    mutable std::mutex agentsMtx_;
    std::mutex wsIdempMtx_;
    std::map<std::string, std::string> wsIdemp_;  // request_id -> ack frame JSON
    int agentCounter_ = 0;
};

}  // namespace leviathan::server
