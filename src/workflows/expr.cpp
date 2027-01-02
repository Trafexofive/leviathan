#include "expr.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>

#include "text.hpp"
#include "value.hpp"

namespace leviathan::workflows {

struct ExprNode {
    enum Kind { Literal, Text, Name, Word, Path, Not, Neg, Binary, Ternary, Filter } kind = Literal;
    Json::Value value;            // Literal; Text holds its template
    std::string name;             // Name, Word, operator, filter, path key
    std::vector<std::shared_ptr<ExprNode>> kids;
};
using NodePtr = std::shared_ptr<ExprNode>;

// ── Parsing ──

static bool wordStart(char c) { return std::isalpha((unsigned char)c) || c == '_'; }
static bool wordChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

struct ExprParser {
    const std::string& s;
    Expr& out;
    size_t at = 0;

    struct Bad {
        std::string why;
    };

    void ws() {
        while (at < s.size() && std::isspace((unsigned char)s[at])) ++at;
    }
    bool eat(const char* tok) {
        ws();
        const std::string t = tok;
        if (s.compare(at, t.size(), t) != 0) return false;
        if (wordStart(t[0]) && at + t.size() < s.size() &&
            (wordChar(s[at + t.size()]) || s[at + t.size()] == '.' || s[at + t.size()] == '-'))
            return false;  // `order`, not `or`
        at += t.size();
        return true;
    }
    NodePtr node(ExprNode::Kind k, std::string name = {}, std::vector<NodePtr> kids = {}) {
        auto n = std::make_shared<ExprNode>();
        n->kind = k;
        n->name = std::move(name);
        n->kids = std::move(kids);
        return n;
    }

    // `review-2` is one name; a minus needs a space around it.
    std::string word() {
        const size_t from = at;
        while (at < s.size() &&
               (wordChar(s[at]) || (s[at] == '-' && at + 1 < s.size() && wordChar(s[at + 1]) && at > from)))
            ++at;
        return s.substr(from, at - from);
    }

    NodePtr ternary() {
        NodePtr a = coalesce();
        ws();
        if (at < s.size() && s[at] == '?' && s.compare(at, 2, "??") != 0) {
            ++at;
            NodePtr b = ternary();
            if (!eat(":")) throw Bad{"`?` needs a `:`"};
            return node(ExprNode::Ternary, {}, {a, b, ternary()});
        }
        return a;
    }
    NodePtr coalesce() {
        const size_t before = out.refs_.size();
        NodePtr a = either();
        while (eat("??")) {
            for (size_t i = before; i < out.refs_.size(); ++i) out.refs_[i].needed = false;
            a = node(ExprNode::Binary, "??", {a, either()});
        }
        return a;
    }
    NodePtr either() {
        NodePtr a = both();
        while (eat("||") || eat("or")) a = node(ExprNode::Binary, "or", {a, both()});
        return a;
    }
    NodePtr both() {
        NodePtr a = negated();
        while (eat("&&") || eat("and")) a = node(ExprNode::Binary, "and", {a, negated()});
        return a;
    }
    NodePtr negated() {
        ws();
        if (eat("not") || (at < s.size() && s[at] == '!' && s.compare(at, 2, "!=") != 0 && ++at))
            return node(ExprNode::Not, {}, {negated()});
        return comparison();
    }
    NodePtr comparison() {
        NodePtr a = sum();
        for (const char* op : {"==", "!=", "<=", ">=", "<", ">", "in"}) {
            if (!eat(op)) continue;
            NodePtr b = sum(std::string(op) != "in");
            return node(ExprNode::Binary, op, {a, b});
        }
        return a;
    }
    NodePtr sum(bool right = false) {
        NodePtr a = product(right);
        for (;;) {
            ws();
            if (at < s.size() && (s[at] == '+' || s[at] == '-')) {
                const std::string op(1, s[at++]);
                a = node(ExprNode::Binary, op, {a, product(false)});
            } else {
                return a;
            }
        }
    }
    NodePtr product(bool right) {
        NodePtr a = unary(right);
        for (;;) {
            ws();
            if (at < s.size() && (s[at] == '*' || s[at] == '/' || s[at] == '%')) {
                const std::string op(1, s[at++]);
                a = node(ExprNode::Binary, op, {a, unary(false)});
            } else {
                return a;
            }
        }
    }
    NodePtr unary(bool right) {
        ws();
        if (at < s.size() && s[at] == '-' && at + 1 < s.size() && !std::isdigit((unsigned char)s[at + 1])) {
            ++at;
            return node(ExprNode::Neg, {}, {unary(false)});
        }
        return postfix(right);
    }

