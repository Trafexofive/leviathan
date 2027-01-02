// src/utils/process.hpp — shared bounded process runner
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace leviathan::process {

struct Spec {
    bool shell = false;
    std::string command;
    std::vector<std::string> argv;
    std::string cwd;
    std::string stdinText;
    std::map<std::string, std::string> env;
    bool clearEnv = false;
    int timeoutMs = 30000;
    size_t maxStdout = 512 * 1024;
    size_t maxStderr = 512 * 1024;
    // Called as output arrives. bool=true means stderr, false means stdout.
    std::function<void(const char* data, size_t size, bool stderrStream)> onOutput;
    // Cooperative cancellation: when true, stop the child process group.
    std::function<bool()> shouldStop;
    // The child goes when the thread that waits for it does, kill -9 included.
    bool dieWithParent = false;
};

struct Result {
    int exitCode = -1;
    int termSignal = 0;
    bool timedOut = false;
    bool cancelled = false;
    bool stdoutTruncated = false;
    bool stderrTruncated = false;
    long elapsedMs = 0;
    std::string stdoutText;
    std::string stderrText;

    bool success() const { return !timedOut && exitCode == 0; }
};

Result run(const Spec& spec);

// Give this thread, and the threads it starts, a working directory of its own,
// so the rest of the process can go elsewhere. False when the system won't
// (some containers forbid it) or the directory can't be entered; the thread
// then stays with the process.
bool ownWorkingDir(const std::string& dir);

}  // namespace leviathan::process
