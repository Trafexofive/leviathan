// A secret typed into an ask card: the model gets a handle, the tools that may
// have it get the value, and it stands in no file, no history and no card.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "src/core/agent.hpp"
#include "src/core/secrets.hpp"
#include "src/relics/reliquary.hpp"
#include "src/testing/scripted_provider.hpp"
#include "src/tools/builtins/exec_bg.hpp"
#include "src/tools/registry.hpp"
#include "src/utils/process.hpp"

using namespace leviathan;
namespace fs = std::filesystem;

namespace {
int passed = 0, failures = 0;
void check(bool ok, const std::string& name, const std::string& got = {}) {
    ok ? ++passed : ++failures;
    if (!ok) std::cout << "  FAIL: " << name << (got.empty() ? "" : "\n    got: " + got.substr(0, 500)) << "\n";
}
bool has(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }
std::string json(const Json::Value& v) {
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    w["emitUTF8"] = true;
    return Json::writeString(w, v);
}

// Everything a shell, an address or a JSON text could trip over.
const std::string kNasty = "p'a\"s$HOME`id`\\n &%x;{}#é!";

void shell() {
    SecretVault v;
    check(v.keep("api-key", kNasty) == "{{secret:api_key}}", "the handle is a word");
    const std::string h = "{{secret:api_key}}";
    for (const auto& [name, cmd] : std::vector<std::pair<std::string, std::string>>{
             {"plain", "printf %s " + h},
             {"in double quotes", "printf %s \"" + h + "\""},
             {"in single quotes", "printf %s '" + h + "'"},
             {"in $() in double quotes", "printf %s \"$(printf %s '" + h + "')\""},
             {"in backticks", "printf %s \"`printf %s \"" + h + "\"`\""},
             {"after a comment with an apostrophe", "# don't\nprintf %s '" + h + "'"},
             {"in a subshell, after a quote", "(echo it\\'s >/dev/null; printf %s " + h + ")"},
             {"by its variable in a here-document", "cat <<E | tr -d '\\n'\n$LEVIATHAN_SECRET_api_key\nE"}}) {
        Json::Value env(Json::objectValue);
        std::string err;
        process::Spec spec;
        spec.shell = true;
        spec.command = v.fillShell(cmd, env, err);
        for (const auto& k : env.getMemberNames()) spec.env[k] = env[k].asString();
        const auto r = process::run(spec);
        check(err.empty() && r.stdoutText == kNasty && !has(spec.command, "p'a"), "shell: " + name, err + spec.command + " -> " + r.stdoutText + r.stderrText);
    }
    Json::Value env(Json::objectValue);
    std::string err;
    v.fillShell("cat <<'E'\n" + h + "\nE", env, err);
    check(has(err, "$LEVIATHAN_SECRET_api_key"), "a here-document says what to write instead", err);
}

void redacting() {
    SecretVault v;
    v.keep("token", "abcd-1234");
    v.keep("long", "abcd-1234-xyz");
    v.keep("pin", "42");
    check(v.redact("x abcd-1234-xyz abcd-1234 42") == "x {{secret:long}} {{secret:token}} 42", "the longer one wins, a tiny one is left", v.redact("x abcd-1234-xyz abcd-1234 42"));
    check(v.redact("line\nabcd-12", true) == "line\n" && v.redact("line\nabcd-12") == "line\nabcd-12", "half a secret at the end of a live text waits");
    v.keep("token", "fresh/+=value");
    check(v.fill("{{secret:token}} {{secret:nope}}") == "fresh/+=value {{secret:nope}}", "asked again, the newer value is used");
    check(v.fill("https://h/?k={{secret:token}}", true) == "https://h/?k=fresh%2F%2B%3Dvalue", "an address quotes it");
    check(v.redact("abcd-1234 fresh%2F%2B%3Dvalue") == "{{secret:token}} {{secret:token}}", "the old value and the quoted one go too");
    v.keep("a b", "value-one");
    v.keep("a-b", "value-two");
    check(v.fill("{{secret:a_b}}{{secret:a_b_2}}") == "value-onevalue-two", "two ids, two handles");
    const auto clean = v.cleaner();
    v.clear();
    check(v.empty() && v.redact("value-one") == "value-one" && clean("value-one", false) == "{{secret:a_b}}", "cleared, and a job that is left still cleans");
}

class Echo : public relics::Relic {
   public:
    const std::string& name() const override { return name_; }
    std::vector<std::string> endpoints() const override { return {"login"}; }
    relics::RelicResult handle(const std::string&, const Json::Value& p) override {
        got = json(p);
        auto r = relics::RelicResult::ok();
        r.data["said"] = "you sent " + p["token"].asString();
        return r;
    }
    std::string got;