    NodePtr postfix(bool right) {
        NodePtr a = primary(right);
        for (;;) {
            ws();
            if (at + 1 < s.size() && s[at] == '|' && s[at + 1] != '|') {
                ++at;
                ws();
                const std::string name = word();
                if (name.empty()) throw Bad{"`|` needs a filter name"};
                const auto known = filterNames();
                if (std::find(known.begin(), known.end(), name) == known.end()) {
                    const std::string near = nearest(name, known);
                    throw Bad{"no filter called `" + name + "`" + (near.empty() ? "" : ", did you mean `" + near + "`")};
                }
                out.filters_.push_back(name);
                NodePtr f = node(ExprNode::Filter, name, {a});
                if (at < s.size() && s[at] == ':' && at + 1 < s.size() && !std::isspace((unsigned char)s[at + 1])) {
                    do {
                        ++at;
                        f->kids.push_back(filterArg());
                        // The first one may well be a field called like a step.
                        if (f->kids.size() == 2 && !out.words_.empty() && f->kids[1]->kind == ExprNode::Literal && toText(f->kids[1]->value) == out.words_.back()) out.words_.pop_back();
                    } while (at < s.size() && s[at] == ',');
                }
                a = f;
            } else {
                return a;
            }
        }
    }

    NodePtr filterArg() {
        if (at < s.size() && (s[at] == '\'' || s[at] == '"')) return quoted();
        if (s.compare(at, 2, "${") == 0) return primary(false);
        if (at < s.size() && s[at] == '(') {
            ++at;
            NodePtr n = ternary();
            if (!eat(")")) throw Bad{"missing `)`"};
            return n;
        }
        const size_t from = at;
        while (at < s.size() && !std::isspace((unsigned char)s[at]) && !std::strchr(",|)}?", s[at])) ++at;
        NodePtr n = node(ExprNode::Literal);
        const std::string t = s.substr(from, at - from);
        double d = 0;
        if (asNumber(t, d) && std::floor(d) == d)
            n->value = (Json::Int64)d;
        else {
            n->value = t;
            out.words_.push_back(t);
        }
        return n;
    }

    NodePtr quoted() {
        const char q = s[at++];
        std::string text;
        for (; at < s.size() && s[at] != q; ++at) {
            if (s[at] == '\\' && at + 1 < s.size()) {
                const char e = s[++at];
                if (e == 'n') text += '\n';
                else if (e == 't') text += '\t';
                else if (e == q || e == '\\') text += e;
                else { text += '\\'; text += e; }
            } else {
                text += s[at];
            }
        }
        if (at >= s.size()) throw Bad{std::string("missing closing ") + q};
        ++at;
        NodePtr n = node(text.find("${") == std::string::npos ? ExprNode::Literal : ExprNode::Text);
        n->value = text;
        if (n->kind == ExprNode::Text)
            for (const auto& r : Template::compile(text)->refs()) out.refs_.push_back(r);
        return n;
    }

