// The builtin tools, called the way models call them: good input, near misses
// and bad input. An error has to say what to send instead.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#include "src/tools/builtins/artifact.hpp"
#include "src/tools/builtins/common.hpp"
#include "src/tools/builtins/exec.hpp"
#include "src/tools/builtins/exec_bg.hpp"
#include "src/tools/builtins/fs_read.hpp"
#include "src/tools/builtins/fs_write.hpp"
#include "src/tools/builtins/grep.hpp"
#include "src/tools/builtins/html_text.hpp"
#include "src/tools/builtins/json.hpp"
#include "src/tools/builtins/list.hpp"
#include "src/tools/builtins/net_policy.hpp"
#include "src/tools/builtins/sleep.hpp"
#include "src/tools/builtins/squeezer.hpp"
#include "src/tools/builtins/tree.hpp"
#include "src/tools/builtins/web_fetch.hpp"

namespace fs = std::filesystem;
namespace bi = leviathan::tools::builtins;

namespace {
int passed = 0, failures = 0;
void check(bool ok, const std::string& name, const std::string& got = {}) {
    ok ? ++passed : ++failures;
    if (!ok) std::cout << "  FAIL: " << name << (got.empty() ? "" : "\n    got: " + got.substr(0, 400)) << "\n";
}
Json::Value parse(const std::string& s) {
    Json::Value v;
    std::string err;
    std::istringstream in(s);
    Json::parseFromStream(Json::CharReaderBuilder(), in, &v, &err);
    return v;
}
using Tool = std::string (*)(const Json::Value&);
bool has(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }
// The tool works and its reply holds `want`; or, with ok false, fails and says `want`.
std::string run(const std::string& name, Tool t, const std::string& args, const std::string& want, bool ok = true) {
    const std::string raw = t(parse(args));
    const Json::Value r = parse(raw);
    std::string all;
    for (const char* k : {"content", "output", "stdout", "stderr", "results", "error", "diff"})
        if (r[k].isString()) all += r[k].asString() + "\n";
    if (r.isMember("result")) all += raw;
    check(r["success"].asBool() == ok && has(all, want), name, raw);
    return raw;
}
void put(const std::string& path, const std::string& text) { std::ofstream(path) << text; }
std::string get(const std::string& path) {
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void files() {
    fs::create_directories("src/deep");
    std::string hundred;
    for (int i = 1; i <= 100; ++i) hundred += "line " + std::to_string(i) + "\n";
    put("n.txt", hundred);
    put("src/a.cpp", "int one() {\n    return 1;\n}\n");
    put("src/deep/b.hpp", "struct Two {\n    int two;\n};\n");
    put("src/c.py", "def three():\n    return 3\n");

    run("fs_read numbers its lines", bi::fs_read, R"({"path":"n.txt","offset":5,"limit":2})", "6 | line 6");
    run("fs_read takes strings for numbers", bi::fs_read, R"({"file":"n.txt","offset":"99"})", "100 | line 100");
    run("a negative offset reads the end", bi::fs_read, R"({"path":"n.txt","offset":-3})", "98 | line 98");
    run("fs_read past the end says how long the file is", bi::fs_read, R"({"path":"n.txt","offset":500})", "100", false);
    run("fs_read names a missing file", bi::fs_read, R"({"path":"nope.txt"})", "nope.txt", false);

    run("fs_write makes a file", bi::fs_write, R"({"path":"new/w.txt","content":"a\nb\nc\n"})", "");
    check(get("new/w.txt") == "a\nb\nc\n", "and writes exactly what was sent");
    run("old_text alone replaces", bi::fs_write, R"({"path":"new/w.txt","old_text":"b","new_text":"B"})", "");
    check(get("new/w.txt") == "a\nB\nc\n", "and nothing else changes", get("new/w.txt"));
    run("text that isn't there is an error", bi::fs_write, R"({"path":"new/w.txt","old_text":"zzz","new_text":"y"})", "", false);
    put("new/d.txt", "x\nx\n");
    run("two matches are an error", bi::fs_write, R"({"path":"new/d.txt","old_text":"x","new_text":"y"})", "2", false);
    check(get("new/d.txt") == "x\nx\n", "and leave the file alone");
    run("an unknown op is an error", bi::fs_write, R"({"path":"new/d.txt","op":"explode","content":"y"})", "explode", false);
    run("insert_after", bi::fs_write, R"({"path":"new/w.txt","op":"insert_after","line":1,"content":"mid\n"})", "");
    check(get("new/w.txt") == "a\nmid\nB\nc\n", "goes after its line", get("new/w.txt"));

    run("grep gives file and line", bi::grep, R"({"pattern":"return","path":"src"})", "src/a.cpp:2");
    run("grep reads braces in a glob", bi::grep, R"({"pattern":"int","path":"src","glob":"*.{cpp,hpp}"})", "b.hpp:2");
    run("grep with no match is no failure", bi::grep, R"({"pattern":"zebra","path":"src"})", "");
    run("a broken pattern is an error", bi::grep, R"({"pattern":"(","path":"src"})", "literal", false);

    run("list finds by name", bi::list, R"({"path":"src","recursive":true,"pattern":"*.hpp"})", "b.hpp");
    run("tree draws folders", bi::tree, R"({"path":"src"})", "deep");
    run("squeezer keeps signatures", bi::squeezer, R"({"path":"src/a.cpp"})", "int one()");
    run("squeezer reads python", bi::squeezer, R"({"path":"src/c.py"})", "three");
}

void data() {
    run("json query", bi::json, R"({"data":"{\"a\":{\"b\":[1,2]}}","path":"a.b.1"})", "2");
    run("json takes a structure", bi::json, R"({"op":"keys","data":{"x":1,"y":2}})", "y");
    run("bad json says where", bi::json, R"({"op":"parse","data":"{\"a\":}"})", "ine 1", false);

    run("artifact stores", bi::artifact, R"({"key":"plan","content":"v one"})", "plan");
    run("artifact stores again", bi::artifact, R"({"key":"plan","content":"v two"})", "2");
    run("artifact gets the latest", bi::artifact, R"({"key":"plan"})", "v two");
    run("artifact gets one version", bi::artifact, R"({"op":"get","key":"plan","version":1})", "v one");
    run("artifact lists", bi::artifact, "{}", "plan");
    run("artifact search", bi::artifact, R"({"op":"search","query":"two"})", "plan");
    run("an unknown operation deletes nothing", bi::artifact, R"({"operation":"wipe","key":"plan"})", "wipe", false);
    run("a key can't leave the store", bi::artifact, R"({"op":"put","namespace":"../x","key":"k","content":"c"})", "", false);
    run("artifact delete", bi::artifact, R"({"op":"delete","key":"plan"})", "");
    run("and then it is gone", bi::artifact, R"({"op":"get","key":"plan"})", "plan", false);
}

void commands() {
    run("exec", bi::exec, R"({"command":"echo hi"})", "hi");
    run("exec keeps stderr", bi::exec, R"({"command":"echo bad >&2; exit 3"})", "bad", false);
    run("exec argv needs no quoting", bi::exec, R"({"argv":["printf","%s","a  b"]})", "a  b");
    run("a missing folder is an error", bi::exec, R"({"command":"true","cwd":"nowhere"})", "nowhere", false);
    run("no command is an error", bi::exec, "{}", "command", false);
    run("argv that is no list runs nothing", bi::exec, R"({"argv":{"a":"id"}})", "command", false);
    const auto t0 = std::chrono::steady_clock::now();
    run("exec stops in time", bi::exec, R"({"command":"sleep 20","timeout":1})", "", false);
    check(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5), "and doesn't wait for the command");

    const Json::Value r = parse(bi::exec(parse(R"({"command":"echo up; sleep 30","background":true})")));
    const std::string id = (r.isMember("session_id") ? r : r["result"])["session_id"].asString();
    check(!id.empty(), "a background command gets an id");
    usleep(300000);
    run("exec_output reads it while it runs", bi::execOutput, "{\"session_id\":\"" + id + "\"}", "up");
    run("exec_kill stops it", bi::execKill, "{\"session_id\":\"" + id + "\"}", "");
    run("an id that isn't there is an error", bi::execOutput, R"({"session_id":"bg-999"})", "bg-999", false);

    run("sleep", bi::sleep, R"({"ms":5})", "");
    run("sleep over its limit is an error", bi::sleep, R"({"seconds":500})", "max_ms", false);
    run("sleep wants a duration", bi::sleep, R"({"duration":"a while"})", "a while", false);
}

void web() {
    run("web_fetch wants http", bi::web_fetch, R"({"url":"ftp://x/y"})", "http", false);
    run("web_fetch wants a url", bi::web_fetch, "{}", "url", false);
    const std::string t = bi::htmlToText("<html><head><title>T</title><script>no()</script></head><body><h1>Head</h1>"
                                         "<p>a &amp; b</p><ul><li>one</li></ul></body></html>", "");
    check(has(t, "Head") && has(t, "a & b") && has(t, "one") && !has(t, "no()"), "a page comes back as text", t);
}

// Every request to it is answered with a redirect to the same port on "localhost".
void redirects() {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&a), len) || listen(fd, 4) ||
        getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len)) {
        check(false, "a local server starts");
        return;
    }
    const std::string port = std::to_string(ntohs(a.sin_port));
    std::thread server([&] {
        for (int c; (c = accept(fd, nullptr, nullptr)) >= 0; close(c)) {
            char buf[2048];
            const ssize_t n = read(c, buf, sizeof(buf));
            const bool end = n > 0 && has(std::string(buf, static_cast<size_t>(n)), "GET /end");
            const std::string r = end ? "HTTP/1.1 200 OK\r\nContent-Length: 7\r\nConnection: close\r\n\r\narrived"
                                      : "HTTP/1.1 302 Found\r\nLocation: http://localhost:" + port +
                                            "/end\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            if (write(c, r.data(), r.size()) < 0) continue;
        }
    });
    const std::string url = "http://127.0.0.1:" + port + "/";
    auto args = [&](const std::string& hosts) { return "{\"url\":\"" + url + "\"" + hosts + "}"; };
    setenv("no_proxy", "127.0.0.1,localhost", 1);
    setenv("NO_PROXY", "127.0.0.1,localhost", 1);
    run("a redirect is followed", bi::web_fetch, args(""), "arrived");
    run("both hosts allowed", bi::web_fetch, args(R"(,"_allowed_hosts":["127.0.0.1","localhost"])"), "arrived");
    run("a redirect to a host that isn't allowed stops", bi::web_fetch, args(R"(,"_allowed_hosts":["127.0.0.1"])"), "localhost", false);
    run("an empty list allows none", bi::web_fetch, args(R"(,"_allowed_hosts":[])"), "allowed_hosts", false);
    shutdown(fd, SHUT_RDWR);
    close(fd);
    server.join();

    check(!bi::net::hostIn("http://good.com:x@evil.com/", {"good.com"}), "a name before the @ is no host");
    check(bi::net::hostIn("https://api.good.com/x", {"good.com"}) && !bi::net::hostIn("https://notgood.com", {"good.com"}),
          "a host covers what is below it");
    sockaddr_in lan{}, meta{};
    lan.sin_family = meta.sin_family = AF_INET;
    inet_pton(AF_INET, "192.168.1.5", &lan.sin_addr);
    inet_pton(AF_INET, "169.254.169.254", &meta.sin_addr);
    bi::net::Policy open, tight;
    tight.block_private_ranges = true;
    auto no = [](const sockaddr_in& at, const bi::net::Policy& p) {
        return !bi::net::refuseAddress(reinterpret_cast<const sockaddr*>(&at), p).empty();
    };
    check(!no(lan, open) && no(lan, tight), "the home network is open unless the policy file closes it");
    check(no(meta, open), "the cloud credentials address is always closed");
}
}  // namespace

int main() {
    const fs::path was = fs::current_path(), dir = fs::temp_directory_path() / ("lev-builtins-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    fs::current_path(dir);
    files();
    data();
    commands();
    web();
    redirects();
    fs::current_path(was);
    fs::remove_all(dir);
    std::cout << "builtins: " << passed << "/" << (passed + failures) << " passed\n";
    return failures ? 1 : 0;
}
