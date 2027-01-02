#include "text.hpp"

#include <cstring>
#include <map>
#include <mutex>

#include "value.hpp"

namespace leviathan::workflows {

Lang langOf(const std::string& shell) {
    const std::string s = shell.substr(shell.rfind('/') + 1);
    if (s.rfind("python", 0) == 0) return Lang::Python;
    if (s == "node" || s == "bun" || s == "deno") return Lang::Node;
    return Lang::Shell;
}

// The `}` that closes the `${` whose inside starts at `from`, or npos.
static size_t closing(const std::string& s, size_t from) {
    char quote = 0;
    int depth = 0;
    for (size_t i = from; i < s.size(); ++i) {
        const char c = s[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (depth-- == 0) return i;
        } else if (c == '\n' && quote == 0 && depth == 0) {
            return std::string::npos;
        }
    }
    return std::string::npos;
}

bool shellOwned(const std::string& in) {
    if (in.empty()) return true;
    if (!std::isalpha((unsigned char)in[0]) && in[0] != '_') return in[0] != '(' && in[0] != '\'' && in[0] != '[';
    size_t i = 0;
    while (i < in.size() && (std::isalnum((unsigned char)in[i]) || in[i] == '_')) ++i;
    // `${x}` may be either; the names in scope decide. `${x:-y}`, `${x%.c}`, `${x[0]}` are the shell's.
    return i < in.size() && std::string(":%#/[^,@*=").find(in[i]) != std::string::npos;
}

std::shared_ptr<const Template> Template::compile(const std::string& text) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<const Template>> cache;
    {
        std::lock_guard<std::mutex> lock(mu);
        if (auto it = cache.find(text); it != cache.end()) return it->second;
    }
    auto t = std::make_shared<Template>();
    std::string plainText;
    auto flush = [&] {
        if (!plainText.empty()) t->parts_.push_back({plainText, nullptr, {}});
        plainText.clear();
    };
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 3, "$${") == 0) {  // a literal ${
            plainText += "${";
            i += 3;
            continue;
        }
        if (text.compare(i, 2, "${") != 0) {
            plainText += text[i++];
            continue;
        }
        const size_t end = closing(text, i + 2);
        if (end == std::string::npos) {
            t->errors_.push_back("`${` is never closed");
            plainText += text.substr(i);
            break;
        }
        const std::string inside = trimmed(text.substr(i + 2, end - i - 2));
        if (shellOwned(inside)) {
            plainText += text.substr(i, end + 1 - i);
            i = end + 1;
            continue;
        }
        auto e = Expr::compile(inside);
        if (!e->error().empty()) t->errors_.push_back("${" + inside + "}: " + e->error());
        flush();
        t->parts_.push_back({{}, e, text.substr(i, end + 1 - i)});
        i = end + 1;
    }
    flush();
    std::lock_guard<std::mutex> lock(mu);
    return cache.emplace(text, t).first->second;
}

std::vector<Ref> Template::refs() const {
    std::vector<Ref> out;
    for (const auto& p : parts_)
        if (p.expr) out.insert(out.end(), p.expr->refs().begin(), p.expr->refs().end());
    return out;
}

bool Template::constant() const {
    for (const auto& p : parts_)
        if (p.expr) return false;
    return true;
}

// `${HOME}`: one bare name nothing here answers to.
static bool foreign(const Template::Part& p, const Lookup& names) {
    const auto& refs = p.expr->refs();
    if (refs.size() != 1 || p.source != "${" + refs[0].name + "}") return false;
    Json::Value ignored;
    return !names(refs[0].name, ignored);
}

std::string Template::text(const Lookup& names, std::vector<std::string>* problems) const {
    std::string out;
    for (const auto& p : parts_)
        out += !p.expr ? p.text : foreign(p, names) ? p.source : toText(plain(p.expr->eval(names, problems)));
    return out;
}

Json::Value Template::value(const Lookup& names, std::vector<std::string>* problems) const {
    if (single() && !foreign(parts_[0], names)) return plain(parts_[0].expr->eval(names, problems));
    return text(names, problems);
}

// ── Values as code ──

namespace {

std::string escaped(const std::string& s, const char* special) {
    std::string out;
    for (char c : s) {
        if (std::strchr(special, c)) out += '\\';
        out += c;
    }
    return out;
}

std::string listText(const Json::Value& v) {
    if (!v.isArray()) return toText(v);
    std::string out;
    for (const auto& e : v) out += (out.empty() ? "" : " ") + toText(e);
    return out;
}

// Follows a shell script's quoting.
struct ShellPen {
    enum Mode { Bare, Single, Double, Ansi, Comment, Arith, Doc, RawDoc };
    struct Level {
        Mode mode;
        int parens = 0;
        bool tick = false;
    };
    std::vector<Level> levels{{Bare}};
    struct Pending {
        std::string word;
        bool raw, dash;
    };
    std::vector<Pending> docs;  // here-documents that start at the next line
    std::string docWord, line;
    bool docDash = false;
    char prev = '\n';

