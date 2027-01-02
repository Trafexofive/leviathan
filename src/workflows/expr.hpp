#pragma once
// Expressions: what stands in `${ }`, in `when:`, `if:` and `until:`.
//
//   tests.ok and review.verdict != hold
//   read.*.findings|flat|where:severity,blocker|len
//   input.tag ?? 'none'        cond ? a : b        n * 2
//
// Evaluation never throws: a name that is not there is null, and a filter
// that does not fit its value says so in `problems`.
#include <json/json.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace leviathan::workflows {

struct ExprNode;

// Finds a name's value. Returns false when the name is not known.
using Lookup = std::function<bool(const std::string& name, Json::Value& out)>;

// What an expression reads: a name and the path after it.
struct Ref {
    std::string name;
    std::string path;  // "a.*.b", empty for the whole value
    bool needed = true;  // false on the left of `??`
};

class Expr {
   public:
    // Parsed once and kept. `error()` is empty when it parsed.
    static std::shared_ptr<const Expr> compile(const std::string& text);

    const std::string& error() const { return error_; }
    // The raw result: step records stay records.
    Json::Value eval(const Lookup& names, std::vector<std::string>* problems = nullptr) const;
    const std::vector<Ref>& refs() const { return refs_; }
    // Bare words on the right of a comparison. They are text: `env == staging`.
    const std::vector<std::string>& words() const { return words_; }
    bool usesFilter(const std::string& name) const;

   private:
    friend struct ExprParser;
    std::shared_ptr<const ExprNode> root_;
    std::vector<Ref> refs_;
    std::vector<std::string> words_;
    std::vector<std::string> filters_;
    std::string error_;
};

std::vector<std::string> filterNames();

// 'text' for a POSIX shell. Plain words stay bare. A list becomes its items.
std::string shellQuote(const Json::Value& v);
std::string shellQuoteText(const std::string& s);

}  // namespace leviathan::workflows
