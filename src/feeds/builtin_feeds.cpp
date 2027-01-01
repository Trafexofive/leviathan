// =============================================================================
// Built-in feeds: a few that do a lot. Each takes its setup from the agent's
// import (`{use: watch, as: build_log, with: {file: build.log}}`), so one feed
// serves many agents. The parameters are the schemas at the end of this file;
// manifests/built-in/feeds/*/feed.yml says the same to a reader, and
// test-feeds compares the two.
// =============================================================================

#include <arpa/inet.h>
#include <fcntl.h>
#include <glob.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <regex>
#include <set>
#include <sstream>
#include <string>

#include "../tools/builtins/exec_bg.hpp"
#include "../utils/process.hpp"
#include "feed_engine.hpp"

namespace fs = std::filesystem;

namespace leviathan::feeds {
namespace {

using Json::Value;

// ── Small helpers ──

std::string trimmed(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    size_t at = 0;
    while (at < s.size() && std::isspace(static_cast<unsigned char>(s[at])))
        ++at;
    return s.substr(at);
}

std::vector<std::string> split(const std::string& text, char by = '\n') {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, by);)
        out.push_back(part);
    return out;
}

std::string joined(const std::vector<std::string>& parts, const std::string& with = ", ") {
    std::string out;
    for (const auto& p : parts)
        out += (out.empty() ? "" : with) + p;
    return out;
}

// "a, b, c and 4 more"
std::string some(const std::vector<std::string>& parts, size_t limit) {
    if (parts.size() <= limit)
        return joined(parts);
    return joined({parts.begin(), parts.begin() + static_cast<long>(limit)}) + " and " +
           std::to_string(parts.size() - limit) + " more";
}

Value list(const std::vector<std::string>& parts) {
    Value v(Json::arrayValue);
    for (const auto& p : parts)
        v.append(p);
    return v;
}

