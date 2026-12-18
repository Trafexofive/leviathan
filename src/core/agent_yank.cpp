// Built-in context yank: copy from context (results/history/files/text),
// filter/trim, and repaste into later actions via ${yank_<name>} expansion.
#include "agent.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../utils/process.hpp"

namespace leviathan {

Json::Value Agent::contextYank(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    std::string source = params.get("source", params.get("from", "").asString()).asString();
    std::string id = params.get("action_id", params.get("id", "").asString()).asString();
    std::string path = params.get("path", "").asString();
    std::string text = params.get("text", params.get("content", params.get("value", "").asString())).asString();
    if (source.empty()) {
        if (!id.empty()) source = "action:" + id;
        else if (!path.empty()) source = "file:" + path;
        else if (!text.empty()) source = "text";
        else source = "last_result";
    }
    std::string body;
    std::string resolved_from = source;
    if (source == "text" || source == "literal") {
        body = text;
    } else if (source == "last_result" || source == "last") {
        // Prefer persistent actionResults_ insertion order? map is sorted; use
        // the last result tag in history_ instead (chronological).
        for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
            if (it->rfind("System: <result", 0) == 0 || it->rfind("<result ", 0) == 0) {
                body = *it;
                size_t p = body.find("<result");
                if (p != std::string::npos) body = body.substr(p);
                break;
            }
        }
        if (body.empty() && !history_.empty()) body = history_.back();
        if (body.empty() && !actionResults_.empty()) {
            const auto& kv = *actionResults_.rbegin();
            body = kv.second.isString() ? kv.second.asString() : Json::writeString(Json::StreamWriterBuilder(), kv.second);
            resolved_from = "action:" + kv.first;
        }
    } else if (source.rfind("action:", 0) == 0 || source.rfind("result:", 0) == 0 ||
               source.rfind("yank:", 0) == 0) {
        std::string key = source.substr(source.find(':') + 1);
        if (source.rfind("yank:", 0) == 0 && !key.empty() && key.rfind("yank_", 0) != 0) key = "yank_" + key;
        auto it = actionResults_.find(key);
        if (it != actionResults_.end()) {
            const Json::Value& v = it->second;
            if (v.isString()) body = v.asString();
            else {
                // Prefer common text fields.
                bool got = false;
                for (const char* k : {"output", "content", "stdout", "result", "data"}) {
                    if (v.isObject() && v.isMember(k) && v[k].isString()) {
                        body = v[k].asString(); got = true; break;
                    }
                }
                if (!got) body = Json::writeString(Json::StreamWriterBuilder(), v);
            }
            resolved_from = "action:" + key;
        } else {
            // Fall back to history scan for a matching id.
            const std::string needle = "id=\"" + key + "\"";
            for (auto hit = history_.rbegin(); hit != history_.rend(); ++hit) {
                if (hit->find(needle) != std::string::npos || hit->find("#" + key) != std::string::npos) {
                    body = *hit; break;
                }
            }
            if (body.empty()) {
                r["success"] = false;
                r["error"] = "yank source not found: " + source;
                return r;
            }
        }
    } else if (source.rfind("record:", 0) == 0 || source.rfind("history:", 0) == 0 ||
               source == "record" || source == "history") {
        std::string idxStr = params.get("index", "").asString();
        if (source.find(':') != std::string::npos) idxStr = source.substr(source.find(':') + 1);
        if (idxStr.empty()) {
            r["success"] = false;
            r["error"] = "record/history source needs an index (record:<n>)";
            return r;
        }
        int idx = -1;
        try { idx = std::stoi(idxStr); } catch (...) {}
        if (idx < 0) idx = static_cast<int>(history_.size()) + idx;  // negative from end
        if (idx < 0 || idx >= static_cast<int>(history_.size())) {
            r["success"] = false;
            r["error"] = "history index out of range: " + idxStr;
            return r;
        }
        body = history_[static_cast<size_t>(idx)];
        for (const char* prefix : {"Agent: ", "System: ", "User: "}) {
            size_t n = std::string(prefix).size();
            if (body.rfind(prefix, 0) == 0) { body.erase(0, n); break; }
        }
        resolved_from = "history:" + std::to_string(idx);
    } else if (source.rfind("file:", 0) == 0 || source == "file" || source == "path") {
        std::string p = source.rfind("file:", 0) == 0 ? source.substr(5) : path;
        if (p.empty()) p = path;
        if (p.empty()) {
            r["success"] = false;
            r["error"] = "file source needs path";
            return r;
        }
        if (sandboxPolicy_.enabled) {
            Json::Value probe(Json::objectValue);
            probe["path"] = p;
            Json::StreamWriterBuilder cw;
            cw["indentation"] = "";
            std::string pj = Json::writeString(cw, probe);
            std::string block = sandboxPolicy_.validate("fs_read", pj);
            if (!block.empty()) {
                r["success"] = false;
                r["error"] = block;
                return r;
            }
            std::string rewritten = sandboxPolicy_.rewritePath("fs_read", pj);
            if (rewritten != pj) {
                Json::Value rp;
                Json::CharReaderBuilder rb;
                std::string e2;
                std::istringstream ss(rewritten);
                if (Json::parseFromStream(rb, ss, &rp, &e2) && rp.isMember("path"))
                    p = rp["path"].asString();
            }
        }
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            r["success"] = false;
            r["error"] = "cannot read file: " + p;
            return r;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        body = ss.str();
        resolved_from = "file:" + p;
    } else if (source == "clipboard") {
        auto pr = process::run([] {
            process::Spec s;
            s.shell = true;
            s.command = "wl-paste --no-newline 2>/dev/null || xclip -selection clipboard -o 2>/dev/null";
            s.timeoutMs = 3000;
            return s;
        }());
        body = pr.stdoutText;
    } else {
        r["success"] = false;
        r["error"] = "unknown yank source: " + source +
                     " (text|last_result|action:<id>|record:<n>|file:<path>|clipboard)";
        return r;
    }

