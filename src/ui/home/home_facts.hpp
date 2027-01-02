#pragma once
// What the panels at the bottom of Home show that no model holds: this machine
// and this repository. Read by a worker while Home is on screen, never in draw:
// git can take a second and a dead network mount can take forever.

#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "src/utils/process.hpp"

namespace leviathan::ui::homeui {

struct Machine {
    std::string host;
    std::deque<float> cpu;  // 0..1, oldest first
    double memUsed = 0, memAll = 0, diskUsed = 0, diskAll = 0, vramUsed = 0, vramAll = 0;  // bytes
    float gpu = -1;  // 0..1, -1: no number to read
    float load[3] = {0, 0, 0};
    int cores = 0;
    long long up = 0;  // seconds
};

struct Repo {
    struct Commit {
        std::string sha, what;
        std::time_t at = 0;
        bool pushed = true;
    };
    std::string name, branch;
    int changed = 0, ahead = 0, behind = 0;
    std::vector<Commit> log;
};

namespace facts_detail {
inline std::string slurp(const std::string& p) {
    std::ifstream f(p);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
// "MemTotal:  65536 kB" in a file of such lines, in bytes.
inline double kb(const std::string& text, const char* key) {
    const size_t at = text.find(key);
    return at == std::string::npos ? 0 : std::atof(text.c_str() + at + std::char_traits<char>::length(key)) * 1024.0;
}
// Busy and total jiffies from the first line of /proc/stat.
inline std::array<double, 2> jiffies(const std::string& stat) {
    std::istringstream in(stat.substr(0, stat.find('\n')));
    std::string cpu;
    in >> cpu;
    double v = 0, all = 0, idle = 0;
    for (int i = 0; i < 8 && in >> v; ++i) {
        all += v;
        if (i == 3 || i == 4) idle += v;
    }
    return {all - idle, all};
}
// `git status --porcelain=v2 --branch`
inline void readStatus(const std::string& out, Repo& r) {
    std::istringstream in(out);
    for (std::string l; std::getline(in, l);) {
        if (l.rfind("# branch.head ", 0) == 0) r.branch = l.substr(14);
        else if (l.rfind("# branch.ab ", 0) == 0) std::sscanf(l.c_str() + 12, "+%d -%d", &r.ahead, &r.behind);
        else if (!l.empty() && l[0] != '#') ++r.changed;
    }
}
// `git log --no-merges --format=%h%x09%ct%x09%s`; the first `fresh` of them are
// not pushed yet.
inline void readLog(const std::string& out, Repo& r, int fresh) {
    std::istringstream in(out);
    for (std::string l; std::getline(in, l);) {
        const size_t a = l.find('\t'), b = a == std::string::npos ? a : l.find('\t', a + 1);
        if (b == std::string::npos) continue;
        r.log.push_back({l.substr(0, a), l.substr(b + 1), static_cast<std::time_t>(std::atoll(l.c_str() + a + 1)), static_cast<int>(r.log.size()) >= fresh});
    }
}
inline std::string git(const std::string& cwd, const std::vector<std::string>& args) {
    process::Spec s;
    s.shell = true;
    s.command = "git --no-optional-locks";
    for (const auto& a : args) s.command += " " + a;
    s.command += " 2>/dev/null";
    s.cwd = cwd;
    s.timeoutMs = 2500;
    s.maxStdout = 256 * 1024;
    s.clearEnv = false;
    return process::run(s).stdoutText;
}
}  // namespace facts_detail

inline void readMachine(Machine& m, std::array<double, 2>& last, const std::string& cwd) {
    using namespace facts_detail;
    const auto now = jiffies(slurp("/proc/stat"));
    if (last[1] > 0 && now[1] > last[1]) m.cpu.push_back(static_cast<float>((now[0] - last[0]) / (now[1] - last[1])));
    while (m.cpu.size() > 240) m.cpu.pop_front();
    last = now;
    const std::string mem = slurp("/proc/meminfo");
    m.memAll = kb(mem, "MemTotal:");
    m.memUsed = m.memAll - kb(mem, "MemAvailable:");
    std::sscanf(slurp("/proc/loadavg").c_str(), "%f %f %f", &m.load[0], &m.load[1], &m.load[2]);
    m.up = std::atoll(slurp("/proc/uptime").c_str());
    m.cores = static_cast<int>(std::thread::hardware_concurrency());
    struct utsname u {};
    if (::uname(&u) == 0) m.host = u.nodename;
    struct statvfs v {};
    if (::statvfs(cwd.c_str(), &v) == 0) {
        m.diskAll = static_cast<double>(v.f_blocks) * static_cast<double>(v.f_frsize);
        m.diskUsed = m.diskAll - static_cast<double>(v.f_bavail) * static_cast<double>(v.f_frsize);
    }
    // amdgpu says it in sysfs; others have no file to read and get no row.
    m.gpu = -1;
    for (int i = 0; i < 4; ++i) {
        const std::string d = "/sys/class/drm/card" + std::to_string(i) + "/device/", busy = slurp(d + "gpu_busy_percent");
        if (busy.empty()) continue;
        m.gpu = static_cast<float>(std::atof(busy.c_str()) / 100.0);
        m.vramAll = std::atof(slurp(d + "mem_info_vram_total").c_str());
        m.vramUsed = std::atof(slurp(d + "mem_info_vram_used").c_str());
        break;
    }
}

inline Repo readRepo(const std::string& cwd) {
    using namespace facts_detail;
    Repo r;
    std::string top = git(cwd, {"rev-parse", "--show-toplevel"});
    while (!top.empty() && top.back() == '\n') top.pop_back();
    if (top.empty()) return r;
    r.name = std::filesystem::path(top).filename().string();
    readStatus(git(cwd, {"status", "--porcelain=v2", "--branch"}), r);
    // Merges only repeat what the commits beside them say.
    const int fresh = r.ahead ? std::atoi(git(cwd, {"rev-list", "--count", "--no-merges", "@{upstream}..HEAD"}).c_str()) : 0;
    readLog(git(cwd, {"log", "-20", "--no-merges", "--format=%h%x09%ct%x09%s"}), r, fresh);
    return r;
}

class HomeFacts {
   public:
    // Starts a reading when the last one is old enough. Call it from draw.
    void want(bool machine, bool repo) {
        using clock = std::chrono::steady_clock;
        const auto now = clock::now();
        auto& st = *state_;
        std::error_code ec;
        const std::string cwd = std::filesystem::current_path(ec).string();
        const bool m = machine && now - machineAt_ >= std::chrono::milliseconds(1500);
        const bool r = repo && (now - repoAt_ >= std::chrono::seconds(10) || cwd != repoCwd_);
        if ((!m && !r) || st.busy.exchange(true)) return;
        if (m) machineAt_ = now;
        if (r) repoAt_ = now, repoCwd_ = cwd;
        std::thread([s = state_, cwd, m, r] {
            try {
                if (m) {
                    Machine x;
                    { std::lock_guard<std::mutex> g(s->mu); x = s->machine; }
                    readMachine(x, s->last, cwd);
                    std::lock_guard<std::mutex> g(s->mu);
                    s->machine = std::move(x);
                }
                if (r) {
                    Repo x = readRepo(cwd);
                    std::lock_guard<std::mutex> g(s->mu);
                    s->repo = std::move(x);
                }
            } catch (...) {  // no numbers is an answer too
            }
            s->busy = false;
        }).detach();
    }
    Machine machine() const { std::lock_guard<std::mutex> g(state_->mu); return state_->machine; }
    Repo repo() const { std::lock_guard<std::mutex> g(state_->mu); return state_->repo; }

   private:
    struct State {
        std::mutex mu;
        std::atomic<bool> busy{false};
        std::array<double, 2> last{};  // the worker's own
        Machine machine;
        Repo repo;
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();
    std::chrono::steady_clock::time_point machineAt_{}, repoAt_{};
    std::string repoCwd_;
};

inline HomeFacts& homeFacts() {
    static HomeFacts f;
    return f;
}

}  // namespace leviathan::ui::homeui