    NodePtr primary(bool right) {
        ws();
        if (at >= s.size()) throw Bad{"something is missing at the end"};
        const char c = s[at];
        if (c == '(') {
            ++at;
            NodePtr n = ternary();
            if (!eat(")")) throw Bad{"missing `)`"};
            return path(n, nullptr);
        }
        if (s.compare(at, 2, "${") == 0) {  // `${a} == b`, the older way to write a name
            at += 2;
            NodePtr n = ternary();
            if (!eat("}")) throw Bad{"missing `}`"};
            return n;
        }
        if (c == '\'' || c == '"') return quoted();
        if (c == '[') {
            ++at;
            NodePtr list = node(ExprNode::Filter, "list");
            ws();
            if (eat("]")) return list;
            do list->kids.push_back(ternary());
            while (eat(","));
            if (!eat("]")) throw Bad{"missing `]`"};
            return list;
        }
        if (std::isdigit((unsigned char)c) || (c == '-' && at + 1 < s.size() && std::isdigit((unsigned char)s[at + 1]))) {
            const size_t from = at++;
            while (at < s.size() && (wordChar(s[at]) || s[at] == '.')) ++at;
            NodePtr n = node(ExprNode::Literal);
            const std::string t = s.substr(from, at - from);
            double d = 0;
            if (!asNumber(t, d))
                n->value = t;  // 2026x: a word
            else if (std::floor(d) == d && t.find('.') == std::string::npos)
                n->value = (Json::Int64)d;
            else
                n->value = d;
            return n;
        }
        if (!wordStart(c)) throw Bad{std::string("did not expect `") + c + "`"};
        const std::string w = word();
        if (w == "true" || w == "false" || w == "null") {
            NodePtr n = node(ExprNode::Literal);
            if (w != "null") n->value = w == "true";
            return n;
        }
        const auto named = filterNames();
        if (at < s.size() && s[at] == '(')
            throw Bad{std::count(named.begin(), named.end(), w) ? "`" + w + "` comes after what it works on, as in `x|" + w + "`" : "there is no `" + w + "()`, and nothing else is called with brackets"};
        const bool dotted = at < s.size() && s[at] == '.';
        if (right && !dotted) {
            out.words_.push_back(w);
            return node(ExprNode::Word, w);
        }
        out.refs_.push_back({w, {}, true});
        const size_t ref = out.refs_.size() - 1;
        return path(node(ExprNode::Name, w), &ref);
    }

    NodePtr path(NodePtr base, const size_t* ref) {
        std::string keys;
        while (at + 1 < s.size() && s[at] == '.' && (wordChar(s[at + 1]) || s[at + 1] == '*')) {
            ++at;
            std::string key;
            if (s[at] == '*') {
                key = "*";
                ++at;
            } else {
                key = word();
            }
            keys += (keys.empty() ? "" : ".") + key;
        }
        if (keys.empty()) return base;
        if (ref) out.refs_[*ref].path = keys;
        return node(ExprNode::Path, keys, {base});
    }
};

std::shared_ptr<const Expr> Expr::compile(const std::string& text) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<const Expr>> cache;
    {
        std::lock_guard<std::mutex> lock(mu);
        if (auto it = cache.find(text); it != cache.end()) return it->second;
    }
    auto e = std::make_shared<Expr>();
    ExprParser p{text, *e};
    try {
        e->root_ = p.ternary();
        p.ws();
        if (p.at < text.size()) {
            const std::string rest = text.substr(p.at, 24);
            throw ExprParser::Bad{"did not understand `" + rest + "`"};
        }
    } catch (const ExprParser::Bad& b) {
        e->error_ = b.why;
        e->root_.reset();
    }
    std::lock_guard<std::mutex> lock(mu);
    return cache.emplace(text, e).first->second;
}

bool Expr::usesFilter(const std::string& name) const {
    return std::find(filters_.begin(), filters_.end(), name) != filters_.end();
}

// ── Filters ──

std::string shellQuoteText(const std::string& s) {
    if (!s.empty() && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./:=@%+,-") ==
                          std::string::npos)
        return s;
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

std::string shellQuote(const Json::Value& v) {
    if (!v.isArray()) return shellQuoteText(toText(v));
    std::string out;
    for (const auto& e : v) out += (out.empty() ? "" : " ") + shellQuoteText(toText(e));
    return out;
}

using Args = std::vector<Json::Value>;
using Problems = std::vector<std::string>;
using FilterFn = std::function<Json::Value(const Json::Value&, const Args&, Problems*)>;

static Json::Value listOf(const Json::Value& v) {
    if (v.isArray()) return v;
    Json::Value out(Json::arrayValue);
    if (v.isString()) {
        std::istringstream in(v.asString());
        for (std::string l; std::getline(in, l);) out.append(l);
    } else if (v.isObject()) {
        for (const auto& k : v.getMemberNames()) out.append(v[k]);
    } else if (!v.isNull()) {
        out.append(v);
    }
    return out;
}
static std::string arg(const Args& a, size_t i, const std::string& def = {}) {
    return i < a.size() ? toText(a[i]) : def;
}
static long long count(const Args& a, size_t i, long long def) {
    double d = 0;
    return i < a.size() && asNumber(a[i], d) ? (long long)d : def;
}
static std::vector<Json::Value> vec(const Json::Value& l) { return {l.begin(), l.end()}; }
static Json::Value arr(const std::vector<Json::Value>& v) {
    Json::Value out(Json::arrayValue);
    for (const auto& e : v) out.append(e);
    return out;
}
static std::string linesOf(const std::vector<Json::Value>& v, const std::string& by) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) out += (i ? by : "") + toText(plain(v[i]));
    return out;
}