    // Optional line filter / window.
    std::string pattern = params.get("pattern", "").asString();
    int head = params.get("head", 0).asInt();
    int tail = params.get("tail", 0).asInt();
    int startLine = params.get("start_line", 0).asInt();
    int endLine = params.get("end_line", 0).asInt();
    if (!pattern.empty() || head > 0 || tail > 0 || startLine > 0 || endLine > 0) {
        std::istringstream ss(body);
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(ss, line)) {
            if (!pattern.empty() && line.find(pattern) == std::string::npos) continue;
            lines.push_back(line);
        }
        if (startLine > 0 || endLine > 0) {
            int a = std::max(0, startLine - 1);
            int b = endLine > 0 ? std::min(static_cast<int>(lines.size()), endLine)
                                : static_cast<int>(lines.size());
            if (a < b) lines = std::vector<std::string>(lines.begin() + a, lines.begin() + b);
            else lines.clear();
        }
        if (head > 0 && static_cast<int>(lines.size()) > head)
            lines.resize(static_cast<size_t>(head));
        if (tail > 0 && static_cast<int>(lines.size()) > tail)
            lines.erase(lines.begin(), lines.end() - tail);
        std::ostringstream os;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i) os << '\n';
            os << lines[i];
        }
        body = os.str();
    }
    int maxChars = params.get("max_chars", 4000000).asInt();
    if (maxChars > 0 && static_cast<int>(body.size()) > maxChars)
        body.resize(static_cast<size_t>(maxChars));

    std::string name = params.get("name", params.get("as", "").asString()).asString();
    std::string target = params.get("target", "").asString();
    if (name.empty() && !target.empty() && target != "return") {
        if (target == "clipboard") name = "clip";
        else name = target;
    }
    if (!name.empty()) {
        for (char& c : name)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) c = '_';
        actionResults_["yank_" + name] = Json::Value(body);
    }
    bool wroteDest = false;
    if (target == "file" || params.isMember("dest") || (target.empty() && !path.empty() && source != "file" && source.rfind("file:", 0) != 0)) {
        std::string dest = params.get("dest", "").asString();
        if (dest.empty() && params.isMember("path") && source != "file") dest = path;
        if (!dest.empty()) {
            if (sandboxPolicy_.enabled) {
                Json::Value probe(Json::objectValue);
                probe["path"] = dest;
                Json::StreamWriterBuilder cw;
                cw["indentation"] = "";
                std::string pj = Json::writeString(cw, probe);
                std::string block = sandboxPolicy_.validate("fs_write", pj);
                if (!block.empty()) {
                    r["success"] = false;
                    r["error"] = block;
                    return r;
                }
                std::string rewritten = sandboxPolicy_.rewritePath("fs_write", pj);
                if (rewritten != pj) {
                    Json::Value rp;
                    Json::CharReaderBuilder rb;
                    std::string e2;
                    std::istringstream ss(rewritten);
                    if (Json::parseFromStream(rb, ss, &rp, &e2) && rp.isMember("path"))
                        dest = rp["path"].asString();
                }
            }
            std::error_code ec;
            std::filesystem::path dp(dest);
            if (dp.has_parent_path()) std::filesystem::create_directories(dp.parent_path(), ec);
            std::ofstream out(dest, std::ios::binary | std::ios::trunc);
            if (!out) {
                r["success"] = false;
                r["error"] = "cannot write yank dest: " + dest;
                return r;
            }
            out << body;
            wroteDest = true;
        }
    }
    if (target == "clipboard") {
        process::Spec s;
        s.shell = true;
        s.command = "wl-copy 2>/dev/null || xclip -selection clipboard 2>/dev/null || cat > /tmp/leviathan-yank.txt";
        s.stdinText = body;
        s.timeoutMs = 3000;
        process::run(s);
    }
    const bool includeBody = params.get("include_body", false).asBool() || target == "return";
    r["success"] = true;
    r["source"] = resolved_from;
    r["bytes"] = static_cast<Json::UInt64>(body.size());
    r["lines"] = static_cast<Json::UInt64>(std::count(body.begin(), body.end(), '\n') + (body.empty() ? 0 : 1));
    if (!name.empty()) {
        r["yanked_as"] = name;
        r["paste_hint"] = "${yank_" + name + "}";
        r["note"] = "Repaste with ${yank_" + name + "} in any later action body/JSON/command.";
    }
    if (wroteDest) r["dest"] = params.get("dest", path).asString();
    if (target == "clipboard") r["clipboard"] = true;
    if (includeBody) r["text"] = body;
    else {
        std::string preview = body.substr(0, std::min<size_t>(body.size(), 600));
        r["preview"] = preview;
    }
    return r;
}

}  // namespace leviathan
