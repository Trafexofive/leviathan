#pragma once
// The files one session's agents have written since its turn began. Tools note
// them here; the app compares the trails of sessions that share a directory.
//
// The trail hangs on the run control, which a tool finds through its thread
// and a child agent takes over from its parent.

#include <atomic>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>

#include "src/core/run_control.hpp"

namespace leviathan {

class FileTrail {
   public:
    void note(const std::string& path) {
        std::error_code ec;
        const auto full = std::filesystem::weakly_canonical(std::filesystem::absolute(path, ec), ec);
        if (ec) return;
        std::lock_guard<std::mutex> l(mu_);
        if (files_.size() < 4096 && files_.insert(full.string()).second) ++version_;
    }
    void clear() {
        std::lock_guard<std::mutex> l(mu_);
        files_.clear();
        ++version_;
    }
    std::set<std::string> files() const {
        std::lock_guard<std::mutex> l(mu_);
        return files_;
    }
    uint64_t version() const { return version_.load(std::memory_order_acquire); }

   private:
    mutable std::mutex mu_;
    std::set<std::string> files_;
    std::atomic<uint64_t> version_{1};
};

// Called by every tool that writes a file, once the file is in place.
inline void noteFileWritten(const std::string& path) {
    if (!tlsRunControl) return;
    if (const auto trail = tlsRunControl->trail.load(std::memory_order_acquire)) trail->note(path);
}

}  // namespace leviathan