static std::regex pattern(const std::string& re, Problems* problems) {
    try {
        return std::regex(re);
    } catch (const std::regex_error&) {
        if (problems) problems->push_back("`" + re + "` is no regular expression");
        return std::regex("$^");
    }
}

static const std::map<std::string, FilterFn>& filters() {
#define TEXT_FILTER(body) \
    [](const Json::Value& v, const Args& a, Problems* p) -> Json::Value { (void)a; (void)p; const std::string t = toText(v); body }
#define LIST_FILTER(body) \
    [](const Json::Value& v, const Args& a, Problems* p) -> Json::Value { (void)a; (void)p; const auto l = vec(listOf(v)); body }
    static const std::map<std::string, FilterFn> table = {
        {"trim", TEXT_FILTER(return trimmed(t);)},
        {"lower", TEXT_FILTER(std::string o = t; for (char& c : o) c = (char)std::tolower((unsigned char)c); return o;)},
        {"upper", TEXT_FILTER(std::string o = t; for (char& c : o) c = (char)std::toupper((unsigned char)c); return o;)},
        {"lines", TEXT_FILTER(Json::Value o(Json::arrayValue); std::istringstream in(t);
                              for (std::string l; std::getline(in, l);) if (!trimmed(l).empty()) o.append(l); return o;)},
        {"split", TEXT_FILTER(Json::Value o(Json::arrayValue); const std::string by = arg(a, 0, ",");
                              if (t.empty() || by.empty()) return o;
                              size_t from = 0; for (size_t at; (at = t.find(by, from)) != std::string::npos; from = at + by.size()) o.append(t.substr(from, at - from));
                              o.append(t.substr(from)); return o;)},
        {"join", LIST_FILTER(return linesOf(l, arg(a, 0, "\n"));)},
        {"head", LIST_FILTER(std::vector<Json::Value> o(l.begin(), l.begin() + std::min<size_t>(l.size(), (size_t)count(a, 0, 20))); return linesOf(o, "\n");)},
        {"tail", LIST_FILTER(const size_t n = std::min<size_t>(l.size(), (size_t)count(a, 0, 20));
                             std::vector<Json::Value> o(l.end() - (long)n, l.end()); return linesOf(o, "\n");)},
        {"cut", TEXT_FILTER(size_t n = (size_t)count(a, 0, 2000); if (t.size() <= n) return t;
                            while (n && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
                            return t.substr(0, n) + "\n[" + std::to_string(t.size() - n) + " more bytes]";)},
        {"indent", TEXT_FILTER(const std::string pad((size_t)count(a, 0, 2), ' '); std::string o; bool start = true;
                               for (char c : t) { if (start && c != '\n') o += pad; start = c == '\n'; o += c; } return o;)},
        {"replace", TEXT_FILTER(const std::string x = arg(a, 0); const std::string y = arg(a, 1); if (x.empty()) return t; std::string o; size_t from = 0;
                                for (size_t at; (at = t.find(x, from)) != std::string::npos; from = at + x.size()) o += t.substr(from, at - from) + y;
                                return o + t.substr(from);)},
        {"match", TEXT_FILTER(return std::regex_search(t, pattern(arg(a, 0), p));)},
        {"find", TEXT_FILTER(std::smatch m; if (!std::regex_search(t, m, pattern(arg(a, 0), p))) return Json::Value();
                             return m.size() > 1 ? m[1].str() : m[0].str();)},
        {"basename", TEXT_FILTER(std::string o = t; while (o.size() > 1 && o.back() == '/') o.pop_back(); return o.substr(o.rfind('/') + 1);)},
        {"dirname", TEXT_FILTER(const size_t at = t.rfind('/'); return at == std::string::npos ? std::string(".") : at == 0 ? std::string("/") : t.substr(0, at);)},
        {"ext", TEXT_FILTER(const size_t at = t.rfind('.'); const size_t slash = t.rfind('/');
                            return at == std::string::npos || (slash != std::string::npos && at < slash) ? std::string() : t.substr(at + 1);)},
        {"hash", TEXT_FILTER(return hashText(t);)},
        {"parse", TEXT_FILTER(Json::Value o; double d = 0;
                             if (const std::string bare = trimmed(t); asNumber(bare, d)) {
                                 if (std::floor(d) == d && bare.find_first_of(".eE") == std::string::npos) return (Json::Int64)d;
                                 return d;
                             } else if (bare == "true" || bare == "false") return bare == "true";
                             if (!extractJson(t, o)) { if (p) p->push_back("there is no JSON to parse"); return Json::Value(); } return o;)},
        {"json", [](const Json::Value& v, const Args&, Problems*) -> Json::Value { return toJson(v); }},
        {"sh", [](const Json::Value& v, const Args&, Problems*) -> Json::Value { return shellQuote(v); }},
        {"raw", [](const Json::Value& v, const Args&, Problems*) -> Json::Value { return v; }},
        {"default", [](const Json::Value& v, const Args& a, Problems*) -> Json::Value {
             return (v.isNull() || (v.isString() && v.asString().empty())) && !a.empty() ? a[0] : v; }},
        {"keys", [](const Json::Value& v, const Args&, Problems*) -> Json::Value {
             Json::Value o(Json::arrayValue); if (v.isObject()) for (const auto& k : v.getMemberNames()) o.append(k); return o; }},
        {"values", LIST_FILTER(return arr(l);)},
        {"len", [](const Json::Value& v, const Args&, Problems*) -> Json::Value {
             if (v.isString()) return (Json::Int64)v.asString().size();
             return v.isArray() || v.isObject() ? (Json::Int64)v.size() : (Json::Int64)0; }},
        {"first", LIST_FILTER(return l.empty() ? Json::Value() : l.front();)},
        {"last", LIST_FILTER(return l.empty() ? Json::Value() : l.back();)},
        {"take", LIST_FILTER(return arr({l.begin(), l.begin() + std::min<long>((long)l.size(), (long)count(a, 0, 10))});)},
        {"skip", LIST_FILTER(return arr({l.begin() + std::min<long>((long)l.size(), (long)count(a, 0, 1)), l.end()});)},
        {"reverse", LIST_FILTER(return arr({l.rbegin(), l.rend()});)},
        {"sort", LIST_FILTER(auto o = l; const std::string f = arg(a, 0);
                             std::stable_sort(o.begin(), o.end(), [&](const Json::Value& x, const Json::Value& y) {
                                 return f.empty() ? compare(x, y) < 0 : compare(descend(x, f), descend(y, f)) < 0; }); return arr(o);)},
        {"uniq", LIST_FILTER(std::vector<Json::Value> o; std::set<std::string> seen; for (const auto& e : l) if (!e.isNull() && seen.insert(toText(e)).second) o.push_back(e); return arr(o);)},
        {"flat", LIST_FILTER(std::vector<Json::Value> o; for (const auto& raw : l) { const Json::Value e = plain(raw);
                             if (e.isArray()) { for (const auto& x : e) o.push_back(x); } else if (!e.isNull()) o.push_back(e); } return arr(o);)},
        {"pluck", LIST_FILTER(std::vector<Json::Value> o; for (const auto& e : l) { Json::Value got = descend(e, arg(a, 0)); if (!got.isNull()) o.push_back(got); } return arr(o);)},
        {"where", LIST_FILTER(std::vector<Json::Value> o; for (const auto& e : l) { const Json::Value got = descend(e, arg(a, 0));
                              if (a.size() > 1 ? looseEqual(got, a[1]) : truthy(got)) o.push_back(e); } return arr(o);)},
        {"without", LIST_FILTER(std::vector<Json::Value> o; for (const auto& e : l) { const Json::Value got = descend(e, arg(a, 0));
                                if (!(a.size() > 1 ? looseEqual(got, a[1]) : truthy(got))) o.push_back(e); } return arr(o);)},
        {"group", LIST_FILTER(Json::Value o(Json::objectValue); for (const auto& e : l) o[toText(plain(descend(e, arg(a, 0))))].append(plain(e)); return o;)},
        {"count", LIST_FILTER(Json::Value o(Json::objectValue); for (const auto& e : l) { Json::Value& n = o[toText(plain(a.empty() ? e : descend(e, arg(a, 0))))];
                              n = (n.isNull() ? 0 : n.asInt()) + 1; } return o;)},
        {"sum", LIST_FILTER(double n = 0; for (const auto& e : l) { double d = 0; if (asNumber(plain(e), d)) n += d; }
                            return std::floor(n) == n ? Json::Value((Json::Int64)n) : Json::Value(n);)},
        {"min", LIST_FILTER(return l.empty() ? Json::Value() : *std::min_element(l.begin(), l.end(), [](const auto& x, const auto& y) { return compare(plain(x), plain(y)) < 0; });)},
        {"max", LIST_FILTER(return l.empty() ? Json::Value() : *std::max_element(l.begin(), l.end(), [](const auto& x, const auto& y) { return compare(plain(x), plain(y)) < 0; });)},
        // The value more than half of them share, else null.
        {"majority", LIST_FILTER(for (const auto& x : l) { size_t n = 0; for (const auto& y : l) n += looseEqual(x, y); if (n * 2 > l.size()) return plain(x); } return Json::Value();)},
    };
#undef TEXT_FILTER
#undef LIST_FILTER
    return table;
}

std::vector<std::string> filterNames() {
    std::vector<std::string> out;
    for (const auto& [k, _] : filters()) out.push_back(k);
    return out;
}

// ── Evaluation ──

static Json::Value run(const ExprNode& n, const Lookup& names, Problems* problems) {
    auto kid = [&](size_t i) { return run(*n.kids[i], names, problems); };
    switch (n.kind) {
        case ExprNode::Literal:
            return n.value;
        case ExprNode::Text:
            return Template::compile(n.value.asString())->text(names, problems);
        case ExprNode::Word:
            return n.name;
        case ExprNode::Name: {
            Json::Value v;
            return names(n.name, v) ? v : Json::Value();
        }
        case ExprNode::Path:
            return descend(kid(0), n.name);
        case ExprNode::Not:
            return !truthy(kid(0));
        case ExprNode::Neg: {
            double d = 0;
            asNumber(kid(0), d);
            return -d;
        }
        case ExprNode::Ternary:
            return truthy(kid(0)) ? kid(1) : kid(2);
        case ExprNode::Filter: {
            if (n.name == "list") {
                Json::Value out(Json::arrayValue);
                for (size_t i = 0; i < n.kids.size(); ++i) out.append(plain(kid(i)));
                return out;
            }
            Args args;
            for (size_t i = 1; i < n.kids.size(); ++i) args.push_back(plain(kid(i)));
            const Json::Value in = kid(0);
            return filters().at(n.name)(mainValue(in), args, problems);
        }
        case ExprNode::Binary:
            break;
    }
    const std::string& op = n.name;
    if (op == "and") return truthy(kid(0)) && truthy(kid(1));
    if (op == "or") return truthy(kid(0)) || truthy(kid(1));
    if (op == "??") {
        const Json::Value a = kid(0);
        return plain(a).isNull() ? kid(1) : a;
    }
    const Json::Value a = kid(0), b = kid(1);
    if (op == "==") return looseEqual(a, b);
    if (op == "!=") return !looseEqual(a, b);
    if (op == "in") {
        const Json::Value in = plain(b), x = plain(a);
        if (in.isString()) return in.asString().find(toText(x)) != std::string::npos;
        if (in.isObject()) return in.isMember(toText(x));
        for (const auto& e : in)
            if (looseEqual(e, x)) return true;
        return false;
    }
    if (op == "<" || op == ">" || op == "<=" || op == ">=") {
        if (plain(a).isNull() || plain(b).isNull()) return false;
        const int c = compare(a, b);
        return op == "<" ? c < 0 : op == ">" ? c > 0 : op == "<=" ? c <= 0 : c >= 0;
    }
    double x = 0, y = 0;
    const bool numbers = asNumber(a, x) && asNumber(b, y);
    if (!numbers) {
        if (op == "+") return toText(plain(a)) + toText(plain(b));
        if (problems) problems->push_back("`" + op + "` needs two numbers");
        return Json::Value();
    }
    double r = 0;
    if (op == "+") r = x + y;
    else if (op == "-") r = x - y;
    else if (op == "*") r = x * y;
    else if (y == 0) {
        if (problems) problems->push_back("division by zero");
        return Json::Value();
    } else r = op == "/" ? x / y : std::fmod(x, y);
    return std::floor(r) == r && std::fabs(r) < 9e15 ? Json::Value((Json::Int64)r) : Json::Value(r);
}

Json::Value Expr::eval(const Lookup& names, Problems* problems) const {
    return root_ ? run(*root_, names, problems) : Json::Value();
}

}  // namespace leviathan::workflows
