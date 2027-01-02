// Signing in to Grok, renewing and signing out, against a fake sign-in server on
// 127.0.0.1. HOME is a fresh folder: no real credential is read or written.
#include <sys/stat.h>
#include <sys/wait.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "src/auth/auth_login.hpp"
#include "src/providers/generic_openai.hpp"
#include "src/testing/fake_http_server.hpp"

using namespace leviathan;
using namespace leviathan::providers;
namespace fs = std::filesystem;

static int g_failures = 0, g_checks = 0;
#define CHECK(cond, msg)                                                                            \
    do {                                                                                            \
        ++g_checks;                                                                                 \
        if (!(cond)) {                                                                              \
            std::cerr << "FAIL: " << (msg) << "  [" #cond "] line " << __LINE__ << "\n";            \
            ++g_failures;                                                                           \
        }                                                                                           \
    } while (0)

// What the fake server does, and what it saw.
struct World {
    std::mutex mu;
    std::string token = "pending pending slow yes";  // answers of the token server to the device code
    std::string page;                                // the address it sends people to
    std::string renew = "yes";                       // yes | over | broken | broken-once | lost
    int codeLives = 900, lives = 3600;
    int asked = 0, renewed = 0, revoked = 0, turns = 0, next = 1;
    std::string good = "access-0", refresh = "refresh-0";  // what it takes now
    std::string refusal;                                   // the API's answer to everybody
    std::vector<std::string> seen;                         // Authorization, in order
} w;

static void answer(Conn& c, int status, const std::string& body, const char* type = "application/json") {
    c.send("HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: " + type +
           "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
}

static bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

static std::string jwt(const std::string& claims) {
    static const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    uint32_t v = 0;
    int bits = 0;
    for (unsigned char ch : claims) {
        v = v << 8 | ch;
        for (bits += 8; bits >= 6; bits -= 6) out += abc[v >> (bits - 6) & 63];
    }
    if (bits) out += abc[v << (6 - bits) & 63];
    return "e30." + out + ".sig";
}

static void serve(Conn& c) {
    std::unique_lock<std::mutex> l(w.mu);
    if (c.path == "/oauth2/device/code") {
        CHECK(has(c.body, "client_id=b1a00492") && has(c.body, "referrer=leviathan") && has(c.body, "offline_access"), "device request");
        return answer(c, 200, "{\"device_code\":\"dev-1\",\"user_code\":\"ABCD-1234\",\"verification_uri\":\"" + w.page +
                                  "\",\"expires_in\":" + std::to_string(w.codeLives) + ",\"interval\":5}");
    }
    if (c.path == "/oauth2/token" && has(c.body, "device_code=dev-1")) {
        ++w.asked;
        std::istringstream in(w.token);
        std::string now, rest;
        in >> now;
        std::getline(in, rest);
        if (!rest.empty()) w.token = rest;
        if (now == "pending") return answer(c, 400, "{\"error\":\"authorization_pending\"}");
        if (now == "slow") return answer(c, 400, "{\"error\":\"slow_down\"}");
        if (now == "down") return answer(c, 503, "busy");
        if (now == "denied") return answer(c, 400, "{\"error\":\"access_denied\"}");
        if (now == "expired") return answer(c, 400, "{\"error\":\"expired_token\"}");
        return answer(c, 200, "{\"access_token\":\"" + w.good + "\",\"refresh_token\":\"" + w.refresh + "\",\"expires_in\":" +
                                  std::to_string(w.lives) + ",\"id_token\":\"" + jwt("{\"email\":\"me@example.com\"}") + "\"}");
    }
    if (c.path == "/oauth2/token") {
        ++w.renewed;
        if (w.renew == "broken" || w.renew == "broken-once") {
            if (w.renew == "broken-once") w.renew = "yes";
            return answer(c, 500, "oops");
        }
        if (w.renew == "lost") return;
        // It works once. A second try with the old one ends the sign-in.
        if (w.renew == "over" || !has(c.body, "refresh_token=" + w.refresh + "&")) return answer(c, 400, "{\"error\":\"invalid_grant\"}");
        const std::string n = std::to_string(w.next++);
        w.good = "access-" + n, w.refresh = "refresh-" + n;
        l.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));  // time for a second one to barge in
        return answer(c, 200, "{\"access_token\":\"access-" + n + "\",\"refresh_token\":\"refresh-" + n + "\",\"expires_in\":3600}");
    }
    if (c.path == "/oauth2/revoke") {
        ++w.revoked;
        return answer(c, 200, "{}");
    }
    // the API
    const size_t at = c.head.find("Authorization: Bearer ");
    const std::string key = at == std::string::npos ? "" : c.head.substr(at + 22, c.head.find("\r\n", at) - at - 22);
    w.seen.push_back(key);
    if (!w.refusal.empty()) return answer(c, 403, w.refusal);
    if (key != w.good && key != "env-key") return answer(c, 401, "{\"error\":\"The OAuth2 access token could not be validated.\"}");
    if (c.path == "/v1/models") return answer(c, 200, "{\"data\":[{\"id\":\"grok-4.5\"}]}");
    ++w.turns;
    answer(c, 200, "data: {\"choices\":[{\"delta\":{\"content\":\"hello\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n", "text/event-stream");
}

