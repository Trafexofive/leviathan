#pragma once
// =============================================================================
// Timeline row types + JSON codec (foundation F2).
// Pure: protocol events + noise filter only. No Agent*, no Surface.
// =============================================================================

#include <json/json.h>

#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "src/protocol/events.hpp"
#include "src/protocol/noise.hpp"
#include "src/ui/text/sanitize.hpp"
#include "src/protocol/xml_params.hpp"

namespace leviathan::ui {

enum class PageState { Loading, Populated, Empty, Error };

enum class TimelineKind {
    User,
    Status,
    Stream,
    Thought,
    Action,
    Result,
    Response,
    Final,
    Error,
    Log,
    Ledger  // <context_ledger> block (C1)
};

struct TimelineRow {
    TimelineKind kind = TimelineKind::Log;
    std::string title{};
    std::string body{};
    bool ok = true;
    std::string actionType{};  // tool|agent|feed|relic|workflow
    std::string actionName{};
    std::string actionId{};
    std::string actionMode{};  // sync | async | fire_and_forget
    std::string actionMeta{};  // eph, timeout, …
    bool drillable = false;
    bool collapsed = false;  // operator za — session-live, not persisted
    bool turnOpen = false;   // on a prompt: its finished turn shows every step (turn_folds.hpp)
    bool partial = false;    // live streaming action args / partial tool result
    // Wall-clock span of a streamed row (first publish .. latest update), in
    // steady-clock ms. 0 = unknown (rows restored from a session).
    uint64_t startMs = 0;
    uint64_t lastMs = 0;
    std::string engine{};  // who wrote an answer, "provider/model"; empty = not recorded
};

inline const char* kindGlyph(TimelineKind k, bool ok = true) {
    switch (k) {
        case TimelineKind::User:
            return ">";
        case TimelineKind::Status:
            return "◐";
        case TimelineKind::Stream:
            return "…";
        case TimelineKind::Thought:
            return "·";
        case TimelineKind::Action:
            return "◆";
        case TimelineKind::Result:
            return ok ? "✓" : "✗";
        case TimelineKind::Response:
            return "▸";
        case TimelineKind::Final:
            return "■";
        case TimelineKind::Error:
            return "✗";
        case TimelineKind::Log:
            return " ";
        case TimelineKind::Ledger:
            return "≡";
    }
    return " ";
}

inline const char* timelineKindName(TimelineKind k) {
    switch (k) {
        case TimelineKind::User:
            return "user";
        case TimelineKind::Status:
            return "status";
        case TimelineKind::Stream:
            return "stream";
        case TimelineKind::Thought:
            return "thought";
        case TimelineKind::Action:
            return "action";
        case TimelineKind::Result:
            return "result";
        case TimelineKind::Response:
            return "response";
        case TimelineKind::Final:
            return "final";
        case TimelineKind::Error:
            return "error";
        case TimelineKind::Log:
            return "log";
        case TimelineKind::Ledger:
            return "ledger";
    }
    return "log";
}

inline TimelineKind timelineKindFromName(const std::string& s) {
    if (s == "user") return TimelineKind::User;
    if (s == "status") return TimelineKind::Status;
    if (s == "stream") return TimelineKind::Stream;
    if (s == "thought") return TimelineKind::Thought;
    if (s == "action") return TimelineKind::Action;
    if (s == "result") return TimelineKind::Result;
    if (s == "response") return TimelineKind::Response;
    if (s == "final") return TimelineKind::Final;
    if (s == "error") return TimelineKind::Error;
    if (s == "ledger") return TimelineKind::Ledger;
    return TimelineKind::Log;
}

inline bool timelineRowPersistable(const TimelineRow& row) {
    if (row.kind == TimelineKind::Stream) return false;
    if (row.kind == TimelineKind::Status) return false;
    if (row.body.empty() && row.kind != TimelineKind::Action) return false;
    return true;
}

inline std::string serializeTimeline(const std::vector<TimelineRow>& rows) {
    Json::Value arr(Json::arrayValue);
    for (const auto& row : rows) {
        if (!timelineRowPersistable(row)) continue;
        Json::Value o;
        o["kind"] = timelineKindName(row.kind);
        o["title"] = row.title;
        o["body"] = row.body;
        o["ok"] = row.ok;
        if (!row.actionType.empty()) o["actionType"] = row.actionType;
        if (!row.actionName.empty()) o["actionName"] = row.actionName;
        if (!row.actionId.empty()) o["actionId"] = row.actionId;
        if (!row.actionMode.empty()) o["actionMode"] = row.actionMode;
        if (!row.actionMeta.empty()) o["actionMeta"] = row.actionMeta;
        if (row.drillable) o["drillable"] = true;
        if (!row.engine.empty()) o["engine"] = row.engine;
        arr.append(o);
    }
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return Json::writeString(w, arr);
}

inline std::vector<TimelineRow> deserializeTimeline(const std::string& json) {
    std::vector<TimelineRow> out;
    if (json.empty()) return out;
    Json::Value root;
    Json::CharReaderBuilder rb;
    std::string errs;
    std::istringstream iss(json);
    if (!Json::parseFromStream(rb, iss, &root, &errs) || !root.isArray()) return out;
    out.reserve(root.size());
    for (const auto& o : root) {
        if (!o.isObject()) continue;
        TimelineRow row;
        row.kind = timelineKindFromName(o.get("kind", "log").asString());
        row.title = o.get("title", "").asString();
        row.body = o.get("body", "").asString();
        if (!row.body.empty()) row.body = sanitizeForDisplay(row.body);
        row.ok = o.get("ok", true).asBool();
        row.actionType = o.get("actionType", "").asString();
        row.actionName = o.get("actionName", "").asString();
        row.actionId = o.get("actionId", "").asString();
        row.actionMode = o.get("actionMode", "").asString();
        row.actionMeta = o.get("actionMeta", "").asString();
        row.drillable = o.get("drillable", false).asBool();
        row.engine = o.get("engine", "").asString();
        out.push_back(std::move(row));
    }
    return out;
}

// Action/result body presentation (Settings · BODY FMT carousel).
enum class BodyRenderMode : uint8_t { PrettyJson = 0, PrettyYaml = 1, Raw = 2 };

inline const char* bodyRenderModeName(BodyRenderMode m) {
    switch (m) {
        case BodyRenderMode::PrettyJson: return "json";
        case BodyRenderMode::PrettyYaml: return "yaml";
        case BodyRenderMode::Raw: return "raw";
    }
    return "json";
}

inline BodyRenderMode bodyRenderModeFromName(const std::string& s) {
    if (s == "yaml" || s == "pretty-yaml" || s == "pretty_yaml") return BodyRenderMode::PrettyYaml;
    if (s == "raw") return BodyRenderMode::Raw;
    if (s == "json" || s == "pretty" || s == "pretty-json" || s == "pretty_json")
        return BodyRenderMode::PrettyJson;
    // legacy compact → yaml (dense structured)
    if (s == "compact") return BodyRenderMode::PrettyYaml;
    return BodyRenderMode::PrettyJson;
}

inline bool tryParseJsonBody(const std::string& body, Json::Value& root) {
    size_t i = 0;
    while (i < body.size() &&
           (body[i] == ' ' || body[i] == '\t' || body[i] == '\n' || body[i] == '\r'))
        ++i;
    if (i >= body.size() || (body[i] != '{' && body[i] != '[')) return false;
    Json::CharReaderBuilder b;
    std::string errs;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    return r->parse(body.data() + i, body.data() + body.size(), &root, &errs);
}

inline std::string xmlTrimCopy(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\n' || s.front() == '\r' || s.front() == '\t'))
        s.erase(0, 1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\r' || s.back() == '\t'))
        s.pop_back();
    return s;
}

// Tolerant XML parameter extraction: accepts <parameter>, <param>, and
// generic <command>/<cmd>/<cwd> tags, including a still-streaming last value.
inline bool xmlParamsToJsonLoose(const std::string& body, Json::Value& out, bool allowPartial) {
    // Prose that only quotes a tag ("write <action ...>") is no parameter list.
    const size_t first = body.find_first_not_of(" \t\r\n");
    if (first == std::string::npos || body[first] != '<') return false;
    return protocol::parseXmlParams(body, out, allowPartial);
}

inline void jsonToYaml(const Json::Value& v, std::ostringstream& o, int indent);

// Pretty JSON indent. Non-JSON XML parameter bodies render as readable YAML
// instead of raw <parameter> tags; other non-JSON unchanged.
inline std::string formatActionBodyPretty(const std::string& body) {
    Json::Value root;
    if (tryParseJsonBody(body, root)) {
        Json::StreamWriterBuilder w;
        w["indentation"] = "  ";
        w["commentStyle"] = "None";
        return Json::writeString(w, root);
    }
    Json::Value xml;
    if (xmlParamsToJsonLoose(body, xml, /*allowPartial=*/true)) {
        std::ostringstream o;
        jsonToYaml(xml, o, 0);
        return o.str();
    }
    return body;
}

// Minimal JSON → YAML-ish (no external yaml lib). Good enough for tool params.
inline void jsonToYaml(const Json::Value& v, std::ostringstream& o, int indent) {
    auto pad = [&](int n) {
        for (int i = 0; i < n; ++i) o << "  ";
    };
    if (v.isObject()) {
        auto names = v.getMemberNames();
        if (names.empty()) {
            o << "{}";
            return;
        }
        bool first = true;
        for (const auto& k : names) {
            if (!first) o << '\n';
            first = false;
            pad(indent);
            o << k << ":";
            const Json::Value& c = v[k];
            if (c.isObject() || c.isArray()) {
                if ((c.isObject() && c.getMemberNames().empty()) ||
                    (c.isArray() && c.empty())) {
                    o << (c.isObject() ? " {}" : " []");
                } else {
                    o << '\n';
                    jsonToYaml(c, o, indent + 1);
                }
            } else if (c.isString()) {
                std::string s = c.asString();
                if (s.find('\n') != std::string::npos) {
                    // Multi-line args/results read dramatically cleaner as a
                    // YAML block literal than escaped "\n" soup.
                    o << " |";
                    std::istringstream lines(s);
                    std::string ln;
                    bool any = false;
                    while (std::getline(lines, ln)) {
                        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
                        o << '\n';
                        pad(indent + 1);
                        o << ln;
                        any = true;
                    }
                    if (!any) { o << '\n'; pad(indent + 1); }
                } else {
                    // Display, not serialization: show the value as the tool
                    // will receive it. Quote only when plain would be ambiguous
                    // (empty, edge spaces, YAML-special lead, ": " / " #").
                    // Never re-escape backslashes: `\033` is `\033`, not `\\033`.
                    const char lead = s.empty() ? ' ' : s.front();
                    const bool ambiguous =
                        s.empty() || s.front() == ' ' || s.back() == ' ' ||
                        std::string("-?[]{}&*!|>%@`\"'#").find(lead) != std::string::npos ||
                        s.find(": ") != std::string::npos || s.find(" #") != std::string::npos ||
                        s.find('\r') != std::string::npos;
                    o << ' ';
                    if (!ambiguous) o << s;
                    else {
                        o << '"';
                        for (char ch : s) {
                            if (ch == '"') o << '\\';
                            if (ch != '\r') o << ch;
                        }
                        o << '"';
                    }
                }
            } else if (c.isBool()) {
                o << (c.asBool() ? " true" : " false");
            } else if (c.isNull()) {
                o << " null";
            } else if (c.isNumeric()) {
                o << ' ' << c.asString();
            } else {
                o << ' ' << c.toStyledString();
            }
        }
    } else if (v.isArray()) {
        if (v.empty()) {
            o << "[]";
            return;
        }
        for (Json::ArrayIndex i = 0; i < v.size(); ++i) {
            if (i) o << '\n';
            pad(indent);
            o << "-";
            const Json::Value& c = v[i];
            if (c.isObject() || c.isArray()) {
                o << '\n';
                jsonToYaml(c, o, indent + 1);
            } else if (c.isString()) {
                o << ' ' << c.asString();
            } else if (c.isBool()) {
                o << (c.asBool() ? " true" : " false");
            } else if (c.isNull()) {
                o << " null";
            } else if (c.isNumeric()) {
                o << ' ' << c.asString();
            }
        }
    } else if (v.isString()) {
        o << v.asString();
    } else if (v.isBool()) {
        o << (v.asBool() ? "true" : "false");
    } else if (v.isNull()) {
        o << "null";
    } else if (v.isNumeric()) {
        o << v.asString();
    }
}

// Convert XML <parameter>/<param> blocks into readable key: value YAML.
inline std::string xmlParamsToYaml(const std::string& body) {
    Json::Value xml;
    if (!xmlParamsToJsonLoose(body, xml, /*allowPartial=*/true)) return body;
    std::ostringstream o;
    jsonToYaml(xml, o, 0);
    return o.str();
}

inline std::string formatActionBodyYaml(const std::string& body) {
    // JSON first (most common), then XML params, then raw.
    Json::Value root;
    if (tryParseJsonBody(body, root)) {
        std::ostringstream o;
        jsonToYaml(root, o, 0);
        return o.str();
    }
    // XML parameter bodies (<parameter>/<param>/<command>/<cmd>/<cwd>…)
    // convert to key: value YAML. Plain text returns unchanged.
    auto y = xmlParamsToYaml(body);
    if (y != body) return y;
    return body;
}

// Short chips for the TOOL header line (path / command / url …).
inline std::string actionBodyMetaChips(const std::string& body, int maxChips = 3) {
    Json::Value root;
    if (!tryParseJsonBody(body, root) || !root.isObject()) {
        if (!xmlParamsToJsonLoose(body, root, /*allowPartial=*/true)) return {};
    }
    static const char* kKeys[] = {"path", "command", "cmd", "url", "pattern",
                                  "query", "name", "file", "cwd", "mode", "op"};
    std::string out;
    int n = 0;
    for (const char* key : kKeys) {
        if (!root.isMember(key)) continue;
        const Json::Value& v = root[key];
        if (!v.isString() && !v.isNumeric() && !v.isBool()) continue;
        std::string s = v.isString() ? v.asString() : v.asString();
        if (s.empty()) continue;
        // basename-ish for paths
        if (std::string(key) == "path" || std::string(key) == "file") {
            auto slash = s.find_last_of("/");
            if (slash != std::string::npos && slash + 1 < s.size())
                s = s.substr(slash + 1);
        }
        if (s.size() > 36) s = s.substr(0, 34) + "…";
        for (char& c : s)
            if (c == '\n' || c == '\r') c = ' ';
        if (!out.empty()) out += "  ·  ";
        out += s;
        if (++n >= maxChips) break;
    }
    return out;
}

// Tolerant partial-JSON arg renderer for progressive streaming: shows keys and
// values as they arrive (unclosed strings/containers included) as clean YAML-ish
// lines instead of raw JSON fragments.
inline std::string formatPartialJsonArgs(const std::string& body) {
    struct Ctx {
        bool array = false;
        std::string pendingKey;
        bool expectValue = false;
        int indent = 0;
    };
    std::vector<Ctx> stack;
    std::vector<std::string> out;
    auto pad = [](int n) { return std::string(static_cast<size_t>(std::max(0, n)) * 2, ' '); };
    auto unescape = [](const std::string& raw) {
        std::string s;
        for (size_t i = 0; i < raw.size(); ++i) {
            char c = raw[i];
            if (c == '\\' && i + 1 < raw.size()) {
                char n = raw[++i];
                if (n == 'n') s += "\\n";
                else if (n == 't') s += "\\t";
                else if (n == 'r') s += "\\r";
                else s += n;
            } else {
                s += c;
            }
        }
        return s;
    };
    auto emitLine = [&](const Ctx& ctx, const std::string& value, bool isKey) {
        int ind = static_cast<int>(stack.size()) - 1 + ctx.indent;
        if (isKey) {
            out.push_back(pad(ind) + ctx.pendingKey + ": " + value);
        } else if (ctx.array) {
            out.push_back(pad(ind) + "- " + value);
        } else if (!ctx.pendingKey.empty()) {
            out.push_back(pad(ind) + ctx.pendingKey + ": " + value);
        } else {
            out.push_back(pad(ind) + value);
        }
    };
    auto top = [&]() -> Ctx* { return stack.empty() ? nullptr : &stack.back(); };
    auto resetPending = [&]() {
        if (Ctx* c = top()) { c->pendingKey.clear(); c->expectValue = false; }
    };
    size_t i = 0;
    auto skipWs = [&]() {
        while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i]))) ++i;
    };
    while (i < body.size()) {
        skipWs();
        if (i >= body.size()) break;
        char c = body[i];
        if (c == '{' || c == '[') {
            Ctx n;
            n.array = c == '[';
            n.indent = 0;
            if (Ctx* cur = top()) {
                if (!cur->array && !cur->pendingKey.empty()) {
                    int ind = static_cast<int>(stack.size()) - 1;
                    out.push_back(pad(ind) + cur->pendingKey + ":");
                } else if (cur->array) {
                    int ind = static_cast<int>(stack.size()) - 1;
                    out.push_back(pad(ind) + "-");
                }
                resetPending();
            }
            stack.push_back(n);
            ++i;
            continue;
        }
        if (c == '}' || c == ']') {
            if (!stack.empty()) stack.pop_back();
            ++i;
            continue;
        }
        if (c == ',') {
            resetPending();
            ++i;
            continue;
        }
        if (c == ':') {
            if (Ctx* cur = top()) cur->expectValue = true;
            ++i;
            continue;
        }
        if (c == '"') {
            ++i;
            std::string raw;
            bool closed = false;
            while (i < body.size()) {
                char ch = body[i++];
                if (ch == '\\' && i < body.size()) {
                    raw += ch;
                    raw += body[i++];
                    continue;
                }
                if (ch == '"') { closed = true; break; }
                raw += ch;
            }
            std::string val = unescape(raw);
            size_t save = i;
            skipWs();
            bool isKey = (i < body.size() && body[i] == ':');
            if (isKey) {
                if (Ctx* cur = top()) {
                    cur->pendingKey = val;
                    cur->expectValue = false;
                }
                ++i;  // consume ':'
                skipWs();
                // value follows; if container, loop will push; otherwise next scalar
                continue;
            }
            i = save;
            if (Ctx* cur = top()) {
                bool plain = !val.empty() && val.find_first_of(":#\n\r'\"") == std::string::npos;
                std::string shown;
                if (plain) shown = val + (closed ? "" : "…");
                else shown = "\"" + val + (closed ? "\"" : "…");
                emitLine(*cur, shown, false);
                resetPending();
            }
            continue;
        }
        // scalar token (number/bool/null)
        size_t start = i;
        while (i < body.size() && body[i] != ',' && body[i] != '}' && body[i] != ']' &&
               !std::isspace(static_cast<unsigned char>(body[i])))
            ++i;
        std::string val = body.substr(start, i - start);
        if (!val.empty()) {
            if (Ctx* cur = top()) {
                emitLine(*cur, val, false);
                resetPending();
            }
        } else {
            ++i;
        }
    }
    std::string outStr;
    for (size_t k = 0; k < out.size(); ++k) {
        if (k) outStr += '\n';
        outStr += out[k];
    }
    return outStr;
}

