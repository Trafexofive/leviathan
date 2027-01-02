// HistoryLog: one thread writes, another reads. Run it under TSan with
//   make test-history-log SANITIZE=-fsanitize=thread
#include <atomic>
#include <cstdio>
#include <thread>

#include "src/core/history_log.hpp"

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

int main() {
    using leviathan::HistoryLog;
    HistoryLog log;
    log.push_back("User: one");
    const auto held = log.snapshot();
    check(log.snapshot() == held, "an unchanged log shares one copy");
    const int before = log.tokens();
    log.push_back("Agent: " + std::string(400, 'x'));
    check(held->size() == 1 && log.count() == 2, "a held snapshot does not move");
    check(log.tokens() > before, "the token estimate follows a write");
    log = std::vector<std::string>{"System: compacted"};
    check(log.snapshot()->size() == 1 && log.back() == "System: compacted", "compaction replaces the lines");

    std::atomic<bool> done{false};
    std::atomic<size_t> seen{0};
    bool whole = true;
    std::thread reader([&] {
        while (!done.load()) {
            const auto lines = log.snapshot();
            for (const auto& l : *lines) whole = whole && l.size() > 7;
            if (log.count() > 1) ++seen;
            (void)log.tokens();
        }
    });
    // Until the reader has really overlapped the writes, however busy the machine.
    for (int round = 0; round < 20 || seen.load() < 3; ++round) {
        for (int i = 0; i < 300; ++i) log.push_back("Agent: line " + std::string(static_cast<size_t>(i), 'y'));
        log = std::vector<std::string>{"System: compacted"};
    }
    done = true;
    reader.join();
    check(whole && seen.load() >= 3, "a reader on another thread only sees whole lines");
    std::printf("history log: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