std::string slurp(const fs::path& path, size_t cap = 1 << 20) {
    std::ifstream in(path, std::ios::binary);
    std::string s(cap, '\0');
    in.read(s.data(), static_cast<std::streamsize>(cap));
    s.resize(static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    return s;
}

struct Ran {
    bool ok = false;
    int code = -1;
    bool late = false;
    std::string out, err;
};

Ran ran(std::vector<std::string> argv, const std::string& cwd = "", int timeoutMs = 4000) {
    process::Spec spec;
    spec.argv = std::move(argv);
    spec.cwd = cwd;
    spec.env = {{"LC_ALL", "C.UTF-8"}};
    spec.timeoutMs = timeoutMs;
    const auto r = process::run(spec);
    return {r.success(), r.exitCode, r.timedOut, r.stdoutText, trimmed(r.stderrText)};
}

std::string size(double bytes) {
    char buf[32];
    const char* unit = "KMGTP";
    bytes /= 1024;
    while (bytes >= 1024 && unit[1]) {
        bytes /= 1024;
        ++unit;
    }
    snprintf(buf, sizeof buf, bytes < 10 ? "%.1f %ciB" : "%.0f %ciB", bytes, *unit);
    return buf;
}

std::string span(double secs) {
    if (secs < 90) return std::to_string(static_cast<long>(secs)) + "s";
    if (secs < 5400) return std::to_string(static_cast<long>(secs / 60)) + "m";
    if (secs < 129600) return std::to_string(static_cast<long>(secs / 3600)) + "h";
    return std::to_string(static_cast<long>(secs / 86400)) + "d";
}

std::string local(time_t t, const char* format) {
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[96];
    strftime(buf, sizeof buf, format, &tm);
    return buf;
}

// What a feed says: lines for the prompt, data for an action or a workflow.
struct Answer {
    std::vector<std::string> lines;
    Value data{Json::objectValue};

    void say(const std::string& what, const std::string& text) {
        lines.push_back(what.empty() ? text : what + ": " + text);
    }
    FeedResult done() const { return {"", joined(lines, "\n"), Feed::compact(data), true}; }
};

FeedResult failed(const std::string& why) { return {"", why, "{}", false}; }

std::set<std::string> wanted(const Value& show, const std::set<std::string>& known) {
    std::set<std::string> out;
    for (const auto& s : show.isArray() ? show : Value(Json::arrayValue)) {
        if (!known.count(s.asString()))
            throw std::runtime_error("show has no " + s.asString() + "; known: " +
                                     joined({known.begin(), known.end()}));
        out.insert(s.asString());
    }
    if (show.isString())
        out = wanted(list(split(show.asString(), ',')), known);
    return out;
}

// Files under a directory, without what tools put there.
void walk(const fs::path& root, size_t cap, const std::function<void(const fs::path&, const struct stat&)>& each) {
    static const std::set<std::string> skip = {".git", "node_modules", "build", "target", "dist", "vendor",
                                               ".venv", "venv", "__pycache__", ".cache", ".leviathan"};
    std::error_code ec;
    size_t seen = 0;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end && seen < cap; it.increment(ec)) {
        struct stat st{};
        if (lstat(it->path().c_str(), &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (skip.count(it->path().filename().string()))
                it.disable_recursion_pending();
            continue;
        }
        ++seen;
        if (S_ISREG(st.st_mode))
            each(it->path(), st);
    }
}

// ── clock ──

FeedResult clock(const FeedContext& ctx) {
    const time_t t = time(nullptr);
    const std::string to = ctx.params.get("precision", "minute").asString();
    const std::string day = local(t, "%A %Y-%m-%d");
    Answer a;
    // A finer clock than asked for would change the prompt on every step.
    if (to == "day") a.say("", day);
    else a.say("", day + local(t, to == "second" ? " %H:%M:%S %z (%Z)" : " %H:%M %z (%Z)"));
    a.data["iso8601"] = local(t, "%Y-%m-%dT%H:%M:%S%z");
    a.data["unix"] = static_cast<Json::Int64>(t);
    a.data["date"] = local(t, "%Y-%m-%d");
    a.data["time"] = local(t, "%H:%M:%S");
    a.data["weekday"] = local(t, "%A");
    return a.done();
}

// ── workspace ──

void gitState(const std::string& dir, const std::set<std::string>& show, size_t limit, Answer& a) {
    // No optional locks: the user may be committing right now.
    auto git = [&](std::vector<std::string> args) {
        args.insert(args.begin(), {"git", "--no-optional-locks"});
        return ran(args, dir);
    };
    const Ran st = git({"status", "--porcelain=v2", "--branch", "--show-stash"});
    Value& d = a.data["git"];
    if (!st.ok) {
        d = Value();
        a.say("git", st.late ? "no answer in time" : "not a repository");
        return;
    }
    const auto where = split(git({"rev-parse", "--show-toplevel", "--absolute-git-dir"}).out);
    std::string branch, oid, upstream, ahead, behind;
    std::vector<std::string> changed;
    for (const auto& line : split(st.out)) {
        const auto f = split(line, ' ');
        if (line.rfind("# branch.head ", 0) == 0) branch = line.substr(14);
        else if (line.rfind("# branch.oid ", 0) == 0) oid = line.substr(13, 9);
        else if (line.rfind("# branch.upstream ", 0) == 0) upstream = line.substr(18);
        else if (line.rfind("# branch.ab ", 0) == 0 && f.size() > 3) ahead = f[2].substr(1), behind = f[3].substr(1);
        else if (line.rfind("# stash ", 0) == 0) d["stashes"] = std::atoi(line.c_str() + 8);
        else if (line[0] == '?') changed.push_back("?? " + line.substr(2));
        else if (line[0] == 'u' && f.size() > 10) changed.push_back("conflict " + joined({f.begin() + 10, f.end()}, " "));
        else if (line[0] == '1' && f.size() > 8) changed.push_back(f[1] + " " + joined({f.begin() + 8, f.end()}, " "));
        else if (line[0] == '2' && f.size() > 9) {
            std::string path = joined({f.begin() + 9, f.end()}, " ");
            changed.push_back(f[1] + " " + path.substr(0, path.find('\t')));
        }
    }
    std::string doing;
    if (where.size() > 1)
        for (const auto& [file, name] : std::map<std::string, std::string>{
                 {"MERGE_HEAD", "merging"}, {"rebase-merge", "rebasing"}, {"rebase-apply", "rebasing"},
                 {"CHERRY_PICK_HEAD", "cherry-picking"}, {"REVERT_HEAD", "reverting"}, {"BISECT_LOG", "bisecting"}})
            if (std::error_code ec; fs::exists(fs::path(where[1]) / file, ec))
                doing = name;
    if (branch == "(detached)") branch = "detached HEAD";
    d["root"] = where.empty() ? dir : where[0];
    d["branch"] = branch;
    d["commit"] = oid == "(initial)" ? "" : oid;
    d["changed"] = list(changed);
    if (!upstream.empty()) {
        d["upstream"] = upstream;
        d["ahead"] = std::atoi(ahead.c_str());
        d["behind"] = std::atoi(behind.c_str());
    }
    if (!doing.empty()) d["in_progress"] = doing;
    if (show.count("git")) {
        std::string line = branch + (oid == "(initial)" ? ", no commits yet" : " at " + oid);
        if (!upstream.empty())
            line += ahead == "0" && behind == "0" ? ", level with " + upstream
                                                  : ", " + ahead + " ahead and " + behind + " behind " + upstream;
        if (!doing.empty()) line += ", in the middle of " + doing;
        line += changed.empty() ? ", clean" : ", " + std::to_string(changed.size()) + " changed";
        if (d.isMember("stashes")) line += ", " + d["stashes"].asString() + " stashed";
        a.say("git", line);
        if (!where.empty() && where[0] != dir) a.say("root", where[0]);
    }
    if (show.count("changes") && !changed.empty())
        a.say("changes", some(changed, limit));
    if (show.count("commits") && oid != "(initial)") {
        const auto log = split(git({"log", "-" + std::to_string(std::min<size_t>(limit, 10)), "--format=%h %cs %s"}).out);
        d["commits"] = list(log);
        a.say("commits", "\n  " + joined(log, "\n  "));
    }
}

void projectShape(const fs::path& dir, Answer& a) {
    static const std::map<std::string, std::string> langs = {
        {".c", "C"}, {".h", "C/C++ headers"}, {".cpp", "C++"}, {".cc", "C++"}, {".hpp", "C++"}, {".py", "Python"},
        {".sh", "Bash"}, {".go", "Go"}, {".rs", "Rust"}, {".ts", "TypeScript"}, {".tsx", "TypeScript"},
        {".js", "JavaScript"}, {".lua", "Lua"}, {".kt", "Kotlin"}, {".java", "Java"}, {".sql", "SQL"}, {".gd", "GDScript"}};
    static const std::vector<std::pair<std::string, std::string>> builds = {
        {"Makefile", "make"}, {"CMakeLists.txt", "cmake"}, {"meson.build", "meson"}, {"Cargo.toml", "cargo"},
        {"go.mod", "go"}, {"package.json", "npm"}, {"pyproject.toml", "pyproject"}, {"gradlew", "gradle"},
        {"project.godot", "godot"}, {"docker-compose.yml", "compose"}, {"compose.yml", "compose"}, {"Dockerfile", "docker"}};
    std::map<std::string, double> bytes;
    double total = 0;
    walk(dir, 20000, [&](const fs::path& p, const struct stat& st) {
        if (auto it = langs.find(p.extension().string()); it != langs.end()) {
            bytes[it->second] += static_cast<double>(st.st_size);
            total += static_cast<double>(st.st_size);
        }
    });
    std::vector<std::pair<double, std::string>> order;
    for (const auto& [lang, n] : bytes) order.emplace_back(-n, lang);
    std::sort(order.begin(), order.end());
    std::vector<std::string> shares, tools, targets, docs;
    for (size_t i = 0; i < order.size() && i < 4; ++i)
        shares.push_back(order[i].second + " " + std::to_string(std::lround(-order[i].first * 100 / total)) + "%");
    for (const auto& [file, tool] : builds)
        if (fs::exists(dir / file) && (tools.empty() || tools.back() != tool)) tools.push_back(tool);
    static const std::regex target("^([a-zA-Z][\\w-]*)\\s*:(?!=)");
    for (const auto& line : split(slurp(dir / "Makefile", 200000)))
        if (std::smatch m; std::regex_search(line, m, target) &&
                           std::find(targets.begin(), targets.end(), m[1]) == targets.end())
            targets.push_back(m[1]);
    for (const char* f : {"AGENTS.md", "CLAUDE.md", "README.md", "CONTRIBUTING.md", "TODO.md"})
        if (fs::exists(dir / f)) docs.push_back(f);
    a.data["project"]["languages"] = list(shares);
    a.data["project"]["build"] = list(tools);
    a.data["project"]["make_targets"] = list(targets);
    a.data["project"]["docs"] = list(docs);
    std::vector<std::string> parts;
    if (!shares.empty()) parts.push_back(joined(shares));
    if (!tools.empty()) parts.push_back("built with " + joined(tools));
    if (!targets.empty()) parts.push_back("make targets " + some(targets, 20));
    if (!docs.empty()) parts.push_back("read first " + joined(docs));
    a.say("project", parts.empty() ? "no sources here" : joined(parts, "; "));
}

FeedResult workspace(const FeedContext& ctx) {
    const auto show = wanted(ctx.params["show"], {"path", "git", "changes", "commits", "recent", "project"});
    const auto limit = static_cast<size_t>(std::max(1, ctx.params.get("limit", 12).asInt()));
    std::error_code ec;
    const fs::path dir = fs::canonical(ctx.params.get("path", ".").asString(), ec);
    if (ec)
        return failed("no such directory: " + ctx.params["path"].asString());
    Answer a;
    a.data["path"] = dir.string();
    if (show.count("path")) a.say("path", dir.string());
    if (show.count("git") || show.count("changes") || show.count("commits"))
        gitState(dir.string(), show, limit, a);
    if (show.count("project")) projectShape(dir, a);
    if (show.count("recent")) {
        const double hours = ctx.params.get("hours", 24).asDouble();
        const time_t now = time(nullptr);
        std::vector<std::pair<time_t, std::string>> found;
        walk(dir, 50000, [&](const fs::path& p, const struct stat& st) {
            if (difftime(now, st.st_mtime) < hours * 3600)
                found.emplace_back(st.st_mtime, p.lexically_relative(dir).string());
        });
        std::sort(found.rbegin(), found.rend());
        std::vector<std::string> said;
        for (const auto& [t, p] : found) {
            said.push_back(p + " (" + span(difftime(now, t)) + " ago)");
            if (said.size() <= limit) a.data["recent"].append(p);
        }
        a.say("recent", said.empty() ? "nothing touched in " + span(hours * 3600) : some(said, limit));
    }
    return a.done();
}

// ── host ──

struct Part {
    std::string text;
    Value data;
    bool trouble = false;
};

Part hostOs() {
    utsname u{};
    uname(&u);
    std::string distro = "Linux";
    for (const auto& line : split(slurp("/etc/os-release")))
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            distro = line.substr(12);
            distro.erase(std::remove(distro.begin(), distro.end(), '"'), distro.end());
        }
    Part p;
    p.data["host"] = u.nodename;
    p.data["distro"] = distro;
    p.data["kernel"] = u.release;
    p.data["arch"] = u.machine;
    p.data["cores"] = static_cast<Json::Int64>(sysconf(_SC_NPROCESSORS_ONLN));
    p.data["uptime_secs"] = std::atof(slurp("/proc/uptime").c_str());
    p.text = std::string(u.nodename) + ", " + distro + ", kernel " + u.release + " " + u.machine + ", " +
             p.data["cores"].asString() + " cores, up " + span(p.data["uptime_secs"].asDouble());
    return p;
}