inline std::string formatActionBodyForChat(const std::string& body,
                                           BodyRenderMode mode = BodyRenderMode::PrettyJson,
                                           bool progressivePartial = false) {
    auto stripPartialTag = [](const std::string& b) {
        size_t lt = b.rfind('<');
        if (lt == std::string::npos) return b;
        if (b.find('>', lt) != std::string::npos) return b;
        return b.substr(0, lt);
    };
    std::string clean = stripPartialTag(stripAnsiEscapes(body));
    if (progressivePartial) {
        size_t lead = clean.find_first_not_of(" \t\n\r");
        if (lead != std::string::npos && (clean[lead] == '{' || clean[lead] == '[')) {
            Json::Value full;
            if (!tryParseJsonBody(clean, full)) {
                std::string partial = formatPartialJsonArgs(clean);
                if (!partial.empty()) clean = partial;
            }
        }
    }
    switch (mode) {
        case BodyRenderMode::Raw: return stripAnsiEscapes(body);
        case BodyRenderMode::PrettyYaml: return formatActionBodyYaml(clean);
        case BodyRenderMode::PrettyJson:
        default: return formatActionBodyPretty(clean);
    }
}

// Result storage keeps near-raw summary + trailing meta line. Display reformats.
inline std::string formatResultBodyForChat(const ProtocolResult& res) {
    std::string body;
    if (protocol::looksLikeSymbolDump(res.summary)) {
        body = "[symbol dump · " + std::to_string(res.summary.size()) + " bytes · collapsed]";
    } else {
        body = res.summary;  // raw; projectOneRow applies BodyRenderMode
    }
    std::string meta;
    if (res.elapsedMs > 0)
        meta += std::to_string(static_cast<int>(res.elapsedMs)) + "ms";
    if (res.outputBytes > 0) {
        if (!meta.empty()) meta += " · ";
        meta += std::to_string(res.outputBytes) + "B";
    }
    if (res.exitCode != 0) {
        if (!meta.empty()) meta += " · ";
        meta += "exit " + std::to_string(res.exitCode);
    }
    if (!meta.empty()) {
        if (!body.empty()) body = meta + "\n" + body;
        else body = meta;
    }
    return body;
}

