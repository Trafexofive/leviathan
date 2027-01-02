// Characterization tests for GenericOpenAIClient against an in-process fake
// HTTP/SSE server on 127.0.0.1 (ephemeral port). No real API is ever called and
// no real credential is ever read: HOME is pointed at an empty dir and the
// provider env vars are unset before any client is built.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "src/core/cost.hpp"
#include "src/providers/error_text.hpp"
#include "src/providers/generic_openai.hpp"
#include "src/providers/sse_parser.hpp"

using namespace leviathan;
using namespace leviathan::providers;

static int g_failures = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::cerr << "FAIL: " << (msg) << "  [" #cond "] line " << __LINE__ \
                      << "\n";                                                 \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

// ---------------------------------------------------------------------------
// Fake server: one thread per connection, handler picks the reply by path.
// ---------------------------------------------------------------------------
struct Conn {
    int fd;
    int attempt;              // 1-based count of requests seen on this path
    std::string body;         // request body
    std::string path;
    bool send(const std::string& s) const {
        size_t off = 0;
        while (off < s.size()) {
            ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
            if (n <= 0) return false;
            off += (size_t)n;
        }
        return true;
    }
    // Send in pieces so the client sees separate recv() calls.
    void sendSplit(const std::string& s, size_t piece) const {
        for (size_t i = 0; i < s.size(); i += piece) {
            if (!send(s.substr(i, piece))) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
};

class FakeServer {
   public:
    using Handler = std::function<void(Conn&)>;
    explicit FakeServer(Handler h) : handler_(std::move(h)) {
        lfd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(lfd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(lfd_, (sockaddr*)&a, sizeof a) != 0 || listen(lfd_, 16) != 0) {
            std::cerr << "fake server bind failed\n";
            std::exit(2);
        }
        socklen_t len = sizeof a;
        getsockname(lfd_, (sockaddr*)&a, &len);
        port_ = ntohs(a.sin_port);
        th_ = std::thread([this] { loop(); });
    }
    ~FakeServer() {
        stop_ = true;
        ::shutdown(lfd_, SHUT_RDWR);
        ::close(lfd_);
        th_.join();
        for (auto& t : workers_) t.join();
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_); }
    std::vector<std::string> bodies(const std::string& path) {
        std::lock_guard<std::mutex> l(mu_);
        return bodies_[path];
    }

   private:
    void loop() {
        while (!stop_) {
            int c = ::accept(lfd_, nullptr, nullptr);
            if (c < 0) break;
            int one = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            workers_.emplace_back([this, c] { serve(c); });
        }
    }
    void serve(int fd) {
        std::string data;
        char buf[8192];
        while (data.find("\r\n\r\n") == std::string::npos) {
            ssize_t n = ::recv(fd, buf, sizeof buf, 0);
            if (n <= 0) { ::close(fd); return; }
            data.append(buf, (size_t)n);
        }
        size_t he = data.find("\r\n\r\n");
        std::string head = data.substr(0, he);
        std::string body = data.substr(he + 4);
        size_t cl = 0;
        size_t p = head.find("Content-Length:");
        if (p == std::string::npos) p = head.find("content-length:");
        if (p != std::string::npos) cl = (size_t)std::stoul(head.substr(p + 15));
        while (body.size() < cl) {
            ssize_t n = ::recv(fd, buf, sizeof buf, 0);
            if (n <= 0) break;
            body.append(buf, (size_t)n);
        }
        size_t sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
        Conn c{fd, 0, body, head.substr(sp1 + 1, sp2 - sp1 - 1)};
        {
            std::lock_guard<std::mutex> l(mu_);
            c.attempt = ++counts_[c.path];
            bodies_[c.path].push_back(body);
        }
        handler_(c);
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
    }
    Handler handler_;
    int lfd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread th_;
    std::vector<std::thread> workers_;
    std::mutex mu_;
    std::map<std::string, int> counts_;
    std::map<std::string, std::vector<std::string>> bodies_;
};

// ---- wire helpers ---------------------------------------------------------
static const char* kSseHdr =
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n";
static const char* kChunkedHdr =
    "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: "
    "chunked\r\nConnection: close\r\n\r\n";
static std::string chunked(const std::string& b) {
    char n[32];
    std::snprintf(n, sizeof n, "%zx\r\n", b.size());
    return std::string(n) + b + "\r\n";
}
static std::string sse(const std::string& json) { return "data: " + json + "\n\n"; }
static std::string delta(const std::string& content, const char* finish = nullptr) {
    std::string j = "{\"choices\":[{\"delta\":{\"content\":\"" + content + "\"},\"finish_reason\":" +
                    (finish ? "\"" + std::string(finish) + "\"" : "null") + "}]}";
    return sse(j);
}
static std::string anthEvent(const std::string& type, const std::string& json) {
    return "event: " + type + "\ndata: " + json + "\n\n";
}

// ---- client helpers ---------------------------------------------------------
struct Result {
    std::string tokens, thoughts, exc;
    int finals = 0;
    ILlmProvider::StreamStats stats;
};

static OpenAIProviderConfig mk(const FakeServer& s, const std::string& name,
                               const std::string& path,
                               const std::string& mode = "chat-completions") {
    OpenAIProviderConfig c;
    c.name = name;
    c.baseUrl = s.url();
    c.chatEndpoint = path;
    c.apiMode = mode;
    c.defaultApiKeyFallback = "test-key";
    c.defaultModel = "m";
    return c;
}

static Result run(const OpenAIProviderConfig& cfg, int retries = 2,
                  std::function<void(GenericOpenAIClient&)> tweak = nullptr) {
    GenericOpenAIClient p(cfg);
    p.setRetryPolicy(retries, 100, 200, 1.0);
    if (tweak) tweak(p);
    Result r;
    try {
        p.generateStream({ChatMessage::user("hi")}, [&](const std::string& t, bool f) {
            if (!t.empty() && t[0] == '\x01')
                r.thoughts += t.substr(1);
            else
                r.tokens += t;
            if (f) ++r.finals;
        });
    } catch (const std::exception& e) {
        r.exc = e.what();
    }
    r.stats = p.lastStreamStats();
    return r;
}

static const std::string kGolden =
    delta("Hel") + delta("lo, ") + delta("world", "stop") +
    sse("{\"choices\":[],\"usage\":{\"prompt_tokens\":100,\"completion_tokens\":5,"
        "\"total_tokens\":105,\"prompt_tokens_details\":{\"cached_tokens\":40}}}") +
    "data: [DONE]\n\n";

int main() {
    // Never touch real credentials.
    setenv("HOME", "/nonexistent-leviathan-test-home", 1);
    for (const char* v : {"ANTHROPIC_API_KEY", "ANTHROPIC_AUTH_TOKEN", "DEEPSEEK_API_KEY",
                          "OPENAI_API_KEY", "OPENCODE_GO_API_KEY", "XAI_API_KEY"})
        unsetenv(v);

    FakeServer srv([](Conn& c) {
        const std::string& p = c.path;
        if (p == "/golden" || p == "/goldenG") {
            c.send(kSseHdr);
            c.send(kGolden);
        } else if (p == "/golden1") {  // one byte per recv
            c.send(kSseHdr);
            c.sendSplit(kGolden, 1);
        } else if (p == "/golden7") {
            c.send(kSseHdr);
            c.sendSplit(kGolden, 7);
        } else if (p == "/crlf") {
            std::string g;
            for (char ch : kGolden) g += (ch == '\n') ? std::string("\r\n") : std::string(1, ch);
            c.send(kSseHdr);
            c.send(g);
        } else if (p == "/e400") {
            std::string e = "{\"error\":{\"message\":\"bad model\"}}";
            c.send("HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: " +
                   std::to_string(e.size()) + "\r\nConnection: close\r\n\r\n" + e);
        } else if (p == "/r429") {  // 429 first, then success
            if (c.attempt == 1) {
                c.send("HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\nConnection: "
                       "close\r\n\r\n");
            } else {
                c.send(kSseHdr);
                c.send(delta("ok", "stop") + "data: [DONE]\n\n");
            }
        } else if (p == "/replay") {
            // Attempt 1 delivers two chunks then truncates the chunked body
            // (CURLE_PARTIAL_FILE). Attempt 2 would be a full, valid stream.
            c.send(kChunkedHdr);
            c.send(chunked(delta("Hello ")) + chunked(delta("world ")));
            if (c.attempt > 1) c.send(chunked(delta("!", "stop")) + "0\r\n\r\n");
        } else if (p == "/dropfirst") {  // zero bytes delivered, then recovers
            if (c.attempt == 1) return;  // close with no response: GOT_NOTHING
            c.send(kSseHdr);
            c.send(delta("ok", "stop") + "data: [DONE]\n\n");
        } else if (p == "/tail") {  // final usage event, connection closes w/o blank line
            c.send(kSseHdr);
            c.send(delta("hi") + delta("", "stop") +
                   "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":100,"
                   "\"completion_tokens\":5,\"total_tokens\":105}}");
        } else if (p == "/e200json") {
            std::string e = "{\"error\":{\"message\":\"quota exceeded for key\"}}";
            c.send("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                   std::to_string(e.size()) + "\r\nConnection: close\r\n\r\n" + e);
        } else if (p == "/anthErr") {
            c.send(kSseHdr);
            c.send(anthEvent("error",
                             "{\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\","
                             "\"message\":\"Overloaded\"}}"));
        } else if (p == "/codexFail") {
            c.send(kSseHdr);
            c.send(sse("{\"type\":\"response.failed\",\"response\":{\"status\":\"failed\","
                       "\"error\":{\"code\":\"server_error\",\"message\":\"model melted\"}}}"));
        } else if (p == "/reason") {  // empty content next to reasoning_content
            c.send(kSseHdr);
            c.send(sse("{\"choices\":[{\"delta\":{\"content\":\"\",\"reasoning_content\":"
                       "\"thinking...\"},\"finish_reason\":null}]}") +
                   sse("{\"choices\":[{\"delta\":{\"reasoning\":\" more\"},\"finish_reason\":"
                       "null}]}") +
                   delta("answer", "stop") + "data: [DONE]\n\n");
        } else if (p == "/opaqueReason") {  // SubQ: encrypted reasoning blob, no plaintext
            c.send(kSseHdr);
            c.send(sse("{\"choices\":[{\"delta\":{\"role\":\"assistant\",\"content\":\"OK\","
                       "\"reasoning\":\"rt1.prd1.6fQ/SwANXM3bk2xTkzirO0aXMlZeau/XXFAO6DTmKkMo+6RQM0b"
                       "Lh2kW9vQ+mI/batYxWAB1PsGsTsu0Zs/jU52wGtF1UYEbTG+kE9vWA==\"},"
                       "\"finish_reason\":\"stop\"}]}") + "data: [DONE]\n\n");
        } else if (p == "/nodone") {  // content+finish chunk, stream just ends
            c.send(kSseHdr);
            c.send(delta("a") + delta("b", "stop"));
        } else if (p == "/dscache") {  // DeepSeek reports hits outside prompt_tokens_details
            c.send(kSseHdr);
            c.send(delta("x", "stop") +
                   sse("{\"choices\":[],\"usage\":{\"prompt_tokens\":1000,\"completion_tokens\":10,"
                       "\"total_tokens\":1010,\"prompt_cache_hit_tokens\":900,"
                       "\"prompt_cache_miss_tokens\":100}}") +
                   "data: [DONE]\n\n");
        } else if (p == "/anthcache") {  // cache_creation repeated in message_delta
            c.send(kSseHdr);
            c.send(anthEvent("message_start",
                             "{\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":10,"
                             "\"cache_read_input_tokens\":5000,\"cache_creation_input_tokens\":200,"
                             "\"output_tokens\":1}}}") +
                   anthEvent("content_block_delta",
                             "{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\","
                             "\"text\":\"ok\"}}") +
                   anthEvent("message_delta",
                             "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},"
                             "\"usage\":{\"output_tokens\":20,\"cache_creation_input_tokens\":200}}") +
                   anthEvent("message_stop", "{\"type\":\"message_stop\"}"));
        } else if (p == "/or429" || p == "/ra429") {  // OpenRouter-style upstream rate limit
            std::string e =
                "{\"error\":{\"message\":\"Provider returned error\",\"code\":429,\"metadata\":"
                "{\"raw\":\"gemma is temporarily rate-limited upstream\",\"user_id\":\"user_2abcDEF123\","
                "\"limit_source\":\"upstream_provider_shared_pool\"}}}";
            c.send("HTTP/1.1 429 Too Many Requests\r\nContent-Type: application/json\r\n" +
                   std::string(p == "/ra429" ? "Retry-After: 120\r\n" : "") +
                   "Content-Length: " + std::to_string(e.size()) + "\r\nConnection: close\r\n\r\n" + e);
        } else if (p == "/shared429" && c.attempt == 1) {
            c.send("HTTP/1.1 429 Too Many Requests\r\nRetry-After: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (p == "/shared429") {
            c.send(kSseHdr);
            c.send(delta("ok", "stop") + "data: [DONE]\n\n");
        } else if (p == "/gem503") {
            std::string e = "[{\"error\":{\"code\":503,\"message\":\"This model is currently experiencing "
                            "high demand.\",\"status\":\"UNAVAILABLE\"}}]";
            c.send("HTTP/1.1 503 Service Unavailable\r\nContent-Length: " + std::to_string(e.size()) +
                   "\r\nConnection: close\r\n\r\n" + e);
        } else if (p == "/anth") {
            c.send(kSseHdr);
            c.send(anthEvent("message_start",
                             "{\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":"
                             "12,\"output_tokens\":1}}}") +
                   anthEvent("content_block_delta",
                             "{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\","
                             "\"text\":\"ok\"}}") +
                   anthEvent("message_delta",
                             "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},"
                             "\"usage\":{\"output_tokens\":9}}") +
                   anthEvent("message_stop", "{\"type\":\"message_stop\"}"));
        } else if (p == "/codex") {
            c.send(kSseHdr);
            c.send(sse("{\"type\":\"response.output_text.delta\",\"delta\":\"hey\"}") +
                   sse("{\"type\":\"response.completed\",\"response\":{\"status\":\"completed\","
                       "\"usage\":{\"input_tokens\":7,\"output_tokens\":3,\"total_tokens\":10}}}"));
        } else {
            c.send("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        }
    });

    // --- OpenAI chat: framing + usage, regardless of how the bytes are split
    for (const char* path : {"/golden", "/golden1", "/golden7", "/crlf"}) {
        Result r = run(mk(srv, "x", path));
        std::string tag = path;
        CHECK(r.exc.empty(), tag + ": no exception");
        CHECK(r.tokens == "Hello, world", tag + ": tokens");
        CHECK(r.stats.anyContent, tag + ": anyContent");
        CHECK(r.stats.finishReason == "stop", tag + ": finish_reason");
        CHECK(r.stats.promptTokens == 100 && r.stats.completionTokens == 5 &&
                  r.stats.totalTokens == 105,
              tag + ": usage");
        CHECK(r.stats.cachedTokens == 40, tag + ": cached_tokens");
        CHECK(r.finals == 1, tag + ": isFinal exactly once, got " + std::to_string(r.finals));
    }

    // --- non-retryable HTTP error: typed message, one request only
    {
        Result r = run(mk(srv, "x", "/e400"));
        CHECK(r.exc.find("HTTP 400") != std::string::npos, "400: exception names status");
        CHECK(r.exc.find("bad model") != std::string::npos, "400: exception carries body");
        CHECK(r.stats.httpStatus == 400, "400: httpStatus");
        CHECK(r.stats.finishReason == "http_400", "400: finishReason");
        CHECK(srv.bodies("/e400").size() == 1, "400: not retried");
    }

    // --- retryable 429 before any byte: retried, then succeeds
    {
        Result r = run(mk(srv, "x", "/r429"));
        CHECK(r.exc.empty(), "429: recovered");
        CHECK(r.tokens == "ok", "429: tokens once");
        CHECK(srv.bodies("/r429").size() == 2, "429: exactly two requests");
    }

    // --- P0 (audit 2.1): never replay into the live callback after bytes were
    // delivered. The caller (harness) knows about executed actions; the
    // provider must surface a transient error instead of re-streaming.
    {
        Result r = run(mk(srv, "x", "/replay"));
        CHECK(r.tokens == "Hello world ", "replay: bytes delivered exactly once, got '" + r.tokens + "'");
        CHECK(r.exc.find("CURL error") != std::string::npos,
              "replay: transient transport error surfaces, got '" + r.exc + "'");
        CHECK(srv.bodies("/replay").size() == 1, "replay: not re-POSTed");
    }
    // Zero bytes delivered: provider-level retry is still safe and kept.
    {
        Result r = run(mk(srv, "x", "/dropfirst"));
        CHECK(r.exc.empty() && r.tokens == "ok", "dropfirst: retried when nothing was delivered");
        CHECK(srv.bodies("/dropfirst").size() == 2, "dropfirst: two requests");
    }

    // --- audit 2.2: final event without trailing blank line is still parsed
    {
        Result r = run(mk(srv, "x", "/tail"));
        CHECK(r.tokens == "hi", "tail: tokens");
        CHECK(r.stats.finishReason == "stop", "tail: finish_reason");
        CHECK(r.stats.promptTokens == 100 && r.stats.completionTokens == 5 &&
                  r.stats.totalTokens == 105,
              "tail: usage from unterminated last event");
    }
    // --- audit 2.3: errors delivered at HTTP 200 are reported, not 'stop'
    {
        Result r = run(mk(srv, "x", "/e200json"));
        CHECK(!r.stats.anyContent, "e200json: no content");
        CHECK(r.stats.finishReason == "error", "e200json: finish=error, got " + r.stats.finishReason);
        CHECK(r.stats.lastError.find("quota exceeded for key") != std::string::npos,
              "e200json: lastError carries message, got '" + r.stats.lastError + "'");
        CHECK(r.stats.lastError.find("test-key") == std::string::npos, "e200json: no key leak");
    }
    {
        Result r = run(mk(srv, "anthropic", "/anthErr", "anthropic-messages"));
        CHECK(r.stats.finishReason == "error", "anthErr: finish=error");
        CHECK(r.stats.lastError.find("Overloaded") != std::string::npos,
              "anthErr: lastError, got '" + r.stats.lastError + "'");
    }
    {
        auto cfg = mk(srv, "openai-codex", "/codexFail", "openai-codex-responses");
        cfg.defaultApiKeyFallback =
            "e30.eyJodHRwczovL2FwaS5vcGVuYWkuY29tL2F1dGgiOnsiY2hhdGdwdF9hY2NvdW50X2lkIjoiYWNjdCJ9fQ.s";
        Result r = run(cfg);
        CHECK(r.stats.finishReason == "error", "codexFail: finish=error, got " + r.stats.finishReason);
        CHECK(r.stats.lastError.find("model melted") != std::string::npos,
              "codexFail: lastError, got '" + r.stats.lastError + "'");
    }

    // --- SseParser: every split of a fixed transcript yields identical events
    {
        auto parseAll = [](const std::string& t, const std::vector<size_t>& cuts) {
            SseParser sp;
            std::vector<SseEvent> ev;
            size_t prev = 0;
            for (size_t c : cuts) {
                sp.feed(t.data() + prev, c - prev, ev);
                prev = c;
            }
            sp.feed(t.data() + prev, t.size() - prev, ev);
            sp.finish(ev);
            return ev;
        };
        auto same = [](const std::vector<SseEvent>& a, const std::vector<SseEvent>& b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (a[i].event != b[i].event || a[i].data != b[i].data) return false;
            return true;
        };
        std::string crlf;
        for (char ch : kGolden) crlf += (ch == '\n') ? std::string("\r\n") : std::string(1, ch);
        const std::string multi =
            "event: message_start\ndata: {\"a\":1}\n\n: comment\n\nevent: x\ndata: l1\ndata: l2\n\n"
            "data: {\"tail\":true}";  // no terminating blank line
        for (const std::string* t : std::initializer_list<const std::string*>{&kGolden, &crlf, &multi}) {
            auto whole = parseAll(*t, {});
            CHECK(!whole.empty(), "sse: transcript parses");
            for (size_t i = 1; i < t->size(); ++i) {
                CHECK(same(whole, parseAll(*t, {i})), "sse: split at " + std::to_string(i));
                if (g_failures > 20) break;
            }
            std::vector<size_t> every;
            for (size_t i = 1; i < t->size(); ++i) every.push_back(i);
            CHECK(same(whole, parseAll(*t, every)), "sse: 1-byte feed");
        }
        auto ev = parseAll(multi, {});
        CHECK(ev.size() == 3, "sse: three events (comment-only block dropped)");
        CHECK(ev.size() == 3 && ev[0].event == "message_start", "sse: event name");
        CHECK(ev.size() == 3 && ev[1].data == "l1\nl2", "sse: multi-line data joined");
        CHECK(ev.size() == 3 && ev[2].data == "{\"tail\":true}", "sse: unterminated tail flushed");
    }

    // --- audit 2.4: reasoning is read independently of content; isFinal once
    {
        Result r = run(mk(srv, "x", "/reason"));
        CHECK(r.thoughts == "thinking... more", "reason: thoughts, got '" + r.thoughts + "'");
        CHECK(r.tokens == "answer", "reason: tokens");
        CHECK(r.finals == 1, "reason: one final, got " + std::to_string(r.finals));
    }
    {
        // Seen live on SubQ: delta.reasoning carries an opaque encrypted token
        // (no readable text). It painted as a one-"word" thought in the chat.
        Result r = run(mk(srv, "x", "/opaqueReason"));
        CHECK(r.thoughts.empty(), "opaqueReason: encrypted blob is not a thought, got '" +
                                      r.thoughts.substr(0, 40) + "'");
        CHECK(r.tokens == "OK", "opaqueReason: content kept");
    }
    {
        Result r = run(mk(srv, "x", "/nodone"));
        CHECK(r.tokens == "ab", "nodone: tokens");
        CHECK(r.finals == 1, "nodone: final at EOF, got " + std::to_string(r.finals));
    }

    // --- audit 2.5: cache/usage accounting
    {
        Result r = run(mk(srv, "deepseek", "/dscache"));
        CHECK(r.stats.promptTokens == 1000 && r.stats.completionTokens == 10, "dscache: usage");
        CHECK(r.stats.cachedTokens == 900, "dscache: prompt_cache_hit_tokens, got " +
                                               std::to_string(r.stats.cachedTokens));
        // 900k of 1M prompt tokens cached on v4-flash: 100k*0.14 + 900k*0.028 per M
        CHECK(std::abs(estimateCostUsd("deepseek", "deepseek-v4-flash", 1000000, 0, 900000) -
                       0.0392) < 1e-9,
              "cost: cached share priced at cache rate");
    }
    {
        // Anthropic: input_tokens excludes cache. Normalized prompt = input +
        // cache read + cache creation (counted once even though message_delta
        // repeats creation); cached = the cache-read subset of prompt.
        Result r = run(mk(srv, "anthropic", "/anthcache", "anthropic-messages"));
        CHECK(r.stats.promptTokens == 5210, "anthcache: prompt, got " + std::to_string(r.stats.promptTokens));
        CHECK(r.stats.cachedTokens == 5000, "anthcache: cached, got " + std::to_string(r.stats.cachedTokens));
        CHECK(r.stats.completionTokens == 20, "anthcache: completion");
        CHECK(r.stats.totalTokens == 5230, "anthcache: total, got " + std::to_string(r.stats.totalTokens));
        CHECK(r.stats.cachedTokens <= r.stats.promptTokens, "anthcache: cached is a subset of prompt");
    }

    // --- audit 2.5: pricing is explicit. Unknown is never silently $0.
    {
        CHECK(pricingKindFor("deepseek", "deepseek-v4-flash") == PriceKind::Metered, "price: v4-flash metered");
        CHECK(pricingKindFor("deepseek", "deepseek-v4-pro") == PriceKind::Metered, "price: v4-pro metered");
        CHECK(pricingKindFor("opencode-go", "deepseek-v4.1-flash") == PriceKind::Free, "price: opencode-go free");
        CHECK(pricingKindFor("ollama", "llama3") == PriceKind::Free, "price: ollama free");
        CHECK(pricingKindFor("subq", "subq-savant-1.4") == PriceKind::Free, "price: subq free period");
        CHECK(pricingKindFor("openrouter", "x/y:free") == PriceKind::Free, ":free suffix free");
        CHECK(pricingKindFor("deepseek", "deepseek-chat") == PriceKind::Unknown,
              "price: deepseek-chat has no cited price -> Unknown");
        CHECK(pricingKindFor("anthropic", "claude-sonnet-5-5") == PriceKind::Unknown, "price: anthropic unknown");
        CHECK(pricingKindFor("openrouter", "deepseek/deepseek-v4-flash") == PriceKind::Unknown,
              "price: direct-DeepSeek rates not applied to another provider");
        CHECK(markUnpricedWarned("anthropic", "claude-sonnet-5-5"), "warn-once: first time");
        CHECK(!markUnpricedWarned("anthropic", "claude-sonnet-5-5"), "warn-once: second time");
    }

    // --- one retry policy: visible, message-carrying, bounded, typed
    {
        std::vector<RetrySignal> sigs;
        ProviderError* caught = nullptr;
        GenericOpenAIClient p(mk(srv, "openrouter", "/or429"));
        p.setRetryPolicy(10, 100, 100, 1.0);
        p.setRetryBudgetMs(250);  // 2 waits of 100ms fit, a 3rd does not
        p.setRetryCallback([&](const RetrySignal& rs) { sigs.push_back(rs); });
        std::string what;
        long http = 0;
        bool exhausted = false;
        try {
            p.generateStream({ChatMessage::user("hi")}, [](const std::string&, bool) {});
        } catch (const ProviderError& e) {
            what = e.what();
            http = e.http;
            exhausted = e.exhausted;
        } catch (const std::exception& e) {
            what = std::string("untyped: ") + e.what();
        }
        (void)caught;
        CHECK(http == 429 && exhausted, "429: typed ProviderError, exhausted");
        CHECK(what.find("rate-limited upstream") != std::string::npos,
              "429: provider message in exception, got '" + what + "'");
        CHECK(p.lastStreamStats().lastError.find("rate-limited upstream") != std::string::npos,
              "429: provider message in lastError");
        CHECK(what.find("user_2abcDEF123") == std::string::npos &&
                  p.lastStreamStats().lastError.find("user_2abcDEF123") == std::string::npos,
              "429: user_id scrubbed");
        CHECK(sigs.size() == 2, "429: retry budget bounds retries, got " + std::to_string(sigs.size()));
        CHECK(!sigs.empty() && sigs[0].httpStatus == 429 && sigs[0].attempt == 1 &&
                  sigs[0].reason.find("rate-limited upstream") != std::string::npos,
              "429: retry signal carries status/attempt/reason");
        CHECK(srv.bodies("/or429").size() == 3, "429: 1 try + 2 retries");
    }
    {   // Retry-After longer than the whole budget: fail over now, don't sleep
        GenericOpenAIClient p(mk(srv, "openrouter", "/ra429"));
        p.setRetryPolicy(10, 100, 100, 1.0);
        bool exhausted = false;
        std::string said;
        auto t0 = std::chrono::steady_clock::now();
        try {
            p.generateStream({ChatMessage::user("hi")}, [](const std::string&, bool) {});
        } catch (const ProviderError& e) {
            exhausted = e.exhausted;
            said = e.what();
        } catch (...) {
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0).count();
        CHECK(exhausted, "Retry-After>budget: exhausted immediately");
        CHECK(srv.bodies("/ra429").size() == 1, "Retry-After>budget: no re-POST");
        CHECK(said.find("(asks to wait 2 min)") != std::string::npos, "Retry-After>budget: says how long, got '" + said + "'");
        CHECK(ms < 1500, "Retry-After>budget: did not sleep, took " + std::to_string(ms) + "ms");
    }
    {   // Gemini puts the wait in the body
        CHECK(retryDelayMs("{\"details\":[{\"retryDelay\": \"38.5s\"}]}") == 38500, "retryDelay: read from the body");
        CHECK(retryDelayMs("{\"error\":{}}") == 0 && retryDelayMs("\"retryDelay\": {\"no number in here\": 5}") == 0, "retryDelay: absent is 0");
        CHECK(waitText(38000) == "38s" && waitText(600000) == "10 min" && waitText(18000000) == "5 h", "waits in words");
    }
    {   // one key, one wait: the others hold back and aren't refused themselves
        auto cfg = mk(srv, "openrouter", "/shared429");
        cfg.defaultModel = "shared";
        std::mutex mu;
        std::vector<double> came;
        int waits = 0;
        const auto t0 = std::chrono::steady_clock::now();
        auto ask = [&](const std::string& model) {
            GenericOpenAIClient p(cfg);
            p.setModel(model);
            p.setRetryPolicy(3, 100, 100, 1.0);
            p.setRetryCallback([&](const RetrySignal& rs) { std::lock_guard<std::mutex> l(mu); waits += rs.shared; });
            p.generateStream({ChatMessage::user("hi")}, [](const std::string&, bool) {});
            std::lock_guard<std::mutex> l(mu);
            came.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        };
        std::vector<std::thread> sessions;
        sessions.emplace_back(ask, "shared");
        while (srv.bodies("/shared429").empty()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        ask("another");  // its own limit, so it goes straight through
        const double other = came[0];
        came.clear();
        for (int i = 0; i < 3; ++i) sessions.emplace_back(ask, "shared");
        for (auto& s : sessions) s.join();
        std::sort(came.begin(), came.end());
        CHECK(other < .6, "shared 429: another model on the key isn't held back");
        CHECK(srv.bodies("/shared429").size() == 6, "shared 429: one refusal, not one each, got " +
                                                        std::to_string(srv.bodies("/shared429").size()) + " requests");
        CHECK(came.size() == 4 && came[0] > .95 && came[3] - came[0] > .5, "shared 429: then one after another");
        CHECK(waits <= 3, "shared 429: waiting along is announced as such");
    }
    {   // headless: no callback, not quiet -> a greppable stderr line
        std::ostringstream cap;
        auto* old = std::cerr.rdbuf(cap.rdbuf());
        run(mk(srv, "gemini", "/gem503"), 1);
        std::cerr.rdbuf(old);
        std::string line = cap.str();
        CHECK(line.find("[LEVIATHAN:RETRY] http=503 attempt=1/1 wait=") != std::string::npos,
              "headless retry line, got '" + line + "'");
        CHECK(line.find("high demand") != std::string::npos, "headless retry line carries reason");
        auto r = run(mk(srv, "gemini", "/gem503"), 0, [](GenericOpenAIClient& c) { c.setQuietLogs(true); });
        CHECK(r.exc.find("HTTP 503") != std::string::npos && r.exc.find("high demand") != std::string::npos,
              "503 array-wrapped Gemini error message surfaced, got '" + r.exc + "'");
    }
    {   // scrubber
        using leviathan::providers::scrubErrorText;
        // Fake keys are assembled at runtime so secret scanners (GitGuardian etc.)
        // never see a key-shaped literal in the source.
        const std::string fakeSk = std::string("sk") + "-live-" + "abcdefghij" + "klmnop1234";
        const std::string fakeGoogle = std::string("AI") + "zaSy" + "D-abcdefghij" + "klmnopqrstuv";
        std::string t = scrubErrorText(
            "bad {\"user_id\":\"user_9\",\"api_key\":\"abc\"} Authorization: " +
            std::string("Bear") + "er " + fakeSk + " x=" + fakeGoogle + " and normal text max_tokens=5");
        CHECK(t.find("user_9") == std::string::npos && t.find("abc\"") == std::string::npos &&
                  t.find("abcdefghijklmnop") == std::string::npos &&
                  t.find("AIzaSyD") == std::string::npos,
              "scrub: identifiers and tokens removed, got '" + t + "'");
        CHECK(t.find("normal text max_tokens=5") != std::string::npos, "scrub: normal text kept");
    }
    // --- audit finding 10: Gemini asks for usage in streams
    {
        run(mk(srv, "gemini", "/goldenG"));
        auto b = srv.bodies("/goldenG");
        CHECK(!b.empty() && b[0].find("\"include_usage\":true") != std::string::npos,
              "gemini: stream_options.include_usage requested");
    }

    // --- request body shape
    {
        run(mk(srv, "x", "/golden"));
        auto b = srv.bodies("/golden");
        CHECK(!b.empty() && b[0].find("\"stream\":true") != std::string::npos, "body: stream true");
        CHECK(!b.empty() && b[0].find("\"model\":\"m\"") != std::string::npos, "body: model");
    }

    // --- Anthropic Messages dialect
    {
        Result r = run(mk(srv, "anthropic", "/anth", "anthropic-messages"));
        CHECK(r.exc.empty(), "anthropic: no exception");
        CHECK(r.tokens == "ok", "anthropic: tokens");
        CHECK(r.stats.finishReason == "end_turn", "anthropic: stop reason");
        CHECK(r.stats.promptTokens == 12 && r.stats.completionTokens == 9,
              "anthropic: usage");
        CHECK(r.finals == 1, "anthropic: one final");
    }

    // --- Codex Responses dialect
    {
        auto cfg = mk(srv, "openai-codex", "/codex", "openai-codex-responses");
        // account id is read from a JWT; supply an unsigned one with the claim.
        // header.payload.sig, payload = {"https://api.openai.com/auth":{"chatgpt_account_id":"acct"}}
        cfg.defaultApiKeyFallback =
            "e30.eyJodHRwczovL2FwaS5vcGVuYWkuY29tL2F1dGgiOnsiY2hhdGdwdF9hY2NvdW50X2lkIjoiYWNjdCJ9fQ.s";
        Result r = run(cfg);
        CHECK(r.exc.empty(), "codex: no exception (" + r.exc + ")");
        CHECK(r.tokens == "hey", "codex: tokens");
        CHECK(r.stats.promptTokens == 7 && r.stats.completionTokens == 3, "codex: usage");
    }

    if (g_failures) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "provider-wire-test: all checks passed\n";
    return 0;
}
