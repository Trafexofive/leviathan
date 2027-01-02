#include "store.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>

#include "value.hpp"

namespace leviathan::workflows {

namespace fs = std::filesystem;

// Beside the sessions; see leviathanDataRoot() in session/manager.hpp.
std::string storeRoot() {
    auto env = [](const char* k) { const char* v = std::getenv(k); return std::string(v ? v : ""); };
    if (!env("LEVIATHAN_WORKFLOWS_DIR").empty()) return env("LEVIATHAN_WORKFLOWS_DIR");
    if (!env("LEVIATHAN_HOME").empty()) return env("LEVIATHAN_HOME") + "/.leviathan/workflows";
    if (!env("XDG_DATA_HOME").empty()) return env("XDG_DATA_HOME") + "/leviathan/workflows";
    return (env("HOME").empty() ? "." : env("HOME")) + "/.leviathan/workflows";
}

static std::string under(const std::string& sub) {
    const std::string dir = storeRoot() + "/" + sub;
    std::error_code ec;
    fs::create_directories(dir, ec);
    ::chmod(storeRoot().c_str(), 0700);
    ::chmod(dir.c_str(), 0700);
    return dir;
}

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string isoTime(double at) {
    const time_t t = (time_t)at;
    struct tm tm {};
    localtime_r(&t, &tm);
    char buf[40];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S%z", &tm);
    return buf;
}

static std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

bool writePrivate(const std::string& path, const std::string& text) {
    const std::string tmp = path + "." + std::to_string(::getpid()) + "." +
                            std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()) % 100000) + ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t at = 0;
    while (at < text.size()) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);
        if (n <= 0) break;
        at += (size_t)n;
    }
    ::close(fd);
    if (at == text.size() && ::rename(tmp.c_str(), path.c_str()) == 0) return true;
    ::unlink(tmp.c_str());
    return false;
}

static bool append(const std::string& path, const std::string& line) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const std::string t = line + "\n";
    const bool ok = ::write(fd, t.data(), t.size()) == (ssize_t)t.size();
    ::close(fd);
    return ok;
}

static std::string fileName(const std::string& s) {
    std::string out;
    for (char c : s) out += std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' ? c : '-';
    if (out.empty() || out[0] == '.') out = "_" + out;
    return out.size() > 80 ? out.substr(0, 60) + "-" + hashText(s) : out;
}

// ── A run ──

std::shared_ptr<RunLog> RunLog::create(const std::string& workflow) {
    auto r = std::make_shared<RunLog>();
    const time_t t = (time_t)nowSeconds();
    struct tm tm {};
    localtime_r(&t, &tm);
    char when[32];
    std::strftime(when, sizeof when, "%m%d-%H%M%S", &tm);
    static std::random_device rd;
    const std::string base = under("runs");
    for (int i = 0; i < 50; ++i) {
        char tail[8];
        std::snprintf(tail, sizeof tail, "%04x", rd() & 0xffff);
        r->id_ = fileName(workflow) + "-" + when + "-" + tail;
        r->dir_ = base + "/" + r->id_;
        if (::mkdir(r->dir_.c_str(), 0700) == 0) {
            ::mkdir((r->dir_ + "/files").c_str(), 0700);
            return r;
        }
    }
    return nullptr;
}

std::shared_ptr<RunLog> RunLog::open(const std::string& id) {
    auto r = std::make_shared<RunLog>();
    r->id_ = id;
    r->dir_ = storeRoot() + "/runs/" + fileName(id);
    std::error_code ec;
    return fs::is_directory(r->dir_, ec) ? r : nullptr;
}

void RunLog::mask(const std::string& s) {
    if (s.size() < 4) return;  // masking "1" would eat the log
    std::lock_guard<std::mutex> g(mu_);
    secrets_.push_back(s);
    const std::string j = toJson(s);  // as it looks inside JSON
    if (j.substr(1, j.size() - 2) != s) secrets_.push_back(j.substr(1, j.size() - 2));
}

std::string RunLog::masked(std::string t) const {
    std::lock_guard<std::mutex> g(mu_);
    for (const auto& s : secrets_)
        for (size_t at = 0; (at = t.find(s, at)) != std::string::npos; at += 5) t.replace(at, s.size(), "*****");
    return t;
}