// Apply BodyRenderMode to a stored result body (meta first line preserved).
inline std::string formatStoredResultBody(const std::string& stored, BodyRenderMode mode,
                                          bool progressivePartial = false) {
    if (stored.empty()) return stored;
    size_t nl = stored.find('\n');
    std::string meta, payload;
    // Heuristic: first line is meta if it looks like "12ms" / "12ms · 4B".
    if (nl != std::string::npos) {
        std::string first = stored.substr(0, nl);
        bool looksMeta = false;
        if (first.find("ms") != std::string::npos || first.find("exit ") != std::string::npos ||
            first.find(" bytes") != std::string::npos)
            looksMeta = true;
        if (looksMeta) {
            meta = first;
            payload = stored.substr(nl + 1);
        } else {
            payload = stored;
        }
    } else {
        payload = stored;
    }
    payload = formatActionBodyForChat(payload, mode, progressivePartial);
    // Header carries timing/exit/bytes; don't duplicate meta as body line 0.
    if (!meta.empty() && payload.empty()) return meta;
    return payload;
}

// ProtocolEvent → TimelineRow (no Agent tree; drillable resolved by caller).
inline TimelineRow rowFromProtocol(const ProtocolEvent& pe) {
    TimelineRow row;
    if (pe.kind == ProtocolEventKind::THOUGHT) {
        // HOT PATH: thoughts stream token-by-token. isThoughtNoise() runs a full
        // XML markup strip over the entire buffer — O(n) per token → UI death.
        // Only run the heavy strip on small/early payloads; large streams use the
        // cheap symbol-dump probe (early-exit scan) and let sanitize clamp later.
        const bool heavyCheck = pe.text.size() <= 512;
        // Judge symbol-dump on a FIXED 160-byte prefix only. Testing the whole
        // growing text flipped an already-visible thought to "noise" once
        // identifier-heavy prose crossed the density threshold; the reducer
        // drops noise rows, freezing the thought mid-sentence. The prefix is
        // stable once 160 bytes exist, so a shown thought never flips.
        if (protocol::looksLikeSymbolDump(pe.text.substr(0, 160)) ||
            (heavyCheck && protocol::isThoughtNoise(pe.text))) {
            row.kind = TimelineKind::Log;
            row.title = "noise";
            row.body.clear();
            row.ok = true;
            return row;
        }
        row.kind = TimelineKind::Thought;
        row.title = "thought";
        row.body = pe.text;
    } else if (pe.kind == ProtocolEventKind::STATUS) {
        // Keep status text as-is for strict mirror (filters still apply in UI).
        row.kind = TimelineKind::Status;
        row.title = pe.text.rfind("[STEER]", 0) == 0       ? "steer"
                    : pe.text.rfind("[LIMIT]", 0) == 0     ? "limit"
                    : pe.text.rfind("[FINALIZE]", 0) == 0 ? "finalize"
                    : pe.text.rfind("[TIMEOUT]", 0) == 0  ? "timeout"
                    : pe.text.rfind("[CANCEL]", 0) == 0   ? "cancel"
                    : pe.text.rfind("[FALLBACK]", 0) == 0 ? "fallback"
                    : pe.text.rfind("[ERROR]", 0) == 0    ? "error"
                                                            : "status";
        row.body = pe.text;
        row.ok = pe.text.find("⚠") == std::string::npos && pe.text.find("error") == std::string::npos
                 && pe.text.find("TIMEOUT") == std::string::npos;
    } else if (pe.kind == ProtocolEventKind::ACTION) {
        row.kind = TimelineKind::Action;
        row.actionType = pe.action.type;
        row.actionName = pe.action.name;
        row.actionId = pe.action.id;
        row.actionMode = pe.action.mode.empty() ? "sync" : pe.action.mode;
        {
            std::string meta;
            auto add = [&](const std::string& s) {
                if (s.empty()) return;
                if (!meta.empty()) meta += " ";
                meta += s;
            };
            auto eph = pe.action.modifiers.find("ephemeral");
            if (eph != pe.action.modifiers.end()) {
                const std::string& v = eph->second;
                if (v == "true" || v == "1" || v == "yes") add("eph");
            }
            auto to = pe.action.modifiers.find("timeout");
            if (to != pe.action.modifiers.end() && !to->second.empty())
                add("t" + to->second + "s");
            auto fin = pe.action.modifiers.find("final");
            if (fin != pe.action.modifiers.end() && fin->second == "true") add("final");
            row.actionMeta = meta;
        }
        row.drillable = (pe.action.type == "agent" && !pe.action.name.empty());
        row.partial = pe.action.partial;
        row.title = pe.action.type + ":" + pe.action.name + " #" + pe.action.id;
        if (row.drillable) row.title += "  ↳ enter";
        // Keep near-raw; projectOneRow applies Pretty/Compact/Raw.
        row.body = pe.action.body;
    } else if (pe.kind == ProtocolEventKind::RESULT) {
        row.kind = TimelineKind::Result;
        row.ok = true;
        row.actionId = pe.result.id;
        row.actionName = pe.result.toolName;
        row.drillable = false;
        if (pe.result.partial) {
            row.partial = true;
            row.title = "#" + pe.result.id + " " + pe.result.toolName + " · live";
            row.body = pe.result.summary;
        } else {
            row.ok = pe.result.ok;
            row.title = "#" + pe.result.id + " " + pe.result.toolName;
            row.body = formatResultBodyForChat(pe.result);
        }
    } else if (pe.kind == ProtocolEventKind::RESPONSE) {
        row.kind = TimelineKind::Response;
        row.title = "response";
        row.body = pe.text;
    } else if (pe.kind == ProtocolEventKind::RETRY) {
        row.kind = TimelineKind::Log;
        row.title = "RETRY";
        row.body = pe.text;
        row.ok = false;
    }
    return row;
}

}  // namespace leviathan::ui