Part hostLoad() {
    double one = 0, five = 0;
    const std::string raw = slurp("/proc/loadavg");
    sscanf(raw.c_str(), "%lf %lf", &one, &five);
    const auto cores = static_cast<double>(std::max(1L, sysconf(_SC_NPROCESSORS_ONLN)));
    char buf[96];
    snprintf(buf, sizeof buf, "%.1f now, %.1f over 5m, on %.0f cores", one, five, cores);
    Part p{buf, {}, five > cores * 1.5};
    p.data["one"] = one;
    p.data["five"] = five;
    p.data["cores"] = cores;
    return p;
}

Part hostMemory(double warn) {
    std::map<std::string, double> kb;
    for (const auto& line : split(slurp("/proc/meminfo")))
        if (const size_t at = line.find(':'); at != std::string::npos)
            kb[line.substr(0, at)] = std::atof(line.c_str() + at + 1) * 1024;
    const double total = kb["MemTotal"], free = kb["MemAvailable"], swap = kb["SwapTotal"] - kb["SwapFree"];
    Part p{size(free) + " free of " + size(total), {}, total > 0 && (total - free) / total * 100 >= warn};
    if (swap > total * 0.02) p.text += ", " + size(swap) + " swapped out";
    p.data["total"] = total;
    p.data["available"] = free;
    p.data["swap_used"] = swap;
    return p;
}

