#pragma once
// Text with `${ }` in it, and how a value is written into the place it lands.
//
// A script's text is code, so a value has to be escaped for where it stands:
// outside quotes, inside them, in a here-document, in arithmetic. The writers
// below follow the script's quoting up to each reference, the way a template
// engine does for HTML, so `rm -- ${file}` and `echo "${file}"` are both safe.
#include <json/json.h>

#include <memory>
#include <string>
#include <vector>

#include "expr.hpp"

namespace leviathan::workflows {

enum class Lang { Text, Shell, Python, Node };
Lang langOf(const std::string& shell);

class Template {
   public:
    struct Part {
        std::string text;                  // literal text, when expr is null
        std::shared_ptr<const Expr> expr;
        std::string source;                // what stood between the braces
    };

    static std::shared_ptr<const Template> compile(const std::string& text);

    // Errors of the expressions in it, one each.
    const std::vector<std::string>& errors() const { return errors_; }
    const std::vector<Part>& parts() const { return parts_; }
    std::vector<Ref> refs() const;
    bool constant() const;
    // The whole text is one `${ }`.
    bool single() const { return parts_.size() == 1 && parts_[0].expr; }

    std::string text(const Lookup& names, std::vector<std::string>* problems = nullptr) const;
    // Typed: a single reference keeps its value's type.
    Json::Value value(const Lookup& names, std::vector<std::string>* problems = nullptr) const;
    // As code. `${NAME}` that no name answers to is the script's own and stays.
    // A value that cannot be written safely where it stands sets `error`.
    std::string code(Lang lang, const Lookup& names, std::string& error,
                     std::vector<std::string>* problems = nullptr) const;

   private:
    std::vector<Part> parts_;
    std::vector<std::string> errors_;
};

// The text between `${` and its `}` looks like the shell's: `${HOME}`, `${x:-y}`,
// `${#list[@]}`, `${1}`.
bool shellOwned(const std::string& inside);

// Every string in a JSON value, resolved.
Json::Value resolve(const Json::Value& v, const Lookup& names, std::vector<std::string>* problems = nullptr);
void eachText(const Json::Value& v, const std::function<void(const std::string&)>& fn);

}  // namespace leviathan::workflows