   private:
    std::string name_ = "echo_relic";
};

// The whole way: a model that asks, uses what it got, and a session on disk.
void agent(const fs::path& home) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&a), len) || listen(fd, 4) || getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len))
        return check(false, "a local server starts");
    std::mutex mu;
    std::string asked;
    std::thread server([&] {
        for (int c; (c = accept(fd, nullptr, nullptr)) >= 0; close(c)) {
            char buf[4096];
            const ssize_t n = read(c, buf, sizeof(buf));
            const std::string req(buf, n > 0 ? static_cast<size_t>(n) : 0);
            {
                std::lock_guard<std::mutex> l(mu);
                asked += req;
            }
            const std::string r = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: " + std::to_string(req.size()) + "\r\n\r\n" + req;
            if (write(c, r.data(), r.size()) < 0) continue;
        }
    });

    auto relic = std::make_shared<Echo>();
    relics::Reliquary::instance().registerRelic(relic);
    tools::registerDefaults();
    const std::string url = "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port)) + "/", secret = "s3cr3t'$x/+=";
    auto act = [](const std::string& type, const std::string& name, const std::string& id, const std::string& args) {
        return "<action type=\"" + type + "\" name=\"" + name + "\" id=\"" + id + "\">" + args + "</action>";
    };
    auto sp = std::make_shared<testing::ScriptedProvider>(std::deque<std::string>{
        act("tool", "ask_tool", "a", R"({"title":"Log in","cards":[{"id":"token","type":"secret","title":"The token"},{"id":"host","type":"text","title":"Host"}]})"),
        act("tool", "exec", "b", R"({"command":"printf %s '{{secret:token}}' > out.txt; echo got {{secret:token}}"})") +
            act("tool", "web_fetch", "c", "{\"url\":\"" + url + "?k={{secret:token}}\",\"headers\":{\"Authorization\":\"Bearer {{secret:token}}\"}}") +
            act("relic", "echo_relic", "d", R"({"endpoint":"login","token":"{{secret:token}}"})") +
            act("tool", "fs_write", "e", R"({"path":"env.txt","content":"T={{secret:token}}"})") +
            act("tool", "fs_read", "f", R"({"path":"out.txt"})") +
            act("tool", "exec", "g", R"({"command":"echo {{secret:other}}"})") +
            act("tool", "exec", "h", R"({"command":"echo {{secret:token}}; sleep 5","background":true})"),
        "<response final=\"true\">done</response>"});
    AgentConfig cfg;
    cfg.name = "secrets-test";
    cfg.provider = cfg.model = "scripted";
    cfg.iterationCap = 5;
    cfg.systemPromptText = "test";
    Agent agent(cfg, sp);
    for (const char* n : {"ask_tool", "exec", "web_fetch", "fs_write", "fs_read"}) {
        ToolDef def;
        def.name = n;
        def.isNative = true;
        agent.addTool(tools::Tool(def, tools::ToolRegistry::instance().get(n)));
    }
    agent.setAskToolHandler([&](const Json::Value&) {
        Json::Value r(Json::objectValue);
        r["success"] = true;
        r["results"]["token"] = secret;
        r["results"]["host"] = "example.org";
        return r;
    });
    agent.prompt("log in", "secrets-session");

    std::string history;
    for (const auto& h : agent.history()) history += h + "\n";
    std::string shown;
    for (const auto& e : agent.protocolEvents()) shown += e.result.summary + "\n" + e.action.body + "\n";
    std::ifstream in("out.txt");
    const std::string written((std::istreambuf_iterator<char>(in)), {});
    check(has(history, "token: {{secret:token}}  (kept from you") && has(history, "host: example.org"), "the model reads a handle", history);
    check(written == secret, "exec gets the value", written);
    check(has(history, "got {{secret:token}}"), "what exec prints is cleaned", history);
    check(has(asked, "Authorization: Bearer " + secret) && has(asked, "/?k=s3cr3t%27%24x%2F%2B%3D"), "web_fetch sends the value", asked);
    check(has(history, "Bearer {{secret:token}}") && has(history, "?k={{secret:token}}"), "a page that repeats it is cleaned", history);
    check(has(relic->got, secret) && has(history, "you sent {{secret:token}}"), "a relic gets it, and its reply is cleaned", relic->got);
    check(has(history, "fs_write can't use {{secret:token}}") && !fs::exists("env.txt"), "a tool that can't says so and does nothing", history);
    check(has(history, "there is no secret \"other\" here"), "a handle nobody filled is an error", history);
    check(!has(history, secret) && !has(shown, secret), "the value is in no history and on no card");
    check(has(shown, "The token  →  ••••••"), "the card shows dots", shown);
    const auto jobs = tools::builtins::BackgroundExec::instance().all();
    check(jobs.size() == 1, "the background job runs");
    for (const auto& j : jobs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::lock_guard<std::mutex> l(j->mu);
        check(has(j->shown(), "{{secret:token}}") && !has(j->shown() + j->label, "s3cr3t"), "its live page is cleaned", j->label + j->shown());
    }

    agent.saveSession("secrets-session");
    int files = 0;
    bool saved = false;
    for (const auto& f : fs::recursive_directory_iterator(home)) {
        if (!f.is_regular_file()) continue;
        ++files;
        std::ifstream one(f.path());
        const std::string text((std::istreambuf_iterator<char>(one)), {});
        saved = saved || has(text, "{{secret:token}}");
        check(!has(text, "s3cr3t"), "not in " + f.path().filename().string());
    }
    check(files > 0 && saved, "the saved session has the handle");

    // A child works with the secrets of the agent that started it.
    Agent child(cfg, std::make_shared<testing::ScriptedProvider>());
    {
        TlsRunGuard outer(&agent.runControl());
        TlsRunGuard inner(&child.runControl());
    }
    child.clearHistory();
    check(child.secrets().fill("{{secret:token}}") == secret, "a child agent uses the same handle");
    agent.clearHistory();
    check(agent.secrets().empty(), "a cleared chat forgets them");
    for (const auto& j : jobs) tools::builtins::BackgroundExec::instance().forget((j->stop = true, j->id));
    shutdown(fd, SHUT_RDWR);
    close(fd);
    server.join();
}
}  // namespace

int main() {
    const fs::path was = fs::current_path(), dir = fs::temp_directory_path() / ("lev-secrets-" + std::to_string(::getpid()));
    fs::create_directories(dir / "home");
    fs::create_directories(dir / "ws");
    fs::current_path(dir / "ws");
    setenv("HOME", (dir / "home").c_str(), 1);
    setenv("no_proxy", "127.0.0.1", 1);
    setenv("NO_PROXY", "127.0.0.1", 1);
    shell();
    redacting();
    agent(dir / "home");
    fs::current_path(was);
    fs::remove_all(dir);
    std::cout << "secrets: " << passed << "/" << (passed + failures) << " passed\n";
    return failures ? 1 : 0;
}