Part hostDisk(double warn) {
    Part p;
    std::set<std::string> seen;
    std::vector<std::string> said;
    for (const auto& line : split(slurp("/proc/self/mounts"))) {
        const auto f = split(line, ' ');
        if (f.size() < 4 || f[0].rfind("/dev/", 0) != 0 || f[0].rfind("/dev/loop", 0) == 0 ||
            f[3].rfind("ro", 0) == 0 || !seen.insert(f[0]).second)
            continue;
        struct statvfs v{};
        struct stat st{};
        // A file bound into a container is not a disk to report.
        if (stat(f[1].c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || statvfs(f[1].c_str(), &v) != 0 || v.f_blocks == 0)
            continue;
        const double total = static_cast<double>(v.f_blocks) * static_cast<double>(v.f_frsize);
        const double left = static_cast<double>(v.f_bavail) * static_cast<double>(v.f_frsize);
        const double used = 100 - 100 * left / total;
        const bool full = used >= warn;
        p.trouble = p.trouble || full;
        said.push_back(f[1] + " " + size(left) + " free of " + size(total) + (full ? " NEARLY FULL" : ""));
        Value one;
        one["mount"] = f[1];
        one["free"] = left;
        one["total"] = total;
        one["used_pct"] = std::round(used);
        p.data.append(one);
    }
    p.text = said.empty() ? "no real disk in sight" : joined(said);
    return p;
}

Part hostGpu() {
    const Ran q = ran({"nvidia-smi", "--query-gpu=name,memory.used,memory.total,utilization.gpu,temperature.gpu",
                       "--format=csv,noheader,nounits"});
    Part p;
    if (!q.ok) {
        p.text = "no NVIDIA GPU answers here";
        return p;
    }
    std::vector<std::string> said, apps;
    for (const auto& line : split(q.out)) {
        auto f = split(line, ',');
        if (f.size() < 5) continue;
        for (auto& x : f) x = trimmed(x);
        const double used = std::atof(f[1].c_str()), total = std::atof(f[2].c_str()), heat = std::atof(f[4].c_str());
        said.push_back(f[0] + ", " + size((total - used) * 1048576) + " free of " + size(total * 1048576) + ", " + f[3] +
                       "% busy, " + f[4] + " C");
        p.trouble = p.trouble || heat >= 87;
        Value one;
        one["name"] = f[0];
        one["memory_used_mib"] = used;
        one["memory_total_mib"] = total;
        one["busy_pct"] = std::atof(f[3].c_str());
        one["temperature_c"] = heat;
        p.data.append(one);
    }
    for (const auto& line : split(ran({"nvidia-smi", "--query-compute-apps=process_name,used_memory",
                                       "--format=csv,noheader,nounits"}).out))
        if (const auto f = split(line, ','); f.size() > 1)
            apps.push_back(fs::path(f[0]).filename().string() + " " + trimmed(f[1]) + " MiB");
    p.text = joined(said, "; ") + (apps.empty() ? "" : ", used by " + some(apps, 5));
    return p;
}

bool hasSystemd() { return fs::exists("/run/systemd/system"); }

Part hostUnits() {
    Part p;
    if (!hasSystemd()) {
        p.text = "no systemd here";
        return p;
    }
    std::vector<std::string> bad;
    for (const std::string scope : {"--system", "--user"})
        for (const auto& line : split(ran({"systemctl", scope, "list-units", "--failed", "--plain", "--no-legend"}).out))
            if (const std::string unit = line.substr(0, line.find(' ')); !unit.empty())
                bad.push_back(unit + (scope == "--user" ? " (user)" : ""));
    p.data["failed"] = list(bad);
    p.trouble = !bad.empty();
    p.text = bad.empty() ? "none failed" : "failed: " + some(bad, 10);
    return p;
}

Part hostErrors() {
    Part p;
    if (!hasSystemd()) {
        p.text = "no journal here";
        return p;
    }
    std::map<std::string, int> from;
    int total = 0;
    static const std::regex who("\"SYSLOG_IDENTIFIER\":\"([^\"]*)\"");
    for (const auto& line : split(ran({"journalctl", "-q", "--no-pager", "-p", "err", "--since", "1 hour ago", "-n", "2000",
                                       "-o", "json", "--output-fields=SYSLOG_IDENTIFIER"}).out)) {
        std::smatch m;
        ++total;
        ++from[std::regex_search(line, m, who) ? m[1].str() : "unnamed"];
    }
    std::vector<std::pair<int, std::string>> order;
    for (const auto& [name, n] : from) order.emplace_back(-n, name), p.data["from"][name] = n;
    std::sort(order.begin(), order.end());
    std::vector<std::string> said;
    for (const auto& [n, name] : order) said.push_back(name + " " + std::to_string(-n));
    p.data["last_hour"] = total;
    p.trouble = total > 0;
    p.text = total == 0 ? "none in the last hour" : std::to_string(total) + " in the last hour: " + some(said, 6);
    return p;
}

Part hostContainers() {
    const Ran q = ran({"docker", "ps", "-a", "--format", "{{.Names}}\t{{.State}}\t{{.Status}}"});
    Part p;
    if (!q.ok) {
        p.text = "no Docker answers here";
        return p;
    }
    std::vector<std::string> up, bad;
    for (const auto& line : split(q.out)) {
        const auto f = split(line, '\t');
        if (f.size() < 3) continue;
        if (f[1] == "running") up.push_back(f[0]);
        if (f[1] == "restarting" || f[2].find("(unhealthy)") != std::string::npos) bad.push_back(f[0] + ", " + f[2]);
    }
    p.data["running"] = list(up);
    p.data["trouble"] = list(bad);
    p.trouble = !bad.empty();
    p.text = up.empty() ? "none running" : std::to_string(up.size()) + " running: " + some(up, 15);
    if (!bad.empty()) p.text += "; in trouble: " + joined(bad, "; ");
    return p;
}

Part hostPorts() {
    std::set<int> open, inside;
    for (const char* file : {"/proc/net/tcp", "/proc/net/tcp6"})
        for (const auto& line : split(slurp(file))) {
            char addr[40];
            unsigned port = 0, state = 0;
            if (sscanf(line.c_str(), " %*d: %39[0-9A-F]:%x %*[0-9A-F]:%*x %x", addr, &port, &state) != 3 || state != 0x0A)
                continue;
            const std::string a = addr;
            const bool own = (a.size() == 8 && a.substr(6) == "7F") || a == "00000000000000000000000001000000";
            (own ? inside : open).insert(static_cast<int>(port));
        }
    Part p;
    std::vector<std::string> o, i;
    for (int n : open) o.push_back(std::to_string(n)), p.data["reachable"].append(n);
    for (int n : inside) i.push_back(std::to_string(n)), p.data["local_only"].append(n);
    p.text = "reachable from outside " + (o.empty() ? "none" : some(o, 30)) + "; this machine only " + (i.empty() ? "none" : some(i, 30));
    return p;
}

FeedResult host(const FeedContext& ctx) {
    const double diskWarn = ctx.params.get("disk_warn", 90).asDouble(), memWarn = ctx.params.get("memory_warn", 90).asDouble();
    const std::vector<std::pair<std::string, std::function<Part()>>> parts = {
        {"os", hostOs}, {"load", hostLoad}, {"memory", [=] { return hostMemory(memWarn); }},
        {"disk", [=] { return hostDisk(diskWarn); }}, {"gpu", hostGpu}, {"units", hostUnits}, {"errors", hostErrors},
        {"containers", hostContainers}, {"ports", hostPorts}};
    std::set<std::string> known;
    for (const auto& [name, _] : parts) known.insert(name);
    const auto show = wanted(ctx.params["show"], known);
    const bool quiet = ctx.params.get("only_trouble", false).asBool();
    std::vector<std::pair<std::string, std::future<Part>>> asked;  // the slow ones wait for each other's programs, not for each other
    for (const auto& [name, fn] : parts)
        if (show.count(name)) asked.emplace_back(name, std::async(std::launch::async, fn));
    Answer a;
    std::vector<std::string> bad;
    for (auto& [name, f] : asked) {
        const Part p = f.get();
        a.data[name] = p.data;
        if (p.trouble) bad.push_back(name);
        if (!quiet || p.trouble) a.say(name, p.text);
    }
    a.data["trouble"] = list(bad);
    if (quiet && bad.empty()) a.say("", "no trouble with " + joined({show.begin(), show.end()}));
    return a.done();
}

// ── watch ──

// The news of one thing since the last turn. Asking in between reads the
// present state and leaves the mark where it is.
struct Watcher {
    const FeedContext& ctx;
    Answer& a;
    size_t lines = static_cast<size_t>(std::max(1, ctx.params.get("lines", 20).asInt()));
    int timeoutMs = std::max(1, ctx.params.get("timeout_secs", 5).asInt()) * 1000;

    // "open (was closed)" on the turn it changes.
    void state(const std::string& what, const std::string& now, const std::string& more = "") {
        Value& before = ctx.memory["state"][what];
        const bool changed = before.isString() && before.asString() != now;
        a.say(what, now + (changed ? " (was " + before.asString() + ")" : "") + (more.empty() ? "" : ", " + more));
        Value& d = a.data[what];
        d["state"] = now;
        d["changed"] = changed;
        if (ctx.turn) before = now;
    }

    std::string last(std::vector<std::string> all) const {
        if (all.size() > lines) all.erase(all.begin(), all.end() - static_cast<long>(lines));
        for (auto& l : all)
            if (l.size() > 400) l = l.substr(0, 400) + "…";
        return joined(all, "\n  ");
    }

    void file(const std::string& pattern) {
        glob_t g{};
        glob(pattern.c_str(), GLOB_TILDE | GLOB_BRACE, nullptr, &g);
        std::vector<std::string> paths(g.gl_pathv, g.gl_pathv + g.gl_pathc);
        globfree(&g);
        if (paths.empty()) return state(pattern, "not there");
        std::unique_ptr<std::regex> match;
        if (const std::string m = ctx.params.get("match", "").asString(); !m.empty())
            match = std::make_unique<std::regex>(m, std::regex::ECMAScript | std::regex::icase);
        size_t quiet = 0;
        for (const auto& path : paths) {
            struct stat st{};
            if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            Value& mark = ctx.memory["files"][path];
            const bool known = mark.isObject();
            auto from = known ? mark["at"].asInt64() : 0;
            const bool replaced = known && (mark["inode"].asUInt64() != st.st_ino || st.st_size < from);
            if (replaced || !ctx.turn) from = 0;
            constexpr Json::Int64 cap = 256 * 1024;
            const bool whole = from == 0;
            const auto start = std::max<Json::Int64>(from, st.st_size - cap);
            std::ifstream in(path, std::ios::binary);
            in.seekg(start);
            std::string text(static_cast<size_t>(st.st_size - start), '\0');
            in.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
            // Half a line is news once the other half is there.
            const size_t full = text.rfind('\n');
            const size_t take = full == std::string::npos ? (whole ? text.size() : 0) : full + 1;
            auto fresh = split(text.substr(0, take));
            const size_t read = fresh.size();
            if (match)
                fresh.erase(std::remove_if(fresh.begin(), fresh.end(), [&](const std::string& l) { return !std::regex_search(l, *match); }), fresh.end());
            if (ctx.turn) {
                mark = Value(Json::objectValue);
                mark["at"] = static_cast<Json::Int64>(start + static_cast<Json::Int64>(take));
                mark["inode"] = static_cast<Json::UInt64>(st.st_ino);
            }
            Value& d = a.data[path];
            d["new_lines"] = static_cast<Json::UInt64>(fresh.size());
            d["lines"] = list(fresh.size() > lines ? std::vector<std::string>(fresh.end() - static_cast<long>(lines), fresh.end()) : fresh);
            if (fresh.empty()) {
                ++quiet;
                if (paths.size() == 1)
                    a.say(path, (read ? std::to_string(read) + " new lines, none match" : "nothing new") +
                                    std::string(", last written ") + span(difftime(time(nullptr), st.st_mtime)) + " ago");
                continue;
            }
            std::string head = known && !replaced && ctx.turn ? std::to_string(fresh.size()) + " new" : "last of " + std::to_string(fresh.size());
            a.say(path, (replaced ? "started over, " : "") + head + (match ? " matching lines" : " lines") + "\n  " + last(fresh));
        }
        if (quiet && paths.size() > 1) a.say("", std::to_string(quiet) + " of " + std::to_string(paths.size()) + " files have nothing new");
    }

    void output(const std::string& what, const std::string& head, const std::string& text) {
        const std::string now = head + "\n" + text;
        Value& before = ctx.memory["output"][what];
        const bool same = ctx.turn && before.isString() && before.asString() == now;
        const auto all = split(trimmed(text));
        a.data[what]["changed"] = !same;
        a.data[what]["output"] = last(all);
        if (same) a.say(what, head + ", same as last turn" + (all.empty() ? "" : ": " + all.back().substr(0, 200)));
        else a.say(what, head + (all.empty() ? ", no output" : "\n  " + last(all)));
        if (ctx.turn) before = now;
    }

    void command(const std::string& cmd) {
        const Ran r = ran({"sh", "-c", cmd + " 2>&1"}, "", timeoutMs);
        a.data[cmd]["exit_code"] = r.code;
        output(cmd, r.late ? "no end after " + span(timeoutMs / 1000.0) : "exit " + std::to_string(r.code), r.out);
    }

    void url(const std::string& u) {
        const Ran r = ran({"curl", "-sS", "-m", std::to_string(timeoutMs / 1000), "--max-filesize", "1048576", "-w", "\n%{http_code}", "--", u}, "", timeoutMs + 1000);
        if (!r.ok) return output(u, "down", r.err);
        const size_t at = r.out.rfind('\n');
        a.data[u]["status"] = std::atoi(r.out.c_str() + at + 1);
        output(u, "HTTP " + r.out.substr(at + 1), r.out.substr(0, at));
    }

    void port(const std::string& where) {
        const size_t at = where.rfind(':');
        const std::string host = at == std::string::npos ? "127.0.0.1" : where.substr(0, at), p = where.substr(at == std::string::npos ? 0 : at + 1);
        addrinfo want{}, *found = nullptr;
        want.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), p.c_str(), &want, &found) != 0) return state("port " + where, "no such host");
        bool open = false;
        for (auto* i = found; i && !open; i = i->ai_next) {
            const int fd = socket(i->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (fd < 0) continue;
            int err = 0;
            socklen_t len = sizeof err;
            pollfd pf{fd, POLLOUT, 0};
            open = connect(fd, i->ai_addr, i->ai_addrlen) == 0 ||
                   (errno == EINPROGRESS && ::poll(&pf, 1, std::min(timeoutMs, 1000)) == 1 &&
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0);
            close(fd);
        }
        freeaddrinfo(found);
        state("port " + where, open ? "open" : "closed");
    }

    void processNamed(const std::string& who) {
        const bool pid = who.find_first_not_of("0123456789") == std::string::npos;
        std::vector<std::string> ids;
        double rss = 0;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator("/proc", ec)) {
            const std::string id = e.path().filename().string();
            if (id.find_first_not_of("0123456789") != std::string::npos) continue;
            if (pid ? id != who : trimmed(slurp(e.path() / "comm", 64)) != who.substr(0, 15)) continue;
            long pages = 0;
            if (sscanf(slurp(e.path() / "statm", 128).c_str(), "%*d %ld", &pages) != 1 || (pages == 0 && slurp(e.path() / "stat", 256).find(") Z") != std::string::npos))
                continue;  // gone, or only waiting to be collected
            ids.push_back(id);
            rss += static_cast<double>(pages) * static_cast<double>(sysconf(_SC_PAGESIZE));
        }
        state("process " + who, ids.empty() ? "not running" : "running", ids.empty() ? "" : "pid " + some(ids, 5) + ", " + size(rss));
    }

    void unit(const std::string& name) {
        if (!hasSystemd()) return state("unit " + name, "no systemd here");
        std::string now = trimmed(ran({"systemctl", "is-active", "--", name}).out);
        if (now == "inactive" || now.empty() || now == "unknown")
            if (const std::string mine = trimmed(ran({"systemctl", "--user", "is-active", "--", name}).out); mine == "active" || mine == "failed" || mine == "activating")
                now = mine;
        state("unit " + name, now.empty() ? "unknown" : now);
    }
};

