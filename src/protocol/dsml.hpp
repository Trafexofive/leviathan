#pragma once
// =============================================================================
// DSML normalizer — DeepSeek's native tool-call template, leaked as text.
//
// Observed live (deepseek-v4.1-flash via opencode-go), see
// tests/fixtures/model-output/deepseek-v4.1-flash/dsml-leak-iter-*.txt:
//
//   <｜DSML｜ calls>
//   <｜DSML｜ invoke name="action type="tool" name="fs_read" id="x" path="a"/>
//   <｜DSML｜ invoke name="action type="tool" name="list" id="y">{"path":"d"}</｜DSML｜ parameter>
//   <｜DSML｜ parameter name="path" string="true">v</｜DSML｜ parameter>
//   </｜DSML｜ invoke>
//   </｜DSML｜ calls>
//
// The model's intent is a batch of canonical <action>s. This header rewrites
// each DSML tag into the canonical tag it clearly means, one tag at a time, so
// the stream parser never sees DSML. `｜` is U+FF5C (EF BD 9C); ASCII `|` is
// accepted too. Pure functions: the caller decides *when* a tag may be
// rewritten (never inside a <response>/<thought>, never inside a code span).
// =============================================================================

#include <cctype>
#include <string>

namespace leviathan::protocol::dsml {

struct State {
    bool invokeOpen = false;  // a canonical <action> opened by DSML is unclosed
    bool paramOpen = false;   // a <parameter> opened by DSML is unclosed
    void reset() { invokeOpen = paramOpen = false; }
    bool active() const { return invokeOpen || paramOpen; }
};

enum class Scan {
    NotDsml,  // `<` does not start a DSML tag
    Partial,  // could still become one, or the tag is not complete yet
    Tag       // `len` bytes at the start of the input rewrite to `out`
};

struct Result {
    Scan kind = Scan::NotDsml;
    size_t len = 0;
    std::string out;
};

namespace detail {

inline const char* const kMarkers[] = {"<\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c",
                                       "</\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c",
                                       "<|DSML|", "</|DSML|"};

inline bool isNameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

// '>' ending the tag that starts at `from`. A quote only opens a value when it
// follows '=' (same rule as the main scanner) so a stray '"' cannot swallow
// the stream, while '>' inside values (`2>/dev/null`) does not end the tag.
inline size_t tagEnd(const std::string& s, size_t from) {
    bool inQuote = false;
    for (size_t k = from; k < s.size(); ++k) {
        const char c = s[k];
        if (inQuote) {
            if (c == '"') inQuote = false;
        } else if (c == '"') {
            size_t q = k;
            while (q > from && (s[q - 1] == ' ' || s[q - 1] == '\t')) --q;
            if (q > from && s[q - 1] == '=') inQuote = true;
        } else if (c == '>') {
            return k;
        }
    }
    return std::string::npos;
}

inline std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// Value of attr `key="..."` inside `attrs`, or empty.
inline std::string attrValue(const std::string& attrs, const std::string& key) {
    size_t p = 0;
    while ((p = attrs.find(key, p)) != std::string::npos) {
        const bool boundary = p == 0 || !isNameChar(attrs[p - 1]);
        size_t q = p + key.size();
        while (q < attrs.size() && attrs[q] == ' ') ++q;
        if (boundary && q < attrs.size() && attrs[q] == '=') {
            ++q;
            while (q < attrs.size() && attrs[q] == ' ') ++q;
            if (q < attrs.size() && attrs[q] == '"') {
                size_t e = attrs.find('"', q + 1);
                if (e != std::string::npos) return attrs.substr(q + 1, e - q - 1);
            }
        }
        p += key.size();
    }
    return {};
}

}  // namespace detail

// `raw` starts at a '<'. Rewrites at most one DSML tag.
inline Result consume(const std::string& raw, State& st) {
    using namespace detail;
    Result r;
    size_t markerLen = 0;
    bool isClose = false;
    for (const char* m : kMarkers) {
        const std::string mk = m;
        if (raw.size() < mk.size()) {
            if (mk.compare(0, raw.size(), raw) == 0) {
                r.kind = Scan::Partial;  // strict prefix of a marker
                return r;
            }
        } else if (raw.compare(0, mk.size(), mk) == 0) {
            markerLen = mk.size();
            isClose = mk[1] == '/';
            break;
        }
    }
    if (markerLen == 0) return r;  // NotDsml

    size_t p = markerLen;
    while (p < raw.size() && (raw[p] == ' ' || raw[p] == '\t')) ++p;
    size_t nameStart = p;
    while (p < raw.size() && isNameChar(raw[p])) ++p;
    if (p >= raw.size()) {
        r.kind = Scan::Partial;  // name may still be growing
        return r;
    }
    const std::string name = raw.substr(nameStart, p - nameStart);
    if (name.empty()) return r;  // `<｜DSML｜>` — not a tag we know

    const bool isInvoke = name == "invoke";
    const bool isParam = name == "parameter";
    const bool isWrapper = name == "calls" || name == "function_calls" || name == "tool_calls";
    if (!isInvoke && !isParam && !isWrapper) return r;

    // Invoke headers may carry the broken `name="action type="tool" ...`;
    // everything before the real attrs is rewritten before the quote-aware
    // end scan so the bogus quote pair cannot confuse it.
    size_t attrStart = p;
    std::string prefixOut;
    if (isInvoke && !isClose) {
        size_t q = attrStart;
        while (q < raw.size() && (raw[q] == ' ' || raw[q] == '\t')) ++q;
        if (raw.compare(q, 6, "name=\"") == 0) {
            q += 6;
            // Bug form: value runs into the action attrs: name="action type="tool"...
            if (raw.compare(q, 6, "action") == 0 && q + 6 < raw.size() &&
                (raw[q + 6] == ' ' || raw[q + 6] == '\t' || raw[q + 6] == '\n')) {
                prefixOut = "<action ";
                attrStart = q + 7;
            } else {
                size_t e = raw.find('"', q);
                if (e == std::string::npos) {
                    r.kind = Scan::Partial;
                    return r;
                }
                const std::string val = raw.substr(q, e - q);
                if (val == "action") {
                    prefixOut = "<action";
                } else {
                    prefixOut = "<action type=\"tool\" name=\"" + val + "\"";
                }
                attrStart = e + 1;
            }
        } else {
            prefixOut = "<action";
        }
    }

    const size_t gt = tagEnd(raw, attrStart);
    if (gt == std::string::npos) {
        r.kind = Scan::Partial;
        return r;
    }
    std::string attrs = raw.substr(attrStart, gt - attrStart);
    const std::string tattrs = trim(attrs);
    const bool selfClosing = !tattrs.empty() && tattrs.back() == '/';
    r.kind = Scan::Tag;
    r.len = gt + 1;

    auto closeOpen = [&](std::string& out) {
        if (st.paramOpen) out += "</parameter>";
        if (st.invokeOpen) out += "</action>";
        st.reset();
    };

    if (isWrapper) {
        closeOpen(r.out);
        return r;
    }
    if (isInvoke) {
        if (isClose) {
            closeOpen(r.out);
            return r;
        }
        closeOpen(r.out);  // previous invoke never closed
        r.out += prefixOut + attrs + ">";
        st.invokeOpen = !selfClosing;
        return r;
    }
    // parameter
    if (isClose) {
        if (st.paramOpen) {
            r.out += "</parameter>";
            st.paramOpen = false;
        } else if (st.invokeOpen) {
            // `{json}</｜DSML｜ parameter>`: the model closed the body with the
            // wrong tag; the invoke it belongs to ends here.
            r.out += "</action>";
            st.invokeOpen = false;
        }
        return r;
    }
    const std::string key = attrValue(attrs, "name");
    if (!st.invokeOpen) {
        // Parameters whose invoke header was lost: the group is still one action.
        r.out += "<action type=\"tool\">";
        st.invokeOpen = true;
    }
    if (st.paramOpen) r.out += "</parameter>";
    r.out += "<parameter name=\"" + key + "\">";
    st.paramOpen = true;
    if (selfClosing) {
        r.out += "</parameter>";
        st.paramOpen = false;
    }
    return r;
}

}  // namespace leviathan::protocol::dsml
