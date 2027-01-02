// Footer honesty — a frozen "thinking" must read as stalled, not alive.
// Dump 1787600154859: model went silent mid-thought; footer said "thinking"
// with a climbing clock. Lock in: silence suffix + stalled + name dedupe.
#include <iostream>
#include <string>

#include "inkcell/surface.hpp"
#include "src/ui/chat/chat_footer.hpp"
#include "src/ui/chat/foot_line.hpp"

using namespace leviathan::ui;
using namespace leviathan::ui::chat;

namespace {
int failures = 0;
void check(bool cond, const std::string& name) {
    if (cond) std::cout << "  " << name << "... PASS\n";
    else {
        std::cout << "  " << name << "... FAIL\n";
        ++failures;
    }
}
std::string rowText(const inkcell::Surface& s, int y) {
    std::string out;
    for (int x = 0; x < s.width(); ++x) out += s.at({x, y}).glyph;
    return out;
}
bool containsRow(const inkcell::Surface& s, const std::string& needle) {
    for (int y = 0; y < s.height(); ++y)
        if (rowText(s, y).find(needle) != std::string::npos) return true;
    return false;
}

ChatFooterModel base() {
    ChatFooterModel f;
    f.agentName = "discovery";
    f.provider = "opencode-go";
    f.model = "deepseek-v4-flash";
    f.sessionId = "agent-lib-cpp-1787600154859";
    f.path = ".";
    f.manifestStem = "discovery";
    f.ctxMaxTokens = 128000;
    f.ctxUsedTokens = 5600;
    f.running = true;
    f.turnElapsedMs = 55700;
    f.iterCurrent = 2;
    f.iterMax = 400;
    f.historyUsed = 4;
    f.historyMax = 40;
    f.tokenBytes = 6000;
    f.stallTimeoutSec = 45;
    return f;
}

void render(ChatFooterModel f, inkcell::Surface& s) {
    s.clear(theme::base_bg());
    chat::drawChatFooter(s, {0, 0, s.width(), 5}, f);
}

// The one-line footer, as plain words: "left | right".
std::string lineText(const ChatFooterModel& f, int w = 200) {
    FootLine l = footerLine(f);
    fitFootLine(l, w);
    std::string out;
    for (const auto& p : l.left) out += p.s + " ";
    out += "|";
    for (const auto& p : l.right) out += " " + p.s;
    return out;
}

void test_line() {
    auto has = [](const ChatFooterModel& f, const std::string& want, const std::string& name) {
        const std::string t = lineText(f);
        check(t.find(want) != std::string::npos, name + "  [" + t + "]");
    };
    auto lacks = [](const ChatFooterModel& f, const std::string& no, const std::string& name) {
        check(lineText(f).find(no) == std::string::npos, name);
    };
    auto idle = base();
    idle.running = false;
    {
        auto f = base();
        lacks(f, "other", "no other session, no count");
        check(plainProviderError("HTTP 429 — slow down (asks to wait 2 min) (provider retries exhausted after 0ms)") ==
                  "rate limited, asks to wait 2 min", "a limit too long to wait for says how long");
        {
            auto p = base();
            p.line = false, p.othersLive = 2, p.othersAsking = 1;
            inkcell::Surface s({140, 5});
            s.clear(theme::base_bg());
            chat::drawChatFooter(s, {0, 0, 140, 3}, p);
            check(containsRow(s, "1 other asks   2 others live"), "the panel counts them too");
        }
        f.othersLive = 2, f.othersAsking = 1;
        has(f, "1 other asks 2 others live", "others are counted");
        f.retryAttempt = 1, f.retryMax = 6, f.retryShared = true, f.retryInMs = 8000, f.retryReason = "rate limited";
        has(f, "in 8s waiting along with another session", "a shared wait says so");
        lacks(f, "attempt", "and counts no attempt, it made none");
        f.allUsd = 4.1, f.allCapUsd = 5;
        has(f, "all sessions $4.100 of $5.000", "the shared cap shows when it is near");
        f.allUsd = 1;
        lacks(f, "all sessions", "and not before");
    }
    idle.turnElapsedMs = 12000;
    has(idle, "discovery deepseek-v4-flash", "idle says who answers");
    has(idle, "4%", "idle says how full the context is");
    has(idle, "last turn", "idle says how the last turn went");
    lacks(idle, "Ctrl-X", "idle names no stop key");

    auto work = base();
    work.phaseKey = "act";
    work.phaseDetail = "exec make test";
    work.pendingOps = 3;
    has(work, "Exec make test and 2 more", "working says what runs");
    has(work, "step 2 |", "working says which step");
    lacks(work, "of 400", "the step limit stays out until it is near");
    work.iterCurrent = 390;
    has(work, "step 390 of 400", "near the limit it comes forward");

    auto bad = base();
    check(parseRetryNote("[RETRY] primary x/y · attempt 4/9 · HTTP 401: Invalid API key", bad.retryAttempt, bad.retryMax, bad.retryReason),
          "a retry note is read");
    has(bad, "Key refused trying again on opencode-go attempt 4 of 9", "trouble says what is wrong and what comes next");
    has(bad, "Ctrl-X stops", "trouble names the key that stops it");
    int a = 0, m = 0;
    std::string why;
    check(!parseRetryNote("[RETRY] soon", a, m, why) && !parseRetryNote("all good attempt 1/2", a, m, why), "other notes are not retries");

    auto quiet = base();
    quiet.silentSec = 50;
    has(quiet, "Nothing from opencode-go for 50s", "a silent provider is named");

    auto failed = base();
    failed.running = false;
    failed.failed = true;
    failed.failText = "Key refused";
    has(failed, "✖ Key refused", "a failed turn says why");
    failed.failText.clear();
    has(failed, "The turn failed", "a failure with no reason still says so");

    auto stop = base();
    stop.phaseKey = "cancel";
    has(stop, "Stopping", "stopping shows at once");

    auto full = base();
    full.running = false;
    full.trimArmTokens = 100000;
    lacks(full, "trims at", "a far limit stays in the details");
    full.ctxUsedTokens = 90000;
    has(full, "trims at 78%", "a near limit comes forward");
    full.maxCostUsd = 1;
    full.costUsd = .9;
    has(full, "of $1", "so does a budget nearly spent");

    for (const auto& kv : {std::pair<const char*, const char*>{"HTTP 429 slow down", "rate limited"}, {"HTTP 503 x", "server error 503"},
                           {"CURL error: Failed to connect to x", "can't connect"}, {"something new", "something new"}})
        check(plainProviderError(kv.first) == kv.second, std::string("plain words: ") + kv.second);

    // Whatever the state and width, nothing runs past the edge and what matters stays.
    for (const auto& f : {idle, work, bad, quiet, failed, stop, full})
        for (int w = 12; w <= 200; ++w) {
            inkcell::Surface s({w + 6, 8});
            s.clear(theme::base_bg());
            ChatFooterModel d = f;
            d.details = w % 2;
            const int h = footLineHeight(d, 7, w);
            drawFootLine(s, {3, 0, w, h}, d);
            bool clean = true;
            for (int y = 0; y < 8; ++y)
                for (const int x : {0, 1, 2, w + 3, w + 4, w + 5}) clean = clean && s.at({x, y}).glyph == " ";
            if (!clean) check(false, "drew outside its box at width " + std::to_string(w) + ": " + lineText(f));
            FootLine l = footerLine(f);
            fitFootLine(l, w - 4);
            if (l.left.empty()) check(false, "nothing left to read at width " + std::to_string(w));
        }
    check(lineText(bad, 50).find("Ctrl-X stops") != std::string::npos, "the stop key survives a narrow window");
    check(footLineHeight(idle, 7, 76) == 1, "one row until the details are asked for");
}
}  // namespace