FeedResult watch(const FeedContext& ctx) {
    Answer a;
    Watcher w{ctx, a};
    const std::vector<std::pair<const char*, void (Watcher::*)(const std::string&)>> kinds = {
        {"file", &Watcher::file}, {"command", &Watcher::command}, {"url", &Watcher::url},
        {"port", &Watcher::port}, {"process", &Watcher::processNamed}, {"unit", &Watcher::unit}};
    for (const auto& [kind, look] : kinds) {
        const Value& v = ctx.params[kind];
        for (const auto& one : v.isArray() ? v : v.isNull() ? Value(Json::arrayValue) : list({v.asString()}))
            (w.*look)(one.asString());
    }
    if (a.lines.empty())
        return failed("nothing to watch: set file, command, url, port, process or unit in the import's with:");
    return a.done();
}

// ── session ──

FeedResult session(const FeedContext& ctx) {
    const Value& g = ctx.agent;
    if (!g.isObject() || g.empty())
        return failed("no agent is asking");
    Answer a;
    const int step = g["iteration"].asInt(), cap = g["iteration_cap"].asInt();
    const double pct = g.get("used_pct", 0).asDouble(), cost = g["cost_usd"].asDouble(), most = g["max_cost_usd"].asDouble();
    char buf[128];
    std::vector<std::string> now;
    now.push_back("step " + std::to_string(step) + (cap > 0 ? " of " + std::to_string(cap) : ""));
    if (g["context_window"].asInt() > 0) {
        snprintf(buf, sizeof buf, "context %.0f%% of %d tokens", pct, g["context_window"].asInt());
        now.push_back(buf);
    }
    if (cost > 0 || most > 0) {
        snprintf(buf, sizeof buf, most > 0 ? "cost $%.2f of $%.2f" : "cost $%.2f", cost, most);
        now.push_back(buf);
    }
    a.say("", joined(now));
    if (cap > 0 && cap - step <= 2)
        a.say("", cap - step <= 0 ? "This is the last step: answer now." : "Nearly out of steps: finish and answer.");
    if (pct >= ctx.params.get("context_warn", 75).asDouble())
        a.say("", "The context is filling up: note what matters and finish, or compact.");
    std::vector<std::string> jobs;
    for (const auto& j : tools::builtins::BackgroundExec::instance().list()) {
        const std::string state = j["running"].asBool() ? "running" : "ended with " + j["exit_code"].asString();
        jobs.push_back(j["session_id"].asString() + " " + state + " (" + j["command"].asString().substr(0, 60) + ")");
        a.data["jobs"].append(j);
    }
    if (!jobs.empty()) a.say("background", some(jobs, 8));
    for (const char* k : {"iteration", "iteration_cap", "used_pct", "context_window", "prompt_tokens_est", "cost_usd", "max_cost_usd"})
        a.data[k] = g[k];
    return a.done();
}

