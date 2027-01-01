// Answers in the chat: markdown becomes weight and colour at paint time.
#include <cstdio>
#include <string>

#include "src/ui/chat/reply_ink.hpp"

using namespace leviathan::ui;

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s... %s\n", what, ok ? "PASS" : "FAIL");
    failures += ok ? 0 : 1;
}
static std::string row(const inkcell::Surface& s, int y = 0) {
    std::string out;
    for (int x = 0; x < s.size().w; ++x)
        if (!s.cell({x, y}).continuation) out += s.cell({x, y}).glyph;
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
static std::string paint(const std::string& line, chat::ReplyState st = {}) {
    inkcell::Surface s({60, 1});
    chat::paintReplyLine(s, 0, 0, 60, line, st);
    return row(s);
}

int main() {
    const std::string table = "before\n| a | long name |\n|---|:--:|\n| **bb** | c |\nafter | pipe";
    check(chat::alignTables(table) ==
              "before\na\u00a0 │ long name\n───┼──────────\n**bb** │ c\nafter | pipe",
          "tables pad into columns and count shown width, not markers");
    const std::string fenced = "```\n| a | b |\n|---|---|\n```";
    check(chat::alignTables(fenced) == fenced, "tables inside a fence are left alone");
    const std::string prose = "a | b\nc | d";
    check(chat::alignTables(prose) == prose, "pipes in prose are not a table");
    check(chat::alignTables("x\n\n") == "x\n\n", "text without tables is returned as is");

    check(paint("## What happens") == "What happens", "headings lose their hashes");
    check(paint("    1. `f()` sleeps **1000 ms**") == "    1. f() sleeps 1000 ms", "emphasis markers are not drawn");
    check(paint("- one") == "• one", "bullets");
    check(paint("#hashtag") == "#hashtag", "a hash without a space is text");
    check(paint("2 * 3 = 6") == "2 * 3 = 6", "a lone star is text");

    inkcell::Surface s({40, 2});
    chat::ReplyState st;
    chat::paintReplyLine(s, 0, 0, 40, "a **bold", st);
    chat::paintReplyLine(s, 0, 1, 40, "still** not", st);
    check(s.cell({0, 1}).style.bold && !s.cell({7, 1}).style.bold, "bold carries over a wrapped row and ends");
    std::printf("%s\n", failures ? "reply ink: failures" : "all passed");
    return failures ? 1 : 0;
}
