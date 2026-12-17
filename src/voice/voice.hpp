#pragma once
// Voice surface — STT/TTS provider abstraction + CLI implementations.
// Sensible defaults: OpenAI-compatible HTTP endpoints (Groq free tier or any
// self-hosted endpoint via LEVIATHAN_STT_BASE_URL / LEVIATHAN_TTS_BASE_URL),
// plus local command templates (whisper.cpp / piper / espeak-ng) so the stack
// stays usable self-hosted without cloud keys.

#include <json/json.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace leviathan::voice {

struct SttOptions {
    std::string provider;  // openai | command | ""
    std::string baseUrl;
    std::string apiKey;
    std::string model;
    std::string language;
};

struct TtsOptions {
    std::string provider;  // openai | command | espeak | ""
    std::string baseUrl;
    std::string apiKey;
    std::string model;
    std::string voice;
};

struct VoiceResult {
    bool ok = false;
    std::string text;     // transcript / output path
    std::string error;
    std::string provider;
};

namespace detail {

inline std::string envOr(const char* k, const std::string& fallback = {}) {
    const char* v = std::getenv(k);
    return (v && v[0]) ? std::string(v) : fallback;
}

inline std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

// Run argv (no shell), capture stdout. Returns exit status (-1 on exec fail).
inline int runArgvCapture(const std::vector<std::string>& args, std::string* out) {
    if (args.empty()) return -1;
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        int devnull = open("/dev/null", 1);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(pipefd[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(pipefd[1]);
    std::string buf;
    char chunk[4096];
    ssize_t n;
    while ((n = read(pipefd[0], chunk, sizeof(chunk))) > 0)
        buf.append(chunk, static_cast<size_t>(n));
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (out) *out = std::move(buf);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

inline std::string execShellCapture(const std::string& cmd) {
    FILE* f = popen(cmd.c_str(), "r");
    if (!f) return {};
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    pclose(f);
    return out;
}

inline bool fileExists(const std::string& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::exists(p, ec);
}

inline std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// Minimal JSON string escape for the OpenAI-compatible TTS body.
inline std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char tmp[8];
                    std::snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                    out += tmp;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

}  // namespace detail

inline SttOptions defaultSttOptions() {
    SttOptions o;
    o.provider = detail::envOr("LEVIATHAN_STT_PROVIDER",
                               detail::envOr("LEVIATHAN_STT_CMD").empty() ? "openai" : "command");
    o.apiKey = detail::envOr("LEVIATHAN_STT_API_KEY", detail::envOr("GROQ_API_KEY"));
    o.baseUrl = detail::envOr("LEVIATHAN_STT_BASE_URL",
                              o.apiKey.empty() ? "" : "https://api.groq.com/openai/v1");
    o.model = detail::envOr("LEVIATHAN_STT_MODEL", "whisper-large-v3-turbo");
    return o;
}

inline TtsOptions defaultTtsOptions() {
    TtsOptions o;
    o.provider = detail::envOr("LEVIATHAN_TTS_PROVIDER",
                               !detail::envOr("LEVIATHAN_TTS_CMD").empty()
                                   ? "command"
                                   : (!detail::envOr("LEVIATHAN_TTS_API_KEY",
                                                     detail::envOr("GROQ_API_KEY"))
                                              .empty()
                                          ? "openai"
                                          : "espeak"));
    o.apiKey = detail::envOr("LEVIATHAN_TTS_API_KEY", detail::envOr("GROQ_API_KEY"));
    o.baseUrl = detail::envOr("LEVIATHAN_TTS_BASE_URL",
                              o.apiKey.empty() ? "" : "https://api.groq.com/openai/v1");
    o.model = detail::envOr("LEVIATHAN_TTS_MODEL", "playai-tts");
    // Provider-appropriate default voice: Groq's PlayAI voice is invalid for
    // local espeak-ng and made the no-key fallback fail even when installed.
    const char* envVoice = std::getenv("LEVIATHAN_TTS_VOICE");
    if (envVoice && envVoice[0]) o.voice = envVoice;
    else if (o.provider == "espeak") o.voice = "en-us";
    else o.voice = "Fritz-PlayAI";
    return o;
}

inline std::string endpointLabel(const std::string& provider, const std::string& baseUrl) {
    if (!baseUrl.empty()) return baseUrl;
    if (provider == "command" || provider == "espeak") return "(local)";
    return "(not configured)";
}

// Transcribe an audio file to text. Providers:
//  - openai:  POST {base}/audio/transcriptions (multipart) via curl; Groq/OpenAI
//             or any self-hosted whisper server (set LEVIATHAN_STT_BASE_URL).
//  - command: run LEVIATHAN_STT_CMD with {audio} / {model} / {language}
//             replaced (whisper.cpp, faster-whisper wrapper, etc.).
inline VoiceResult transcribe(const std::string& audioPath, SttOptions opts = {}) {
    VoiceResult res;
    auto defaults = defaultSttOptions();
    if (opts.provider.empty()) opts.provider = defaults.provider;
    if (opts.baseUrl.empty()) opts.baseUrl = defaults.baseUrl;
    if (opts.apiKey.empty()) opts.apiKey = defaults.apiKey;
    if (opts.model.empty()) opts.model = defaults.model;
    res.provider = opts.provider;
    if (!detail::fileExists(audioPath)) {
        res.error = "audio file not found: " + audioPath;
        return res;
    }
    if (opts.provider == "command") {
        std::string tmpl = detail::envOr("LEVIATHAN_STT_CMD");
        if (tmpl.empty()) {
            res.error = "LEVIATHAN_STT_CMD is not set";
            return res;
        }
        std::string cmd = tmpl;
        cmd = detail::replaceAll(cmd, "{audio}", detail::shellQuote(audioPath));
        cmd = detail::replaceAll(cmd, "{model}", detail::shellQuote(opts.model));
        cmd = detail::replaceAll(cmd, "{language}", detail::shellQuote(opts.language));
        std::string out = detail::execShellCapture(cmd + " 2>/dev/null");
        // Trim trailing whitespace.
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
            out.pop_back();
        if (out.empty()) {
            res.error = "STT command produced no output";
            return res;
        }
        // If command emitted JSON with a text field, extract it.
        Json::Value root;
        Json::Reader reader;
        if (reader.parse(out, root) && root.isObject() && root.isMember("text"))
            out = root["text"].asString();
        res.ok = true;
        res.text = out;
        return res;
    }
    // openai-compatible endpoint
    if (opts.baseUrl.empty()) {
        res.error = "no STT endpoint/key configured (set GROQ_API_KEY or LEVIATHAN_STT_BASE_URL)";
        return res;
    }
    if (opts.baseUrl.back() == '/') opts.baseUrl.pop_back();
    std::vector<std::string> args = {"curl", "-sS", "--max-time", "120", "-X", "POST",
                                     opts.baseUrl + "/audio/transcriptions",
                                     "-H", "Authorization: Bearer " + opts.apiKey,
                                     "-F", "file=@" + audioPath,
                                     "-F", "model=" + opts.model,
                                     "-F", "response_format=json"};
    if (!opts.language.empty()) args.insert(args.end(), {"-F", "language=" + opts.language});
    std::string out;
    int rc = detail::runArgvCapture(args, &out);
    if (rc != 0) {
        res.error = "STT request failed (curl exit " + std::to_string(rc) + ")";
        return res;
    }
    Json::Value root;
    Json::Reader reader;
    if (!reader.parse(out, root) || !root.isObject()) {
        res.error = "STT response is not JSON: " + out.substr(0, 160);
        return res;
    }
    if (root.isMember("error")) {
        const auto& e = root["error"];
        res.error = e.isObject() && e.isMember("message") ? e["message"].asString()
                                                          : e.asString();
        return res;
    }
    res.text = root.isMember("text") ? root["text"].asString() : "";
    res.ok = !res.text.empty();
    if (!res.ok && res.error.empty()) res.error = "STT returned empty transcript";
    return res;
}

// Synthesize speech to an audio file. Providers:
//  - openai: POST {base}/audio/speech JSON (OpenAI TTS API; Groq PlayAI TTS or
//            self-hosted Kokoro FastAPI-compatible endpoint).
//  - command: run LEVIATHAN_TTS_CMD with {out} / {text} / {voice} replaced.
//  - espeak: local espeak-ng fallback (no cloud/key needed).
inline VoiceResult synthesize(const std::string& text, const std::string& outPath,
                              TtsOptions opts = {}) {
    VoiceResult res;
    auto defaults = defaultTtsOptions();
    if (opts.provider.empty()) opts.provider = defaults.provider;
    if (opts.baseUrl.empty()) opts.baseUrl = defaults.baseUrl;
    if (opts.apiKey.empty()) opts.apiKey = defaults.apiKey;
    if (opts.model.empty()) opts.model = defaults.model;
    if (opts.voice.empty()) opts.voice = defaults.voice;
    res.provider = opts.provider;
    if (text.empty()) {
        res.error = "no text to synthesize";
        return res;
    }
    const std::string out = outPath.empty() ? std::string("/tmp/leviathan-tts.mp3") : outPath;
    if (opts.provider == "command") {
        std::string tmpl = detail::envOr("LEVIATHAN_TTS_CMD");
        if (tmpl.empty()) {
            res.error = "LEVIATHAN_TTS_CMD is not set";
            return res;
        }
        std::string cmd = tmpl;
        cmd = detail::replaceAll(cmd, "{out}", detail::shellQuote(out));
        cmd = detail::replaceAll(cmd, "{text}", detail::shellQuote(text));
        cmd = detail::replaceAll(cmd, "{voice}", detail::shellQuote(opts.voice));
        std::string ignored = detail::execShellCapture(cmd + " 2>/dev/null");
        (void)ignored;
        if (!detail::fileExists(out)) {
            res.error = "TTS command did not create " + out;
            return res;
        }
        res.ok = true;
        res.text = out;
        return res;
    }
    if (opts.provider == "espeak") {
        std::string voice = opts.voice.empty() ? "en-us" : opts.voice;
        auto rc = detail::runArgvCapture({"espeak-ng", "-v", voice, "-w", out, text}, nullptr);
        if (rc != 0) {
            res.error = "espeak-ng unavailable or failed (install espeak-ng or configure a provider)";
            return res;
        }
        if (!detail::fileExists(out)) {
            res.error = "espeak-ng produced no output";
            return res;
        }
        res.ok = true;
        res.text = out;
        return res;
    }
    if (opts.baseUrl.empty()) {
        res.error = "no TTS endpoint/key configured (set GROQ_API_KEY or LEVIATHAN_TTS_BASE_URL)";
        return res;
    }
    if (opts.baseUrl.back() == '/') opts.baseUrl.pop_back();
    std::string body = "{\"model\":\"" + detail::jsonEscape(opts.model) +
                       "\",\"input\":\"" + detail::jsonEscape(text) +
                       "\",\"voice\":\"" + detail::jsonEscape(opts.voice) +
                       "\",\"response_format\":\"mp3\"}";
    {
        std::error_code ec;
        std::filesystem::remove(out, ec);
    }
    std::vector<std::string> args = {"curl", "-sS", "--fail", "--max-time", "120", "-X", "POST",
                                     opts.baseUrl + "/audio/speech",
                                     "-H", "Authorization: Bearer " + opts.apiKey,
                                     "-H", "Content-Type: application/json",
                                     "-d", body, "-o", out};
    std::string errOut;
    int rc = detail::runArgvCapture(args, &errOut);
    if (rc != 0 || !detail::fileExists(out)) {
        std::error_code ec;
        std::filesystem::remove(out, ec);
        res.error = "TTS request failed (curl exit " + std::to_string(rc) +
                    "; check key/base URL/HTTP status)";
        return res;
    }
    res.ok = true;
    res.text = out;
    return res;
}

}  // namespace leviathan::voice