static auth::Account account(int64_t left, int64_t lifetime = 3600) {
    std::lock_guard<std::mutex> l(w.mu);
    auth::Account a;
    a.provider = "xai", a.oauth = true, a.client = "client";
    a.access = w.good, a.refresh = w.refresh;
    a.expires = auth::now() + left, a.lifetime = lifetime;
    return a;
}
static void put(const auth::Account& a) {
    std::string err;
    CHECK(auth::saveAccount(a, err), err);
}
static void reset(const std::string& renew = "yes") {
    std::lock_guard<std::mutex> l(w.mu);
    w.renew = renew;
    w.renewed = w.turns = w.revoked = w.asked = 0;
    w.seen.clear();
    w.refusal.clear();
}
// A new pair at the server, so that one test's dead network isn't the next one's.
static void fresh() {
    std::lock_guard<std::mutex> l(w.mu);
    const std::string n = std::to_string(w.next++);
    w.good = "access-" + n, w.refresh = "refresh-" + n;
}

static std::string turn(GenericOpenAIClient& c, std::string* said = nullptr) {
    try {
        c.generateStream({ChatMessage::user("hi")}, [&](const std::string& t, bool) { if (said) *said += t; });
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}
static std::string slurp(const std::string& p) {
    std::ifstream f(p);
    return {std::istreambuf_iterator<char>(f), {}};
}
static auth::Progress sign(const std::string& token, int* shown = nullptr, std::string* notes = nullptr) {
    {
        std::lock_guard<std::mutex> l(w.mu);
        w.token = token;
    }
    return auth::signIn(*auth::provider("grok"), [&](const auth::Progress& p) {
        if (p.stage == auth::Progress::Stage::Waiting && shown && p.code == "ABCD-1234") ++*shown;
        if (notes) *notes += p.note;
    }, {});
}

int main(int argc, char** argv) {
    // Another leviathan, for the test with several of them.
    if (argc > 1 && std::string(argv[1]) == "ask") {
        const auto c = auth::forRequest("xai", "XAI_API_KEY");
        std::cout << c.key << std::endl;
        return c.problem.empty() ? 0 : 1;
    }
    using Stage = auth::Progress::Stage;
    char dir[] = "/tmp/leviathan-login-XXXXXX";
    const std::string home = ::mkdtemp(dir);
    setenv("HOME", home.c_str(), 1);
    for (const char* v : {"XDG_CONFIG_HOME", "XAI_API_KEY", "XAI_AUTH_TOKEN", "DISPLAY", "WAYLAND_DISPLAY"}) unsetenv(v);
    FakeServer srv(serve);
    setenv("LEVIATHAN_AUTH_TEST_URL", srv.url().c_str(), 1);
    w.page = srv.url() + "/device";
    const std::string store = auth::storePath();
    auth::Account a;

    // ── signing in ──
    {
        int shown = 0;
        const auto r = sign("pending pending slow yes", &shown);
        CHECK(r.stage == Stage::Done && r.error.empty() && r.warning.empty(), r.error + r.warning);
        CHECK(shown >= 1 && w.asked == 4, "waits through pending and slow_down");
        CHECK(auth::loadAccount("xai", a) && a.access == "access-0" && a.refresh == "refresh-0" && a.who == "me@example.com", "kept");
        CHECK(a.expires > auth::now() + 3500 && a.lifetime >= 3590, "knows when it runs out");
        struct stat st {};
        ::stat(store.c_str(), &st);
        CHECK((st.st_mode & 0777) == 0600, "only for you");
        ::stat(fs::path(store).parent_path().c_str(), &st);
        CHECK((st.st_mode & 0777) == 0700, "and its folder");
        for (const auto& e : fs::directory_iterator(fs::path(store).parent_path()))
            CHECK(e.path().filename() == "auth.json" || e.path().filename() == "auth.json.lock", "nothing left beside it: " + e.path().string());
        const auto lines = auth::status();
        CHECK(lines.size() == 1 && has(lines[0], "me@example.com") && !has(lines[0], "access-") && !has(lines[0], "refresh-"), lines[0]);
    }
    const std::string before = slurp(store);
    CHECK(has(sign("denied").error, "you said no"), "denied");
    CHECK(has(sign("pending expired").error, "ran out"), "expired");
    {
        std::string notes;
        CHECK(sign("down pending yes", nullptr, &notes).stage == Stage::Done && has(notes, "HTTP 503"), "a server having a moment");
    }
    w.codeLives = 1;
    CHECK(has(sign("pending").error, "ran out"), "the code's own time");
    w.codeLives = 900;
    for (const char* bad : {"https://evil.example/x.ai", "https://x.ai.evil.example/", "http://accounts.x.ai/", "https://x.ai@evil.example/", "javascript:alert(1)"}) {
        w.page = bad;
        CHECK(has(sign("yes").error, "makes no sense"), std::string("not opened: ") + bad);
    }
    w.page = srv.url() + "/device";
    {
        // Stopped while it waits, and the network away from the start.
        const auto stopped = auth::signIn(*auth::provider("xai"), {}, [] { return w.asked > 0; });
        CHECK(stopped.stage == Stage::Failed, "stopped");
        setenv("LEVIATHAN_AUTH_TEST_URL", "http://127.0.0.1:1", 1);
        const auto r = sign("yes");
        CHECK(r.stage == Stage::Failed && has(r.error, "can't reach 127.0.0.1"), r.error);
        setenv("LEVIATHAN_AUTH_TEST_URL", "https://evil.example", 1);
        CHECK(auth::testServer().empty() && auth::endpoint("https://auth.x.ai/a") == "https://auth.x.ai/a", "a test server is only ever this machine");
        setenv("LEVIATHAN_AUTH_TEST_URL", srv.url().c_str(), 1);
    }
    CHECK(before.size() == slurp(store).size(), "a sign-in that failed leaves the old one");
    {
        w.refusal = "{\"error\":\"Your plan has no API access\"}";
        const auto r = sign("yes");
        CHECK(r.stage == Stage::Done && has(r.warning, "no API access"), "signed in, not served: " + r.warning);
        w.refusal.clear();
    }

    // ── renewing before it runs out: one for everybody ──
    for (int64_t left : {int64_t(100), int64_t(-50)}) {
        reset(), fresh(), put(account(left));
        std::vector<std::thread> ts;
        std::atomic<int> right{0};
        std::vector<FILE*> others;
        for (int i = 0; i < 4; ++i) others.push_back(::popen((std::string(argv[0]) + " ask").c_str(), "r"));
        for (int i = 0; i < 8; ++i)
            ts.emplace_back([&] {
                const auto c = auth::forRequest("xai", "XAI_API_KEY");
                std::lock_guard<std::mutex> l(w.mu);
                right += c.key == w.good && c.problem.empty();
            });
        for (auto& t : ts) t.join();
        for (FILE* f : others) {
            char line[64] = {};
            CHECK(std::fgets(line, sizeof line, f) != nullptr, "another leviathan answers");
            right += std::string(line) == w.good + "\n";
            ::pclose(f);
        }
        CHECK(w.renewed == 1 && right == 12, "one renewal for 8 sessions and 4 processes: " + std::to_string(w.renewed) + ", " + std::to_string(right));
        CHECK(auth::loadAccount("xai", a) && a.access == w.good && a.refresh == w.refresh, "and it is kept");
    }
    reset(), fresh(), put(account(400, 600));
    auth::forRequest("xai", "XAI_API_KEY");
    CHECK(w.renewed == 0, "one that lives ten minutes isn't renewed all the time");

    // ── a renewal in the middle of a turn ──
    const auto cfg = xaiConfig();
    CHECK(has(cfg.baseUrl, "127.0.0.1"), "the API is the fake one too");
    {
        reset(), fresh(), put(account(3000));
        fresh(), put([] { auto x = account(3000); x.access = "revoked"; return x; }());
        std::vector<std::unique_ptr<GenericOpenAIClient>> cs;
        for (int i = 0; i < 5; ++i) cs.push_back(std::make_unique<GenericOpenAIClient>(cfg));
        std::vector<std::string> said(5), errs(5);
        std::vector<std::thread> ts;
        for (size_t i = 0; i < 5; ++i) ts.emplace_back([&, i] { errs[i] = turn(*cs[i], &said[i]); });
        for (auto& t : ts) t.join();
        for (size_t i = 0; i < 5; ++i) CHECK(errs[i].empty() && said[i] == "hello", "refused, renewed, answered once: " + errs[i] + said[i]);
        CHECK(w.renewed == 1 && w.turns == 5, "one renewal for 5 refused turns: " + std::to_string(w.renewed));
    }
    {
        // A session that is open all along notices a sign-in and a sign-out.
        GenericOpenAIClient c(cfg);
        std::string said;
        CHECK(auth::signOut("grok", said) && said == "signed out of Grok" && w.revoked == 1, said);
        CHECK(!auth::loadAccount("xai", a) && !has(slurp(store), "access-"), "gone from the file");
        const std::string e = turn(c);
        CHECK(w.seen.back().empty() && has(e, "HTTP 401") && has(e, "/login"), "signed out means no token: " + e);
        put(account(3000));
        CHECK(turn(c).empty(), "signed in again");
        CHECK(c.listModels().size() == 1, "the model list is signed too");
        setenv("XAI_API_KEY", "env-key", 1);
        CHECK(turn(c).empty() && w.seen.back() == w.good, "your sign-in goes before XAI_API_KEY");
        auth::signOut("xai", said);
        CHECK(turn(c).empty() && w.seen.back() == "env-key", "and without it the key counts again");
        unsetenv("XAI_API_KEY");
        CHECK(auth::signOut("xai", said) && has(said, "not signed in"), said);
    }

    // ── when it can't be renewed ──
    {
        reset("over"), fresh(), put(account(-10));
        setenv("XAI_API_KEY", "env-key", 1);
        GenericOpenAIClient c(cfg);
        std::string e = turn(c);
        CHECK(has(e, "HTTP 401") && has(e, "sign-in is over") && has(e, "/login"), e);
        CHECK(w.seen.empty(), "a paid key doesn't step in unasked");
        turn(c);
        CHECK(w.renewed == 1, "and the server isn't asked again");
        CHECK(has(auth::status()[0], "over"), auth::status()[0]);
        unsetenv("XAI_API_KEY");
    }
    {
        reset("broken"), fresh(), put(account(-10));
        GenericOpenAIClient c(cfg);
        c.setRetryPolicy(0, 1, 1, 1);
        const std::string e = turn(c);
        CHECK(has(e, "CURL error") && has(e, "couldn't be renewed") && w.renewed == 3, e);
        turn(c);
        CHECK(w.renewed == 3, "the other sessions don't all try as well");
        CHECK(auth::loadAccount("xai", a) && a.ended.empty(), "and it isn't over");
        reset("broken"), fresh(), put(account(100));
        CHECK(turn(c).empty() && w.turns == 1, "one that still works for a while is used");
        reset("broken-once"), fresh(), put(account(-10));
        CHECK(turn(c).empty() && w.renewed == 2, "a hiccup is tried again");
        reset("lost"), fresh(), put(account(-10));
        CHECK(has(turn(c), "couldn't be renewed") && w.renewed == 1, "an answer that got lost isn't: the token may be spent");
        setenv("LEVIATHAN_AUTH_TEST_URL", "http://127.0.0.1:1", 1);
        reset(), fresh(), put(account(-10));
        GenericOpenAIClient off(xaiConfig());
        const std::string none = turn(off);
        CHECK(has(none, "CURL error") && has(none, "can't reach"), none);
        setenv("LEVIATHAN_AUTH_TEST_URL", srv.url().c_str(), 1);
        CHECK(auth::loadAccount("xai", a) && a.ended.empty(), "no network is no reason to sign in again");
    }
    {
        // Refused for another reason: no renewal, and the provider's own words.
        reset(), fresh(), put(account(3000));
        w.refusal = "{\"error\":\"Your plan has no API access\"}";
        GenericOpenAIClient c(cfg);
        const std::string e = turn(c);
        CHECK(has(e, "HTTP 403") && has(e, "no API access") && w.renewed == 0, e);
        w.refusal.clear();
        auto other = cfg;
        other.baseUrl = "http://localhost:" + srv.url().substr(17);
        w.seen.clear();
        GenericOpenAIClient stray(other);
        CHECK(has(turn(stray), "not for localhost") && w.seen.empty(), "the token goes to the provider and nowhere else");
    }

    // ── the file ──
    {
        std::string err;
        std::ofstream(store) << "{\"version\":1,\"mine\":[1,2],\"accounts\":{\"other\":{\"type\":\"key\",\"key\":\"k\"}}}";
        ::chmod(store.c_str(), 0644);
        put(account(3000));
        const std::string t = slurp(store);
        struct stat st {};
        ::stat(store.c_str(), &st);
        CHECK(has(t, "mine") && has(t, "other") && (st.st_mode & 0777) == 0600, "what we don't know stays, and it is closed again");
        const std::string real = home + "/dotfiles.json";
        fs::rename(store, real);
        fs::create_symlink(real, store);
        put(account(2000));
        CHECK(fs::is_symlink(store) && has(slurp(real), w.good), "a link stays a link");
        fs::remove(store);
        std::ofstream(store) << "{ not json";
        CHECK(!auth::saveAccount(account(1), err) && has(err, "nothing is written over it") && slurp(store) == "{ not json", err);
        CHECK(!auth::status().empty() && has(auth::status()[0], "nothing is written over it"), "and it says so");
        fs::remove(store);
    }

    // ── the places that were read before ──
    {
        fs::create_directories(home + "/.grok");
        std::ofstream(home + "/.grok/auth.json")
            << "{\"https://auth.x.ai::b1a00492-073a-47ea-816f-4c329264a828\":{\"key\":\"grok-old\",\"expires_at\":\"2020-01-02T03:04:05.123Z\"},"
               "\"https://accounts.x.ai/sign-in\":{\"key\":\"grok-good\",\"expires_at\":\"2999-01-02T03:04:05Z\"}}";
        const auto c = auth::lookup("xai", "XAI_API_KEY");
        CHECK(c.key == "grok-good" && !c.own && c.source == "~/.grok/auth.json", "the Grok CLI's own date counts: " + c.key);
        setenv("XAI_API_KEY", "env-key", 1);
        CHECK(auth::lookup("xai", "XAI_API_KEY").key == "env-key", "the environment first");
        unsetenv("XAI_API_KEY");
    }
    fs::remove_all(home);
    std::cout << (g_failures ? "FAILED " : "ok ") << g_checks - g_failures << "/" << g_checks << " login checks\n";
    return g_failures != 0;
}