int main() {
    test_line();
    std::cout << "footer_test\n";
    inkcell::Surface s({120, 5});

    // One coherent strip: state lives in the composer while live, usage strip
    // shows cache-hit · tokens · cost, free routes read "free", no duplicates.
    {
        auto f = base();
        f.phaseKey = "think";
        f.stateInComposer = true;
        f.promptTokens = 10000;
        f.cachedTokens = 8700;
        f.totalTokens = 11300;
        f.priceKind = 1;
        render(f, s);
        check(!containsRow(s, "thinking"), "footer drops state word when composer owns it");
        check(containsRow(s, "step 2 of 400"), "footer shows run position instead");
        check(containsRow(s, "87% cached"), "footer shows cache-hit percent");
        check(containsRow(s, "11.3k tokens"), "footer shows token total");
        check(containsRow(s, " free"), "free route reads 'free', not $0.0000");
        check(!containsRow(s, "$0.0000"), "no zero-dollar noise on free route");
        f.running = false;
        f.priceKind = 2;
        f.costUsd = 0.0123;
        f.runtimeMode = "normal";
        f.thinkingLevel = "off";
        s.clear(theme::base_bg());
        chat::drawChatFooter(s, {0, 0, s.width(), 3}, f);  // auto density: 3 rows
        check(containsRow(s, "$0.0123"), "metered route shows spend");
        check(!containsRow(s, "thinking off") && !containsRow(s, "normal"),
              "default mode/think chips are not repeated");
        check(containsRow(s, "ready"), "idle footer still states ready");
    }

    // Live think, fresh tokens (silent 3s) → normal "thinking", no suffix.
    {
        auto f = base();
        f.phaseKey = "think";
        f.silentSec = 3;
        render(f, s);
        check(containsRow(s, "thinking"), "think + 3s silent → thinking");
        check(!containsRow(s, "stalled"), "3s silent is not stalled");
        check(!containsRow(s, "silent"), "no silence suffix under 8s");
    }

    // Mid-thought 12s silence → warn with count.
    {
        auto f = base();
        f.phaseKey = "think";
        f.silentSec = 12;
        render(f, s);
        check(containsRow(s, "thinking") && containsRow(s, "12s silent"),
              "think + 12s silent → 'thinking · 12s silent'");
    }

    // Past the stall cutoff → "stalled · Ns silent", not "thinking".
    {
        auto f = base();
        f.phaseKey = "think";
        f.silentSec = 50;
        render(f, s);
        check(containsRow(s, "stalled") && containsRow(s, "50s silent"),
              "50s silent → stalled + '50s silent'");
        check(!containsRow(s, "thinking"), "stalled is not thinking");
    }

    // Tools open (pendingOps > 0) — never claim silence; the tool is working.
    {
        auto f = base();
        f.phaseKey = "act";
        f.phaseDetail = "grep";
        f.pendingOps = 1;
        f.silentSec = 60;  // tool has been running 60s — not a model stall
        render(f, s);
        check(!containsRow(s, "stalled"), "open tool is not a stall");
    }

    // Name dedupe: manifestStem == agentName → no "discovery · discovery".
    {
        auto f = base();
        f.running = false;
        f.silentSec = 0;
        f.turnElapsedMs = 0;
        render(f, s);
        std::string row4 = rowText(s, 4);
        check(row4.find("discovery · discovery") == std::string::npos,
              "no 'discovery · discovery' in place row");
    }

    std::cout << "  " << (failures == 0 ? "all passed" : "some failed") << "\n";
    return failures == 0 ? 0 : 1;
}