// ── inbox ──

bool plainName(const std::string& s) {
    return !s.empty() && s[0] != '.' && s.find('/') == std::string::npos;
}

fs::path inboxDir(const Value& p) {
    return fs::path(p.get("path", ".leviathan/inbox").asString()) / p.get("box", "main").asString();
}

FeedResult inbox(const FeedContext& ctx) {
    const fs::path dir = inboxDir(ctx.params);
    const auto limit = static_cast<size_t>(std::max(1, ctx.params.get("limit", 5).asInt()));
    const auto chars = static_cast<size_t>(std::max(80, ctx.params.get("chars", 1200).asInt()));
    std::vector<fs::path> found;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file(ec) && plainName(e.path().filename().string())) found.push_back(e.path());
    std::sort(found.begin(), found.end(), [](const fs::path& x, const fs::path& y) {
        std::error_code e;
        return std::make_pair(fs::last_write_time(x, e), x) < std::make_pair(fs::last_write_time(y, e), y);
    });
    Answer a;
    a.data["waiting"] = static_cast<Json::UInt64>(found.size());
    for (size_t i = 0; i < found.size() && i < limit; ++i) {
        struct stat st{};
        stat(found[i].c_str(), &st);
        const std::string id = found[i].filename().string(), text = trimmed(slurp(found[i], chars + 1));
        Value one;
        one["id"] = id;
        one["text"] = text.substr(0, chars);
        a.data["messages"].append(one);
        a.say("", "[" + id + ", " + span(difftime(time(nullptr), st.st_mtime)) + " ago] " + text.substr(0, chars) +
                      (text.size() > chars ? "… (the rest is in " + found[i].string() + ")" : ""));
    }
    if (found.size() > limit) a.say("", std::to_string(found.size() - limit) + " more are waiting");
    if (found.empty() && !ctx.turn) a.say("", "no messages");  // a turn without mail stays silent
    return a.done();
}

