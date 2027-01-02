#pragma once
// ask_tool wire contract, shared by the TUI card, the stdin fallback, workflow
// human steps and dispatch. One JSON shape in, one JSON shape out, and one set
// of rules for what counts as an answer. No TUI types here.

#include <json/json.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace leviathan::tools {

// ── values ───────────────────────────────────────────────────────────

// A model writes numbers as strings, booleans as "true" and lists as "a, b".
// Json::Value::asX throws on those, so every read of a param goes through here.
inline std::string askText(const Json::Value& v) {
    if (v.isString()) return v.asString();
    if (v.isBool()) return v.asBool() ? "true" : "false";
    if (v.isNull()) return {};
    if (v.isDouble() && std::floor(v.asDouble()) == v.asDouble() && std::abs(v.asDouble()) < 1e15)
        return std::to_string(static_cast<long long>(v.asDouble()));
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    w["emitUTF8"] = true;
    w["precision"] = 15;
    return Json::writeString(w, v);
}

inline std::string askTrim(const std::string& s) {
    const char* ws = " \t\r\n";
    const size_t a = s.find_first_not_of(ws);
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(ws) - a + 1);
}

inline std::string askLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool askNumber(const Json::Value& v, double& out) {
    if (v.isNumeric()) {
        out = v.asDouble();
        return std::isfinite(out);
    }
    if (!v.isString()) return false;
    const std::string s = askTrim(v.asString());
    // strtod also takes "nan", "inf" and hex; none of them is an answer.
    if (s.empty() || s.find_first_not_of("+-.0123456789eE") != std::string::npos) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

inline bool askBool(const Json::Value& v, bool& out) {
    if (v.isBool()) {
        out = v.asBool();
        return true;
    }
    const std::string s = askLower(askTrim(askText(v)));
    if (s == "y" || s == "yes" || s == "true" || s == "1" || s == "ok" || s == "confirm") {
        out = true;
        return true;
    }
    if (s == "n" || s == "no" || s == "false" || s == "0" || s == "cancel") {
        out = false;
        return true;
    }
    return false;
}

inline bool askFlag(const Json::Value& v, bool fallback) {
    bool b = fallback;
    return !v.isNull() && askBool(v, b) ? b : fallback;
}

// ── params ───────────────────────────────────────────────────────────

constexpr int kAskDefaultTimeoutSec = 120;

// Canonical params: title, message, cards[], timeout_sec.
// Legacy aliases accepted once here: question/prompt → title,
// options + no cards → one choice card, default → defaultValue.
inline Json::Value normalizeAskParams(Json::Value p) {
    if (!p.isObject()) p = Json::Value(Json::objectValue);

    double seconds = 0;
    if (!askNumber(p.isMember("timeout_sec") ? p["timeout_sec"] : p["timeout"], seconds) ||
        seconds < 1)
        seconds = kAskDefaultTimeoutSec;
    p["timeout_sec"] = static_cast<int>(std::min(seconds, 86400.0));

    std::string title = askText(p["title"]);
    for (const char* alias : {"question", "prompt", "chainTitle"})
        if (title.empty()) title = askText(p[alias]);

    for (const char* alias : {"questions", "fields"})
        if (!p.isMember("cards") && (p[alias].isArray() || p[alias].isObject())) p["cards"] = p[alias];

    // `cards: {...}` is one card, and `cards: ["a", "b"]` are two questions.
    if (p["cards"].isObject()) {
        Json::Value one(Json::arrayValue);
        one.append(p["cards"]);
        p["cards"] = one;
    }
    if (!p["cards"].isArray() || p["cards"].empty()) {
        Json::Value card(Json::objectValue);
        card["id"] = "response";
        card["title"] = title.empty() ? "Question" : title;
        for (const char* alias : {"default", "defaultValue"})
            if (p.isMember(alias)) card["defaultValue"] = p[alias];
        if (p["options"].isArray() && !p["options"].empty()) {
            card["type"] = "choice";
            card["options"] = p["options"];
        } else {
            card["type"] = p["type"].isString() ? p["type"].asString() : "text";
        }
        p["cards"] = Json::Value(Json::arrayValue);
        p["cards"].append(card);
    }
    p["title"] = title.empty() ? "Agent asks" : title;
    return p;
}

// ── cards ────────────────────────────────────────────────────────────

struct AskOption {
    std::string value;
    std::string label;
    std::string description;
    bool disabled = false;
};

struct AskCard {
    std::string id;
    std::string type = "text";
    std::string title;
    std::string message;
    std::string help;
    Json::Value defaultValue;          // as given; null when there is none
    std::string confirmWord = "CONFIRM";
    std::string yesLabel = "Yes";
    std::string noLabel = "No";
    std::vector<AskOption> options;
    bool required = true;
    bool allowOther = false;           // choice kinds: a typed answer is fine too
    double numberMin = 0;
    double numberMax = 0;
    double step = 1;
    bool hasNumberMin = false;
    bool hasNumberMax = false;
    int minSelect = 0;
    int maxSelect = 0;                 // 0 = no limit

    bool isNote() const { return type == "note" || type == "info" || type == "section_header"; }
    bool hasOptions() const {
        return type == "choice" || type == "multi_choice" || type == "ranker";
    }
    bool isTyped() const {
        return type == "text" || type == "textarea" || type == "secret" || type == "number" ||
               type == "type_confirm" || type == "key_value";
    }
    bool isMultiline() const { return type == "textarea" || type == "key_value"; }
    std::string defaultText() const {
        if (type == "key_value" && defaultValue.isObject()) {
            std::string out;
            for (const auto& k : defaultValue.getMemberNames())
                out += (out.empty() ? "" : "\n") + k + "=" + askText(defaultValue[k]);
            return out;
        }
        return askText(defaultValue);
    }
    // Exact value, exact label, label in any case. Never a position: options
    // like ["1", "3", "5"] are values first.
    int findOption(const std::string& raw) const {
        const std::string s = askTrim(raw);
        for (size_t i = 0; i < options.size(); ++i)
            if (options[i].value == s) return static_cast<int>(i);
        for (size_t i = 0; i < options.size(); ++i)
            if (options[i].label == s || askLower(options[i].label) == askLower(s))
                return static_cast<int>(i);
        return -1;
    }
};

inline std::string askCardType(const Json::Value& v, bool hasOptions) {
    std::string t = askLower(askTrim(askText(v)));
    std::replace(t.begin(), t.end(), '-', '_');
    static const std::pair<const char*, const char*> kAlias[] = {
        {"string", "text"},          {"input", "text"},         {"multiline", "textarea"},
        {"password", "secret"},      {"integer", "number"},     {"int", "number"},
        {"float", "number"},         {"boolean", "confirm"},    {"bool", "confirm"},
        {"yes_no", "confirm"},       {"select", "choice"},      {"single_choice", "choice"},
        {"radio", "choice"},         {"multiselect", "multi_choice"},
        {"multi_select", "multi_choice"}, {"checkbox", "multi_choice"},
        {"rank", "ranker"},          {"ranking", "ranker"},     {"keyvalue", "key_value"},
        {"header", "section_header"}};
    for (const auto& a : kAlias)
        if (t == a.first) return a.second;
    for (const char* k : {"text", "textarea", "secret", "number", "confirm", "type_confirm",
                          "choice", "multi_choice", "ranker", "key_value", "note", "info",
                          "section_header"})
        if (t == k) return t;
    // Unknown: never leave the operator stuck on a card nobody can draw.
    return hasOptions ? "choice" : "text";
}

// Cards out of normalized params. False means the question can't be asked as
// written; `err` then says which card and what to change, for the model.
inline bool parseAskCards(const Json::Value& params, std::vector<AskCard>& out, std::string& err) {
    out.clear();
    std::set<std::string> seen;
    const Json::Value& cards = params["cards"];
    for (Json::ArrayIndex i = 0; i < cards.size(); ++i) {
        Json::Value v = cards[i];
        if (v.isString()) {
            const std::string q = v.asString();
            v = Json::Value(Json::objectValue);
            v["title"] = q;
        }
        if (!v.isObject()) {
            err = "card " + std::to_string(i + 1) + " must be an object with id, type and title";
            return false;
        }
        AskCard c;
        c.id = askTrim(askText(v["id"]));
        if (c.id.empty()) c.id = "card_" + std::to_string(i + 1);
        const std::string where = "card \"" + c.id + "\": ";
        if (!seen.insert(c.id).second) {
            err = where + "id is used twice, and each answer is stored under its id";
            return false;
        }
        c.type = askCardType(v["type"], v["options"].isArray() && !v["options"].empty());
        for (const char* alias : {"title", "question", "label", "prompt", "text"})
            if (c.title.empty()) c.title = askText(v[alias]);
        c.message = askText(v.isMember("message") ? v["message"] : v["body"]);
        if (c.title.empty() && !c.isNote()) c.title = c.id;
        c.help = askText(v["help"]);
        c.defaultValue = v.isMember("defaultValue") ? v["defaultValue"] : v["default"];
        if (v["confirmWord"].isString() && !askTrim(v["confirmWord"].asString()).empty())
            c.confirmWord = askTrim(v["confirmWord"].asString());
        if (v.isMember("yesLabel")) c.yesLabel = askText(v["yesLabel"]);
        if (v.isMember("noLabel")) c.noLabel = askText(v["noLabel"]);
        c.required = askFlag(v["required"], true);
        c.allowOther = askFlag(v["allowOther"], c.type == "choice");
        c.hasNumberMin = askNumber(v["numberMin"], c.numberMin);
        c.hasNumberMax = askNumber(v["numberMax"], c.numberMax);
        double n = 0;
        if (askNumber(v["step"], n) && n > 0) c.step = n;
        if (askNumber(v["minSelect"], n)) c.minSelect = std::max(0, static_cast<int>(n));
        if (askNumber(v["maxSelect"], n)) c.maxSelect = std::max(0, static_cast<int>(n));
        if (c.hasNumberMin && c.hasNumberMax && c.numberMin > c.numberMax) {
            err = where + "numberMin is above numberMax";
            return false;
        }
        if (c.hasOptions()) {
            int enabled = 0;
            for (const auto& o : v["options"]) {
                AskOption opt;
                if (o.isObject()) {
                    opt.label = askText(o["label"]);
                    opt.value = askText(o.isMember("value") ? o["value"] : o["id"]);
                    if (opt.value.empty()) opt.value = opt.label;
                    if (opt.label.empty()) opt.label = opt.value;
                    opt.description = askText(o["description"]);
                    opt.disabled = askFlag(o["disabled"], false);
                } else {
                    opt.value = opt.label = askText(o);
                }
                if (opt.value.empty()) {
                    err = where + "an option has neither value nor label";
                    return false;
                }
                enabled += opt.disabled ? 0 : 1;
                c.options.push_back(std::move(opt));
            }
            if (c.options.empty() || (enabled == 0 && !c.allowOther)) {
                err = where + c.type + " needs options" +
                      (c.options.empty() ? ", like options: [\"staging\", \"production\"]"
                                         : " the operator can pick: all of them are disabled");
                return false;
            }
            if (c.type == "multi_choice") {
                if (c.minSelect == 0 && c.required) c.minSelect = 1;
                if (c.minSelect > enabled || (c.maxSelect > 0 && c.maxSelect < c.minSelect)) {
                    err = where + "minSelect " + std::to_string(c.minSelect) +
                          " can't be met with " + std::to_string(enabled) + " options" +
                          (c.maxSelect > 0 ? " and maxSelect " + std::to_string(c.maxSelect) : "");
                    return false;
                }
            }
        }
        out.push_back(std::move(c));
    }
    return true;
}

// ── answers ──────────────────────────────────────────────────────────

inline std::string askRange(const AskCard& c) {
    auto num = [](double d) { return askText(Json::Value(d)); };
    if (c.hasNumberMin && c.hasNumberMax) return num(c.numberMin) + " to " + num(c.numberMax);
    if (c.hasNumberMin) return num(c.numberMin) + " or more";
    if (c.hasNumberMax) return num(c.numberMax) + " or less";
    return {};
}

// The one place that decides whether a value answers a card. `v` may be
// rewritten to its canonical form (a label to its value, 8080.0 to 8080).
inline bool checkAskAnswer(const AskCard& c, Json::Value& v, std::string& err) {
    err.clear();
    if (c.type == "text" || c.type == "textarea" || c.type == "secret") {
        if (c.required && askTrim(askText(v)).empty()) {
            err = "This one needs an answer.";
            return false;
        }
        v = askText(v);
        return true;
    }
    if (c.type == "number") {
        if (!c.required && askTrim(askText(v)).empty()) {
            v = Json::Value();
            return true;
        }
        double n = 0;
        if (!askNumber(v, n)) {
            err = "That isn't a number.";
            return false;
        }
        if ((c.hasNumberMin && n < c.numberMin) || (c.hasNumberMax && n > c.numberMax)) {
            err = "It has to be " + askRange(c) + ".";
            return false;
        }
        if (std::floor(n) == n && std::abs(n) < 1e15) v = static_cast<Json::Int64>(n);
        else v = n;
        return true;
    }
    if (c.type == "confirm") {
        bool b = false;
        if (!askBool(v, b)) {
            err = "Press y or n.";
            return false;
        }
        v = b;
        return true;
    }
    if (c.type == "type_confirm") {
        if (v.isBool() && v.asBool()) return true;
        if (askTrim(askText(v)) != c.confirmWord) {
            err = "Type " + c.confirmWord + " exactly, or press Esc to cancel.";
            return false;
        }
        v = true;
        return true;
    }
    if (c.type == "choice") {
        const int i = c.findOption(askText(v));
        if (i >= 0 && !c.options[static_cast<size_t>(i)].disabled) {
            v = c.options[static_cast<size_t>(i)].value;
            return true;
        }
        if (i < 0 && c.allowOther && !askTrim(askText(v)).empty()) {
            v = askTrim(askText(v));
            return true;
        }
        err = i >= 0 ? "That option isn't available." : "Pick one of the options.";
        return false;
    }
    if (c.type == "multi_choice" || c.type == "ranker") {
        if (!v.isArray()) {
            err = "Pick from the options.";
            return false;
        }
        Json::Value out(Json::arrayValue);
        std::set<std::string> used;
        for (const auto& item : v) {
            const int i = c.findOption(askText(item));
            std::string value = askTrim(askText(item));
            if (i >= 0 && c.options[static_cast<size_t>(i)].disabled) {
                err = c.options[static_cast<size_t>(i)].label + " isn't available.";
                return false;
            }
            if (i >= 0) value = c.options[static_cast<size_t>(i)].value;
            else if (!c.allowOther || value.empty()) {
                err = "There's no option " + (value.empty() ? "with an empty name" : value) + ".";
                return false;
            }
            if (used.insert(value).second) out.append(value);
        }
        const int n = static_cast<int>(out.size());
        if (c.type == "multi_choice" && n < c.minSelect) {
            err = "Pick at least " + std::to_string(c.minSelect) + ".";
            return false;
        }
        if (c.type == "multi_choice" && c.maxSelect > 0 && n > c.maxSelect) {
            err = "Pick at most " + std::to_string(c.maxSelect) + ".";
            return false;
        }
        v = out;
        return true;
    }
    if (c.type == "key_value") {
        if (!v.isObject()) {
            err = "Write one KEY=value per line.";
            return false;
        }
        if (c.required && v.empty()) {
            err = "This one needs at least one KEY=value.";
            return false;
        }
        return true;
    }
    return true;  // notes carry no answer
}

// One line of text into an answer: the stdin fallback and the typed cards.
// An empty line takes the default. Options may be given by number here.
inline bool askAnswerFromText(const AskCard& c, std::string line, Json::Value& out,
                              std::string& err) {
    if (askTrim(line).empty() && c.type != "type_confirm" && !c.defaultValue.isNull()) {
        out = c.defaultValue;
        if (c.isTyped() && c.type != "key_value") return checkAskAnswer(c, out, err);
        if (c.type == "key_value" && out.isObject()) return checkAskAnswer(c, out, err);
        if (c.type == "confirm" || c.type == "choice") return checkAskAnswer(c, out, err);
        if (out.isArray()) return checkAskAnswer(c, out, err);
        line = c.defaultText();
    }
    auto pick = [&](const std::string& part) -> std::string {
        if (c.findOption(part) < 0 && !part.empty() &&
            part.find_first_not_of("0123456789") == std::string::npos && part.size() < 6) {
            const size_t i = static_cast<size_t>(std::atoi(part.c_str()));
            if (i >= 1 && i <= c.options.size()) return c.options[i - 1].value;
        }
        return part;
    };
    if (c.type == "choice") {
        out = pick(askTrim(line));
        return checkAskAnswer(c, out, err);
    }
    if (c.type == "multi_choice" || c.type == "ranker") {
        out = Json::Value(Json::arrayValue);
        std::stringstream ss(line);
        for (std::string part; std::getline(ss, part, ',');)
            if (!askTrim(part).empty()) out.append(pick(askTrim(part)));
        if (!checkAskAnswer(c, out, err)) return false;
        // A short ranking keeps the rest in their order.
        if (c.type == "ranker") {
            std::set<std::string> used;
            for (const auto& o : out) used.insert(o.asString());
            for (const auto& o : c.options)
                if (!o.disabled && !used.count(o.value)) out.append(o.value);
        }
        return true;
    }
    if (c.type == "key_value") {
        out = Json::Value(Json::objectValue);
        // Lines are pairs. A single line may hold several, split at commas that
        // are followed by another KEY=.
        std::string text = line;
        if (text.find('\n') == std::string::npos) {
            for (size_t at = text.find(','); at != std::string::npos; at = text.find(',', at + 1)) {
                const size_t next = text.find(',', at + 1);
                const size_t eq = text.find('=', at + 1);
                if (eq != std::string::npos && (next == std::string::npos || eq < next))
                    text[at] = '\n';
            }
        }
        std::stringstream ss(text);
        for (std::string part; std::getline(ss, part);) {
            part = askTrim(part);
            if (part.empty() || part[0] == '#') continue;
            const size_t eq = part.find('=');
            const std::string key = askTrim(part.substr(0, eq == std::string::npos ? 0 : eq));
            if (key.empty()) {
                err = "\"" + part + "\" has no KEY= in front.";
                return false;
            }
            out[key] = askTrim(part.substr(eq + 1));
        }
        return checkAskAnswer(c, out, err);
    }
    out = line;
    return checkAskAnswer(c, out, err);
}

// What an answer reads like: labels, not values. Secrets show as dots.
inline std::string askAnswerText(const AskCard& c, const Json::Value& v, bool mask = true) {
    if (c.type == "secret" && mask) return askText(v).empty() ? "(empty)" : "••••••";
    if (c.type == "confirm") return v.asBool() ? c.yesLabel : c.noLabel;
    if (c.type == "type_confirm") return c.confirmWord;
    auto label = [&](const Json::Value& x) {
        const int i = c.findOption(askText(x));
        return i >= 0 ? c.options[static_cast<size_t>(i)].label : askText(x);
    };
    if (c.type == "choice") return label(v);
    std::string out;
    if (v.isArray()) {
        for (const auto& x : v)
            out += (out.empty() ? "" : c.type == "ranker" ? " > " : ", ") + label(x);
        return out.empty() ? "(none)" : out;
    }
    if (v.isObject()) {
        for (const auto& k : v.getMemberNames())
            out += (out.empty() ? "" : ", ") + k + "=" + askText(v[k]);
        return out.empty() ? "(none)" : out;
    }
    out = askText(v);
    return out.empty() ? "(empty)" : out;
}

// ── result ───────────────────────────────────────────────────────────

inline Json::Value askResult(bool success, bool cancelled, bool timedOut,
                             Json::Value results, const std::string& error = {}) {
    if (!results.isObject())
        results = Json::Value(Json::objectValue);
    Json::Value answered(Json::arrayValue);
    for (const auto& key : results.getMemberNames())
        answered.append(key);
    // Terminal states always win over a stale success flag. Every caller
    // (TUI, stdin fallback, dispatch, exceptions, headless) emits this one
    // shape so consumers can rely on all keys being present.
    Json::Value out;
    out["success"] = success && !cancelled && !timedOut;
    out["cancelled"] = cancelled && !timedOut;
    out["timed_out"] = timedOut;
    out["results"] = std::move(results);
    out["answered"] = answered;
    out["count"] = static_cast<Json::UInt64>(answered.size());
    if (!error.empty())
        out["error"] = error;
    return out;
}

inline Json::Value askFailure(const std::string& error) {
    return askResult(false, false, false, Json::Value(Json::objectValue), error);
}

// `output` is what the model reads: one line per card, by id. A choice the
// operator typed instead of picking says so, because it isn't a known value.
inline std::string askOutput(const std::vector<AskCard>& cards, const Json::Value& results) {
    std::string out;
    for (const auto& c : cards) {
        if (c.isNote()) continue;
        out += out.empty() ? "" : "\n";
        out += c.id + ": ";
        if (!results.isMember(c.id)) {
            out += "(not answered)";
            continue;
        }
        const Json::Value& v = results[c.id];
        out += askText(v);
        if (c.type == "secret" && !askText(v).empty())
            out += "  (kept from you. Write it like this in exec, web_fetch or a relic call and the value is "
                   "filled in while that runs. Don't ask for it again)";
        if (c.type == "choice" && c.findOption(askText(v)) < 0)
            out += "  (typed by the operator, not one of the options)";
    }
    // A handler may answer more than was asked.
    for (const auto& k : results.getMemberNames())
        if (std::none_of(cards.begin(), cards.end(), [&](const AskCard& c) { return c.id == k; }))
            out += (out.empty() ? "" : "\n") + k + ": " + askText(results[k]);
    return out;
}

// What the operator reads later: question and answer, secrets masked.
inline std::string askTranscript(const std::vector<AskCard>& cards, const Json::Value& results) {
    std::string out;
    int open = 0;
    for (const auto& c : cards) {
        if (c.isNote()) continue;
        if (!results.isMember(c.id)) {
            ++open;
            continue;
        }
        out += (out.empty() ? "" : "\n") + c.title + "  →  " + askAnswerText(c, results[c.id]);
    }
    if (open && !out.empty()) out += "\n" + std::to_string(open) + " not answered";
    return out;
}

// The same view rebuilt from the text the model got, for a session restored
// from history alone. Anything it can't place stays hidden if a secret is near.
inline std::string askTranscriptFromOutput(const std::vector<AskCard>& cards,
                                           const std::string& output) {
    Json::Value results(Json::objectValue);
    size_t from = 0;
    for (size_t i = 0; i < cards.size(); ++i) {
        if (cards[i].isNote()) continue;
        const std::string head = cards[i].id + ": ";
        const size_t at = output.compare(from, head.size(), head) == 0 ? from : std::string::npos;
        if (at == std::string::npos) return {};
        size_t end = output.size();
        for (size_t k = i + 1; k < cards.size(); ++k)
            if (!cards[k].isNote()) {
                end = output.find("\n" + cards[k].id + ": ", at);
                break;
            }
        if (end == std::string::npos) return {};
        const std::string v = output.substr(at + head.size(), end - at - head.size());
        if (v != "(not answered)") {
            Json::Value parsed;
            std::string ignored;
            if (cards[i].type == "secret") parsed = v;
            else if (!askAnswerFromText(cards[i], v, parsed, ignored)) parsed = v;
            results[cards[i].id] = parsed;
        }
        from = std::min(output.size(), end + 1);
    }
    return askTranscript(cards, results);
}

}  // namespace leviathan::tools
