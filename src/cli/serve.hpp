#pragma once
// `leviathan serve` — folded into the main binary (no separate binary needed).

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>

#include "src/cli/options.hpp"
#include "src/server/server.hpp"

namespace leviathan::cli {

static int cmdServe(const CliConfig& cli) {
    server::ServerConfig cfg;
    cfg.host = cli.serverHost;
    cfg.port = cli.serverPort;
    cfg.threads = cli.serverThreads;
    cfg.apiKey = cli.serverApiKey;
    if (cfg.apiKey.empty()) {
        if (const char* env = std::getenv("LEVIATHAN_SERVER_TOKEN"); env && env[0])
            cfg.apiKey = env;
    }
    cfg.cors = !cli.serverNoCors;
    if (cfg.apiKey.empty() && cfg.host != "127.0.0.1" && cfg.host != "localhost" &&
        cfg.host != "::1") {
        std::cerr << "leviathan serve: refusing non-loopback bind (" << cfg.host
                  << ") without --api-key / LEVIATHAN_SERVER_TOKEN (use 127.0.0.1 or set a token)\n";
        return 1;
    }
    std::cout << "[LEVIATHAN] serve on " << cfg.host << ":" << cfg.port
              << "  threads=" << cfg.threads
              << "  auth=" << (cfg.apiKey.empty() ? "loopback-open" : "bearer-token") << "\n";
    std::cout << "[LEVIATHAN] endpoints: /health · /api/v1/self · /api/v1/sessions · "
                 "/api/v1/agents · /v1/chat/completions · /api/v1/providers\n";
    std::cout.flush();
    // The interactive run signal handler only sets a cooperative stop flag
    // (no server listener knows it). Restore default termination semantics
    // for serve so systemd/CLI kill stops the listener cleanly.
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);
    server::LeviathanServer server(cfg);
    server.start();
    return 0;
}

}  // namespace leviathan::cli