Value inboxSaid(const std::string& error, const std::string& output = "") {
    Value r;
    r["success"] = error.empty();
    r[error.empty() ? "output" : "error"] = error.empty() ? output : error;
    return r;
}

Value inboxDone(const Value& p, Feed& self) {
    const std::string id = p.get("id", "").asString();
    const fs::path dir = inboxDir(self.setup().with);
    std::error_code ec;
    if (!plainName(id) || !fs::is_regular_file(dir / id, ec))
        return inboxSaid("no message " + id);
    fs::create_directories(dir / ".done", ec);
    fs::rename(dir / id, dir / ".done" / id, ec);
    return inboxSaid(ec ? ec.message() : "", id + " is done");
}

Value inboxSend(const Value& p, Feed& self) {
    const std::string to = p.get("to", "").asString(), text = p.get("text", "").asString();
    const Value& with = self.setup().with;
    if (!plainName(to) || text.empty())
        return inboxSaid("send needs to (a box name) and text");
    const fs::path dir = fs::path(with.get("path", ".leviathan/inbox").asString()) / to;
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string id = "from-" + with.get("box", "main").asString() + "-" + std::to_string(stamp) + ".md";
    std::ofstream(dir / ("." + id)) << text << "\n";  // hidden until it is whole
    fs::rename(dir / ("." + id), dir / id, ec);
    return inboxSaid(ec ? ec.message() : "", "left " + id + " for " + to);
}