void RunLog::meta(const Json::Value& v) { writePrivate(dir_ + "/run.json", masked(toJson(v, true)) + "\n"); }
void RunLog::line(const Json::Value& v) {
    const std::string t = masked(toJson(v));
    std::lock_guard<std::mutex> g(mu_);
    append(dir_ + "/steps.jsonl", t);
}

long long processBirth(int pid) {
    if (pid <= 0) return 0;
#ifdef __linux__
    const std::string stat = slurp("/proc/" + std::to_string(pid) + "/stat");
    const size_t name = stat.rfind(')');  // the name may hold anything, spaces too
    if (name == std::string::npos) return 0;
    std::istringstream rest(stat.substr(name + 1));
    std::string state, skip;
    rest >> state;
    if (state == "Z" || state == "X") return 0;
    for (int i = 0; i < 18; ++i) rest >> skip;
    long long birth = 0;
    rest >> birth;
    return std::max(1LL, birth);
#else
    return ::kill(pid, 0) == 0 || errno != ESRCH ? 1 : 0;
#endif
}

bool readRun(const std::string& id, RunInfo& out) {
    Json::Value v;
    if (!readJson(slurp(storeRoot() + "/runs/" + fileName(id) + "/run.json"), v) || !v.isObject()) return false;
    out.meta = v;
    out.id = v["id"].asString();
    out.workflow = v["workflow"].asString();
    out.path = v["path"].asString();
    out.status = v["status"].asString();
    out.error = v["error"].asString();
    out.startedBy = v["started_by"].asString();
    out.parent = v["parent"].asString();
    out.started = v["started"].asDouble();
    out.ms = v["ms"].asDouble();
    out.tokens = v["tokens"].asInt64();
    out.cost = v["cost"].asDouble();
    if (out.status == "running") {
        const int pid = v["pid"].asInt();
        // The process that ran it is gone: a crash, a reboot, a kill.
        const long long birth = processBirth(pid);
        if (!birth || (v.isMember("pid_birth") && v["pid_birth"].asInt64() != birth)) out.status = "cut off";
        else out.ms = (nowSeconds() - out.started) * 1000;
    }
    return true;
}

std::vector<RunInfo> listRuns(const std::string& workflow, size_t limit) {
    std::vector<RunInfo> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(storeRoot() + "/runs", ec)) {
        const std::string id = e.path().filename().string();
        if (!workflow.empty() && id.rfind(fileName(workflow) + "-", 0) != 0) continue;
        RunInfo r;
        if (readRun(id, r) && (workflow.empty() || r.workflow == workflow)) out.push_back(std::move(r));
    }
    std::sort(out.begin(), out.end(), [](const RunInfo& a, const RunInfo& b) { return a.started > b.started; });
    if (out.size() > limit) out.resize(limit);
    return out;
}

std::vector<Json::Value> readLines(const std::string& id) {
    std::vector<Json::Value> out;
    std::ifstream f(storeRoot() + "/runs/" + fileName(id) + "/steps.jsonl");
    for (std::string line; std::getline(f, line);) {
        Json::Value v;
        if (readJson(line, v)) out.push_back(std::move(v));  // a half-written last line is skipped
    }
    return out;
}

std::string resolveRunId(const std::string& given, const std::string& workflow) {
    if (given.empty() || given == "last") {
        const auto all = listRuns(workflow, 1);
        return all.empty() ? "" : all[0].id;
    }
    RunInfo one;
    if (readRun(given, one)) return one.id;
    std::vector<std::string> hits;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(storeRoot() + "/runs", ec)) {
        const std::string id = e.path().filename().string();
        // The start, or the four digits at the end.
        if (id.rfind(given, 0) == 0 || (id.size() > given.size() && id.compare(id.size() - given.size(), given.size(), given) == 0)) hits.push_back(id);
    }
    return hits.size() == 1 ? hits[0] : "";
}

void pruneRuns(size_t keep) {
    auto all = listRuns("", (size_t)-1);
    std::error_code ec;
    for (size_t i = keep; i < all.size(); ++i)
        if (all[i].status != "running" && all[i].status != "waiting" && !all[i].id.empty())
            fs::remove_all(storeRoot() + "/runs/" + fileName(all[i].id), ec);
}

void requestStop(const std::string& id) { writePrivate(storeRoot() + "/runs/" + fileName(id) + "/stop", "stop\n"); }