    Level& top() { return levels.back(); }

    void feed(const std::string& s) {
        for (size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            const Mode m = top().mode;
            if (m == Doc || m == RawDoc) {
                if (c == '\n') {
                    std::string l = line;
                    if (docDash) l.erase(0, l.find_first_not_of('\t'));
                    line.clear();
                    if (l == docWord) {
                        levels.pop_back();
                        prev = '\n';
                        openDoc();
                    }
                } else {
                    line += c;
                }
                continue;
            }
            switch (m) {
                case Single:
                    if (c == '\'') levels.pop_back();
                    break;
                case Ansi:
                    if (c == '\\') ++i;
                    else if (c == '\'') levels.pop_back();
                    break;
                case Comment:
                    if (c == '\n') {
                        levels.pop_back();
                        prev = '\n';
                        openDoc();
                        continue;
                    }
                    break;
                case Double:
                    if (c == '\\') ++i;
                    else if (c == '"') levels.pop_back();
                    else if (c == '`') levels.push_back({Bare, 0, true});
                    else if (s.compare(i, 3, "$((") == 0) { levels.push_back({Arith, 2}); i += 2; }
                    else if (s.compare(i, 2, "$(") == 0) { levels.push_back({Bare}); ++i; prev = '('; continue; }
                    break;
                case Arith:
                    if (c == '(') ++top().parens;
                    else if (c == ')' && --top().parens == 0) levels.pop_back();
                    break;
                case Bare:
                    if (c == '\\') { ++i; prev = 'x'; continue; }
                    if (c == '\'') levels.push_back({prev == '$' ? Ansi : Single});
                    else if (c == '"') levels.push_back({Double});
                    else if (c == '#' && (prev == '\n' || prev == ' ' || prev == '\t' || prev == ';' || prev == '('))
                        levels.push_back({Comment});
                    else if (c == '`') {
                        if (top().tick) levels.pop_back();
                        else levels.push_back({Bare, 0, true});
                    } else if (s.compare(i, 3, "$((") == 0) { levels.push_back({Arith, 2}); i += 2; }
                    else if (s.compare(i, 2, "$(") == 0 || s.compare(i, 2, "<(") == 0 || s.compare(i, 2, ">(") == 0) {
                        levels.push_back({Bare});
                        ++i;
                        prev = '(';
                        continue;
                    } else if (c == '(') ++top().parens;
                    else if (c == ')') {
                        if (top().parens > 0) --top().parens;
                        else if (levels.size() > 1 && !top().tick) levels.pop_back();
                    } else if (s.compare(i, 2, "<<") == 0 && s.compare(i, 3, "<<<") != 0) {
                        i = readDoc(s, i + 2) - 1;
                        prev = 'x';
                        continue;
                    } else if (s.compare(i, 3, "<<<") == 0) {
                        i += 2;
                    } else if (c == '\n') {
                        prev = '\n';
                        openDoc();
                        continue;
                    }
                    break;
                default:
                    break;
            }
            prev = c;
        }
    }

    size_t readDoc(const std::string& s, size_t i) {
        Pending d{{}, false, false};
        if (i < s.size() && s[i] == '-') { d.dash = true; ++i; }
        while (i < s.size() && s[i] == ' ') ++i;
        for (; i < s.size() && !std::strchr(" \t\n;|&<>()", s[i]); ++i) {
            if (s[i] == '\'' || s[i] == '"' || s[i] == '\\') d.raw = true;
            else d.word += s[i];
        }
        docs.push_back(d);
        return i;
    }
    void openDoc() {
        if (docs.empty()) return;
        docWord = docs.front().word;
        docDash = docs.front().dash;
        levels.push_back({docs.front().raw ? RawDoc : Doc});
        docs.erase(docs.begin());
        line.clear();
    }

