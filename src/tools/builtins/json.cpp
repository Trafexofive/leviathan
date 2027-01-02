// src/tools/builtins/json.cpp — json native builtin
#include "json.hpp"
#include "common.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace leviathan::tools::builtins {

static bool parseInput(const Json::Value& p, Json::Value& v, std::string& err) {
    const Json::Value& data = arg(p, {"data", "json", "input"});
    std::string text;
    if (data.isNull()) {
        // A file, so a big one doesn't have to go through the prompt twice.
        const std::string file = argStr(p, {"file"});
        if (file.empty()) {
            err = "data is required (or file, a path)";
            return false;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            err = pathNotFound(file);
            return false;
        }
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } else if (!data.isString()) {
        v = data;
        return true;
    } else text = data.asString();
    Json::CharReaderBuilder r;
    r["failIfExtra"] = true;
    std::istringstream ss(text);
    return Json::parseFromStream(r, ss, &v, &err);
}

static std::string unescapePointerToken(std::string s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '~' && i + 1 < s.size()) {
            if (s[i + 1] == '0') {
                out += '~';
                ++i;
                continue;
            }
            if (s[i + 1] == '1') {
                out += '/';
                ++i;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

static std::string valueType(const Json::Value& v);

static std::string keysOf(const Json::Value& v) {
    std::string out;
    int n = 0;
    for (const auto& k : v.getMemberNames()) {
        if (++n > 15) return out + ", ...";
        out += (out.empty() ? "" : ", ") + k;
    }
    return out.empty() ? "none" : out;
}

// a.b[0].c and a["b c"] as well as a.b.0.c
static std::vector<std::string> pathParts(const std::string& path) {
    std::vector<std::string> out;
    std::string cur;
    auto push = [&] {
        if (!cur.empty()) out.push_back(cur);
        cur.clear();
    };
    for (size_t i = path[0] == '$' ? 1 : 0; i < path.size(); ++i) {
        if (path[i] == '.') push();
        else if (path[i] == '[') {
            push();
            const size_t end = path.find(']', i);
            cur = path.substr(i + 1, end == std::string::npos ? end : end - i - 1);
            if (cur.size() > 1 && (cur[0] == '"' || cur[0] == '\'')) cur = cur.substr(1, cur.size() - 2);
            push();
            if (end == std::string::npos) break;
            i = end;
        } else cur += path[i];
    }
    push();
    return out;
}

static bool descend(Json::Value& cur, const std::string& seg, std::string& err) {
    if (cur.isObject()) {
        if (!cur.isMember(seg)) {
            err = "no key \"" + seg + "\". There is: " + keysOf(cur);
            return false;
        }
        cur = Json::Value(cur[seg]);
        return true;
    }
    if (cur.isArray()) {
        char* end = nullptr;
        long idx = std::strtol(seg.c_str(), &end, 10);
        if (idx < 0) idx += static_cast<long>(cur.size());  // -1 is the last one
        if (seg.empty() || *end != '\0' || idx < 0 || idx >= (long)cur.size()) {
            err = "no index \"" + seg + "\": this is an array of " + std::to_string(cur.size());
            return false;
        }
        cur = Json::Value(cur[(Json::ArrayIndex)idx]);
        return true;
    }
    err = "nothing under \"" + seg + "\": the value before it is a " + valueType(cur);
    return false;
}

static bool queryValue(Json::Value root, const std::string& path, Json::Value& out, std::string& err) {
    if (path.empty() || path == "." || path == "/") {
        out = root;
        return true;
    }
    if (!path.empty() && path[0] == '/') {
        size_t pos = 1;
        while (pos <= path.size()) {
            size_t slash = path.find('/', pos);
            std::string seg = unescapePointerToken(path.substr(pos, slash == std::string::npos ? slash : slash - pos));
            if (!descend(root, seg, err))
                return false;
            if (slash == std::string::npos)
                break;
            pos = slash + 1;
        }
        out = root;
        return true;
    }
    for (const auto& seg : pathParts(path))
        if (!descend(root, seg, err)) return false;
    out = root;
    return true;
}

static std::string valueType(const Json::Value& v) {
    if (v.isObject())
        return "object";
    if (v.isArray())
        return "array";
    if (v.isString())
        return "string";
    if (v.isBool())
        return "boolean";
    if (v.isNumeric())
        return "number";
    if (v.isNull())
        return "null";
    return "unknown";
}

static std::string write(const Json::Value& v, const char* indent) {
    Json::StreamWriterBuilder w;
    w["indentation"] = indent;
    w["emitUTF8"] = true;
    w["precision"] = 15;
    return Json::writeString(w, v);
}

// `output` is what the model reads: the plain answer, not a wrapper around it.
static std::string answer(Json::Value out, const std::string& text) {
    out["success"] = true;
    out["output"] = text;
    return jsonStr(out);
}

std::string json(const Json::Value& p) {
    const std::string path = argStr(p, {"path", "query", "pointer"});
    std::string op = askLower(argStr(p, {"op", "operation", "action"}));
    if (op.empty()) op = path.empty() ? "pretty" : "query";
    static const char* kOps[] = {"parse", "query", "validate", "pretty", "minify", "keys", "length", "type"};
    if (std::none_of(std::begin(kOps), std::end(kOps), [&](const char* o) { return op == o; }))
        return jsonErr("unknown json op \"" + op + "\" (parse, query, validate, pretty, minify, keys, length, type)");

    Json::Value root, out(Json::objectValue);
    std::string err;
    const bool parsed = parseInput(p, root, err);
    while (!err.empty() && std::isspace(static_cast<unsigned char>(err.back()))) err.pop_back();
    if (op == "validate" && (!arg(p, {"data", "json", "input"}).isNull() || parsed)) {
        out["valid"] = parsed;
        if (!parsed) out["errors"] = err;
        return answer(out, parsed ? "valid JSON, a " + valueType(root) : "not valid JSON\n" + err);
    }
    if (!parsed) return jsonErr(err.rfind("* Line", 0) == 0 ? "data is not valid JSON\n" + err : err);

    Json::Value v;
    if (!queryValue(root, path, v, err)) return jsonErr(path + ": " + err);
    out["type"] = valueType(v);
    if (op == "minify") return answer(out, write(v, ""));
    if (op == "type") return answer(out, valueType(v));
    if (op == "length") {
        if (!v.isArray() && !v.isObject() && !v.isString()) return jsonErr("a " + valueType(v) + " has no length");
        size_t n = v.size();
        if (v.isString()) {  // characters, not bytes
            const std::string s = v.asString();
            n = static_cast<size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (c & 0xC0) != 0x80; }));
        }
        out["length"] = static_cast<Json::UInt64>(n);
        return answer(out, std::to_string(n));
    }
    if (op == "keys") {
        if (!v.isObject()) return jsonErr("keys needs an object, and this is a " + valueType(v));
        out["keys"] = Json::Value(Json::arrayValue);
        std::string text;
        for (const auto& k : v.getMemberNames()) {
            out["keys"].append(k);
            text += k + "\n";
        }
        return answer(out, text.empty() ? "(no keys)" : text);
    }
    out["value"] = v;
    return answer(out, v.isString() && op == "query" ? v.asString() : write(v, "  "));
}

std::string jsonStreaming(const Json::Value& p, const std::function<void(const std::string&, bool)>&) {
    return json(p);
}

}  // namespace leviathan::tools::builtins