// ── Between runs ──

int stopLeftovers(const std::string& run, const std::vector<std::string>& keys) {
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/proc", ec)) {
        const std::string name = e.path().filename().string();
        if (run.empty() || name.find_first_not_of("0123456789") != std::string::npos) continue;
        const pid_t pid = (pid_t)std::atoi(name.c_str());
        if (pid <= 1 || pid == ::getpid()) continue;
        std::ifstream in(e.path() / "environ", std::ios::binary);
        bool ours = false, step = false;
        for (std::string v; std::getline(in, v, '\0');) {
            ours = ours || v == "LEVIATHAN_RUN=" + run;
            if (v.rfind("LEVIATHAN_STEP=", 0) == 0) step = std::find(keys.begin(), keys.end(), v.substr(15)) != keys.end();
        }
        if (ours && step && ::kill(pid, SIGKILL) == 0) ++n;
    }
    return n;
}

Json::Value loadState(const std::string& workflow) {
    Json::Value v;
    return readJson(slurp(storeRoot() + "/state/" + fileName(workflow) + ".json"), v) && v.isObject() ? v : Json::Value(Json::objectValue);
}

void saveState(const std::string& workflow, const Json::Value& add) {
    auto lock = Lock::take("state-" + workflow, [] { return true; });
    Json::Value v = loadState(workflow);
    for (const auto& k : add.getMemberNames()) v[k] = add[k];
    writePrivate(under("state") + "/" + fileName(workflow) + ".json", toJson(v, true) + "\n");
}

bool loadCache(const std::string& key, long long maxAgeMs, Json::Value& out) {
    Json::Value v;
    if (!readJson(slurp(storeRoot() + "/cache/" + key + ".json"), v) || !v.isObject()) return false;
    if (maxAgeMs > 0 && (nowSeconds() - v["at"].asDouble()) * 1000 > (double)maxAgeMs) return false;
    out = v["record"];
    return true;
}

void saveCache(const std::string& key, const Json::Value& record) {
    Json::Value v;
    v["at"] = nowSeconds();
    v["record"] = record;
    writePrivate(under("cache") + "/" + key + ".json", toJson(v));
}

Lock::~Lock() {
    if (fd_ >= 0) ::close(fd_);  // and with it the lock
}

std::unique_ptr<Lock> Lock::take(const std::string& name, const std::function<bool()>& keepWaiting) {
    auto l = std::make_unique<Lock>();
    l->fd_ = ::open((under("locks") + "/" + fileName(name)).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (l->fd_ < 0) return nullptr;
    while (::flock(l->fd_, LOCK_EX | LOCK_NB) != 0) {
        if (!keepWaiting()) return nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return l;
}

// ── Events ──

void announce(const BusEvent& e) {
    Json::Value v;
    v["event"] = e.name;
    v["payload"] = e.payload;
    v["workflow"] = e.workflow;
    v["run"] = e.run;
    v["at"] = nowSeconds();
    under("");
    append(storeRoot() + "/events.jsonl", toJson(v));
}

long long busEnd() {
    struct stat st {};
    return ::stat((storeRoot() + "/events.jsonl").c_str(), &st) == 0 ? (long long)st.st_size : 0;
}

std::vector<BusEvent> eventsSince(long long& offset) {
    std::vector<BusEvent> out;
    std::ifstream f(storeRoot() + "/events.jsonl", std::ios::binary);
    if (!f) return out;
    f.seekg(offset);
    for (std::string line; std::getline(f, line);) {
        if (f.eof()) break;  // still being written
        offset += (long long)line.size() + 1;
        Json::Value v;
        if (!readJson(line, v) || !v.isObject()) continue;
        out.push_back({v["event"].asString(), v["workflow"].asString(), v["run"].asString(), v["at"].asDouble(), v["payload"]});
    }
    return out;
}

bool eventMatches(const std::string& p, const std::string& name) {
    const size_t star = p.find('*');
    if (star == std::string::npos) return p == name;
    const std::string tail = p.substr(star + 1);
    return name.size() >= star + tail.size() && name.compare(0, star, p, 0, star) == 0 &&
           name.compare(name.size() - tail.size(), tail.size(), tail) == 0;
}

}  // namespace leviathan::workflows