    std::string write(const Json::Value& v, std::string& error, const std::string& source) {
        const std::string t = listText(v);
        std::string out;
        switch (top().mode) {
            case Bare: out = shellQuote(v); break;
            case Single:
                for (char c : t) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
                break;
            case Double: out = escaped(t, "\\\"$`"); break;
            case Ansi: out = escaped(t, "\\'"); break;
            case Comment:
                out = t;
                for (char& c : out) if (c == '\n') c = ' ';
                break;
            case Arith: {
                double d = 0;
                if (!asNumber(v, d)) error = source + " is not a number, and it stands in $(( ))";
                out = t;
                break;
            }
            case Doc: out = escaped(t, "\\$`"); [[fallthrough]];
            case RawDoc: {
                if (top().mode == RawDoc) out = t;
                size_t from = 0;
                const std::string seen = line + t + "\n";
                for (size_t nl; (nl = seen.find('\n', from)) != std::string::npos; from = nl + 1)
                    if (seen.substr(from, nl - from) == docWord)
                        error = source + " holds the line `" + docWord + "`, which would end the here-document";
                break;
            }
        }
        if (top().mode == Doc || top().mode == RawDoc) {
            const size_t nl = t.rfind('\n');
            line = nl == std::string::npos ? line + t : t.substr(nl + 1);
        }
        // Backquotes take one layer of backslashes off before they parse what is inside.
        for (const auto& l : levels)
            if (l.tick) out = escaped(out, "\\$`");
        prev = 'x';
        return out;
    }
};

// Python and JavaScript: a literal outside quotes, its inside when quoted.
struct ScriptPen {
    Lang lang;
    std::string quote;  // open quote, or "#" in a comment

    void feed(const std::string& s) {
        for (size_t i = 0; i < s.size(); ++i) {
            if (quote == "#") {
                if (s[i] == '\n') quote.clear();
            } else if (!quote.empty()) {
                if (s[i] == '\\') ++i;
                else if (s.compare(i, quote.size(), quote) == 0) {
                    i += quote.size() - 1;
                    quote.clear();
                }
            } else if ((lang == Lang::Python && s[i] == '#') || (lang == Lang::Node && s.compare(i, 2, "//") == 0)) {
                quote = "#";
            } else if (s[i] == '\'' || s[i] == '"' || (lang == Lang::Node && s[i] == '`')) {
                const std::string three(3, s[i]);
                quote = lang == Lang::Python && s.compare(i, 3, three) == 0 ? three : std::string(1, s[i]);
                i += quote.size() - 1;
            }
        }
    }

    static std::string python(const Json::Value& v) {
        if (v.isNull()) return "None";
        if (v.isBool()) return v.asBool() ? "True" : "False";
        if (v.isArray()) {
            std::string out = "[";
            for (const auto& e : v) out += (out.size() > 1 ? ", " : "") + python(e);
            return out + "]";
        }
        if (v.isObject()) {
            std::string out = "{";
            for (const auto& k : v.getMemberNames()) out += (out.size() > 1 ? ", " : "") + toJson(k) + ": " + python(v[k]);
            return out + "}";
        }
        return toJson(v);
    }

    std::string write(const Json::Value& v) const {
        if (quote.empty()) return lang == Lang::Python ? python(v) : toJson(v);
        std::string t = toText(v);
        if (quote == "#") {
            for (char& c : t) if (c == '\n') c = ' ';
            return t;
        }
        t = toJson(t);
        t = t.substr(1, t.size() - 2);
        if (quote[0] == '\'') t = escaped(t, "'");
        if (quote[0] == '`') t = escaped(t, "`$");
        return t;
    }
};

}  // namespace

std::string Template::code(Lang lang, const Lookup& names, std::string& error,
                           std::vector<std::string>* problems) const {
    if (lang == Lang::Text) return text(names, problems);
    ShellPen shell;
    ScriptPen script{lang, {}};
    auto feed = [&](const std::string& s) { lang == Lang::Shell ? shell.feed(s) : script.feed(s); };
    std::string out;
    for (const auto& p : parts_) {
        if (!p.expr || foreign(p, names)) {
            const std::string& t = p.expr ? p.source : p.text;
            out += t;
            feed(t);
            continue;
        }
        const Json::Value v = plain(p.expr->eval(names, problems));
        if (p.expr->usesFilter("raw") || p.expr->usesFilter("sh")) {
            const std::string t = toText(v);
            out += t;
            feed(t);
            continue;
        }
        out += lang == Lang::Shell ? shell.write(v, error, p.source) : script.write(v);
    }
    return out;
}

Json::Value resolve(const Json::Value& v, const Lookup& names, std::vector<std::string>* problems) {
    if (v.isString()) return Template::compile(v.asString())->value(names, problems);
    if (v.isObject()) {
        Json::Value out(Json::objectValue);
        for (const auto& k : v.getMemberNames()) out[k] = resolve(v[k], names, problems);
        return out;
    }
    if (v.isArray()) {
        Json::Value out(Json::arrayValue);
        for (const auto& e : v) out.append(resolve(e, names, problems));
        return out;
    }
    return v;
}

void eachText(const Json::Value& v, const std::function<void(const std::string&)>& fn) {
    if (v.isString()) fn(v.asString());
    else if (v.isObject() || v.isArray())
        for (const auto& e : v) eachText(e, fn);
}

}  // namespace leviathan::workflows
