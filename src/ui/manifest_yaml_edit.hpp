#pragma once
// Targeted scalar write-back to an agent.yml, preserving comments/order.
// Validates temp file through ManifestLoader before backup + atomic rename.
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "src/manifest/manifest_loader.hpp"

namespace leviathan::ui {

inline int yamlLineIndent(const std::string& l) {
    int i = 0;
    while (i < static_cast<int>(l.size()) && l[i] == ' ') ++i;
    return i;
}

inline bool yamlParseKeyLine(const std::string& l, int& indent, std::string& key) {
    indent = yamlLineIndent(l);
    if (indent >= static_cast<int>(l.size())) return false;
    char c = l[static_cast<size_t>(indent)];
    if (c == '#' || c == '-' || c == '\n' || c == '\r') return false;
    auto colon = l.find(':', static_cast<size_t>(indent));
    if (colon == std::string::npos) return false;
    std::string k = l.substr(static_cast<size_t>(indent), colon - static_cast<size_t>(indent));
    while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
    if (k.empty()) return false;
    key = k;
    return true;
}

inline std::string yamlFormatScalar(const std::string& v) {
    if (v.empty()) return {};
    bool needsQuote = false;
    if (v.front() == ' ' || v.back() == ' ') needsQuote = true;
    if (!v.empty() && (v[0] == '-' || v[0] == '?' || v[0] == ':' || v[0] == '[' || v[0] == '{' ||
                       v[0] == '&' || v[0] == '*' || v[0] == '!' || v[0] == '|' || v[0] == '>' ||
                       v[0] == '%' || v[0] == '@' || v[0] == '`'))
        needsQuote = true;
    for (char c : v) {
        if (c == ':' || c == '#' || c == '\n') needsQuote = true;
        if (static_cast<unsigned char>(c) < 0x20) needsQuote = true;
    }
    if (!needsQuote) return v;
    std::string out = "'";
    for (char c : v) {
        if (c == '\'') out += "''";
        else out += c;
    }
    return out + "'";
}

inline bool yamlSetScalarInLines(std::vector<std::string>& lines,
                                 const std::vector<std::string>& chain,
                                 const std::string& value) {
    if (chain.empty()) return false;
    const std::string& leaf = chain.back();
    int unit = 2;
    for (const auto& l : lines) {
        int ind = 0;
        std::string k;
        if (yamlParseKeyLine(l, ind, k) && ind > 0) { unit = ind; break; }
    }
    std::vector<std::pair<int, std::string>> stack;
    int parentLine = -1;
    int parentIndent = -1;
    for (int li = 0; li < static_cast<int>(lines.size()); ++li) {
        const std::string& l = lines[static_cast<size_t>(li)];
        int ind = 0;
        std::string key;
        if (!yamlParseKeyLine(l, ind, key)) continue;
        while (!stack.empty() && stack.back().first >= ind) stack.pop_back();
        std::vector<std::string> cur;
        for (auto& kv : stack) cur.push_back(kv.second);
        cur.push_back(key);
        if (cur == chain) {
            std::string nv = yamlFormatScalar(value);
            std::string comment;
            auto hash = l.find(" #", l.find(':'));
            if (hash != std::string::npos) comment = l.substr(hash);
            lines[static_cast<size_t>(li)] =
                std::string(static_cast<size_t>(ind), ' ') + key + ":" +
                (nv.empty() ? std::string() : " " + nv) + comment;
            return true;
        }
        std::vector<std::string> parentChain(chain.begin(), chain.end() - 1);
        if (cur == parentChain) {
            parentLine = li;
            parentIndent = ind;
        }
        stack.push_back({ind, key});
    }
    if (parentLine < 0) return false;
    int insertAt = static_cast<int>(lines.size());
    for (int li = parentLine + 1; li < static_cast<int>(lines.size()); ++li) {
        const std::string& l = lines[static_cast<size_t>(li)];
        if (l.find_first_not_of(' ') == std::string::npos) continue;
        if (yamlLineIndent(l) <= parentIndent) { insertAt = li; break; }
        insertAt = li + 1;
    }
    std::string nl = std::string(static_cast<size_t>(parentIndent + unit), ' ') + leaf + ":";
    std::string nv = yamlFormatScalar(value);
    if (!nv.empty()) nl += " " + nv;
    lines.insert(lines.begin() + insertAt, nl);
    return true;
}

// Update one scalar in an agent.yml. Returns "" on success, error text otherwise.
inline std::string persistManifestScalar(const std::string& path,
                                         const std::vector<std::string>& chain,
                                         const std::string& value) {
    if (path.empty()) return "no manifest path";
    if (!std::filesystem::is_regular_file(path)) return "manifest not found: " + path;
    std::ifstream in(path);
    if (!in) return "cannot read manifest";
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string original = ss.str();
    std::vector<std::string> lines;
    {
        std::istringstream is(original);
        std::string l;
        while (std::getline(is, l)) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(l);
        }
    }
    if (!yamlSetScalarInLines(lines, chain, value))
        return "structure missing for " + chain.front() + (chain.size() > 1 ? "." + chain[1] : "");
    std::string updated;
    for (const auto& l : lines) updated += l + "\n";
    const std::string tmpPath = path + ".tmp-leviathan";
    {
        std::ofstream out(tmpPath, std::ios::trunc);
        if (!out) return "cannot write temp file";
        out << updated;
    }
    try {
        auto cfg = ManifestLoader::loadAgentConfig(tmpPath);
        if (cfg.name.empty()) {
            std::error_code ec;
            std::filesystem::remove(tmpPath, ec);
            return "empty agent name after edit";
        }
    } catch (const std::exception& e) {
        std::error_code ec;
        std::filesystem::remove(tmpPath, ec);
        return std::string("invalid manifest: ") + e.what();
    }
    auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                     std::chrono::system_clock::now().time_since_epoch()).count();
    std::error_code ec;
    std::filesystem::copy_file(path, path + ".bak-" + std::to_string(stamp),
                               std::filesystem::copy_options::overwrite_existing, ec);
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) return "rename failed: " + ec.message();
    return {};
}

}  // namespace leviathan::ui