// ── What each takes ──

constexpr const char* kClock = R"({"type":"object","properties":{
  "precision":{"type":"string","enum":["day","minute","second"],"default":"minute","description":"How finely to tell the time; second changes the prompt on every step"}}})";

constexpr const char* kWorkspace = R"({"type":"object","properties":{
  "show":{"type":"array","items":{"enum":["path","git","changes","commits","recent","project"]},"default":["path","git","changes"],"description":"Which parts: path, git, changes, commits, recent, project"},
  "limit":{"type":"integer","default":12,"description":"Most files or commits to name"},
  "hours":{"type":"number","default":24,"description":"How far back recent looks"},
  "path":{"type":"string","default":".","import_only":true,"description":"Directory to look at"}}})";

constexpr const char* kHost = R"({"type":"object","properties":{
  "show":{"type":"array","items":{"enum":["os","load","memory","disk","gpu","units","errors","containers","ports"]},"default":["load","memory","disk"],"description":"Which parts: os, load, memory, disk, gpu, units, errors, containers, ports"},
  "only_trouble":{"type":"boolean","default":false,"description":"Name only the parts that need attention"},
  "disk_warn":{"type":"number","default":90,"description":"Percent used from which a disk is trouble"},
  "memory_warn":{"type":"number","default":90,"description":"Percent used from which memory is trouble"}}})";

constexpr const char* kWatch = R"({"type":"object","properties":{
  "file":{"type":["string","array"],"import_only":true,"description":"Path or glob; shows the lines that are new since the last turn"},
  "command":{"type":["string","array"],"import_only":true,"description":"Shell command; shows its output when it changed"},
  "url":{"type":["string","array"],"import_only":true,"description":"Address; shows status and body when they changed"},
  "port":{"type":["string","array"],"import_only":true,"description":"host:port or a port on this machine; open or closed"},
  "process":{"type":["string","array"],"import_only":true,"description":"Process name or pid; running or not"},
  "unit":{"type":["string","array"],"import_only":true,"description":"systemd unit, system or user; its state"},
  "match":{"type":"string","default":"","description":"Only file lines that match this regular expression, any case"},
  "lines":{"type":"integer","default":20,"description":"Most lines to show of each"},
  "timeout_secs":{"type":"integer","default":5,"import_only":true,"description":"How long a command, url or port may take"}}})";

constexpr const char* kSession = R"({"type":"object","properties":{
  "context_warn":{"type":"number","default":75,"description":"Percent of the context window from which to say so"}}})";

constexpr const char* kInbox = R"({"type":"object","properties":{
  "box":{"type":"string","default":"main","import_only":true,"description":"Whose messages: a folder under path"},
  "path":{"type":"string","default":".leviathan/inbox","import_only":true,"description":"Where the boxes are"},
  "limit":{"type":"integer","default":5,"description":"Most messages to show"},
  "chars":{"type":"integer","default":1200,"description":"Most characters of one message"}}})";

Value rereads(const Value&, Feed& self) {
    const FeedResult r = self.poll();
    Value out;
    out["success"] = r.ok;
    out[r.ok ? "output" : "error"] = r.summary;
    if (r.ok) out["data"] = r.json;
    return out;
}

}  // namespace

void registerFeeds() {
    auto& engine = FeedEngine::instance();
    auto add = [&](const char* name, const char* schema, FeedPollFn fn, int every = 0, std::vector<std::string> show = {}) {
        Feed feed(name, std::move(fn));
        feed.setSchema(schema);
        if (!show.empty())
            feed.setDefault("show", list(show));
        feed.setInterval(every);
        const std::string n = name;
        feed.setRemembers(n == "watch" || n == "inbox");
        feed.setIsolated(n == "watch" || n == "host" || n == "workspace");
        if (n == "inbox") {
            feed.registerToolSpec({"done", "Put a message away once you have dealt with it", R"({"id":"string"})", ""});
            feed.registerTool("done", FeedSelfToolFn(inboxDone));
            feed.registerToolSpec({"send", "Leave a message for another agent's box", R"({"to":"string","text":"string"})", ""});
            feed.registerTool("send", FeedSelfToolFn(inboxSend));
        }
        if (n == "working_directory" || n == "system_clock") {
            feed.registerToolSpec({"refresh", "Read it again now", "", ""});
            feed.registerTool("refresh", FeedSelfToolFn(rereads));
        }
        engine.registerFeed(std::move(feed));
    };
    add("clock", kClock, clock);
    add("workspace", kWorkspace, workspace);
    add("host", kHost, host, 15);
    add("watch", kWatch, watch);
    add("session", kSession, session);
    add("inbox", kInbox, inbox);

    // The first three under the names agents already import.
    add("system_clock", kClock, clock);
    add("working_directory", kWorkspace, workspace, 0, {"path", "git"});
    add("system_stats", kHost, host, 15, {"os", "load", "memory"});
}

}  // namespace leviathan::feeds
