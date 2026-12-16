// Markdown span backend tests (step 32 of CHAT_UI_IMPROVEMENT_PLAN).
// Legacy: heuristic kinds preserved. Md4c: GFM parse → kinds/flags.
// Plain: raw lines, no flags.

#include <cstdio>
#include <iostream>
#include <string>

#include "src/ui/chat/markdown_spans.hpp"

using namespace cortex::mk3::ui::chat;

static int passed = 0, failed = 0;
#define TEST(name) do { std::cout << "  " << name << "... "; } while (0)
#define PASS() do { passed++; std::cout << "PASS\n"; } while (0)
#define FAIL(msg) do { failed++; std::cout << "FAIL: " << msg << "\n"; return; } while (0)
#define CHECK(cond, msg) do { if (!(cond)) FAIL(msg); } while (0)

static bool anyFlag(const std::vector<MdLine>& lines, uint8_t flag) {
    for (const auto& l : lines)
        for (const auto& s : l.spans)
            if (s.flags & flag) return true;
    return false;
}
static bool anyKind(const std::vector<MdLine>& lines, uint8_t kind) {
    for (const auto& l : lines)
        if (l.kind == kind) return true;
    return false;
}
static std::string joinText(const std::vector<MdLine>& lines) {
    std::string out;
    for (auto& l : lines) {
        if (!out.empty()) out += '\n';
        out += l.text;
    }
    return out;
}

static const char* kSample =
    "# Title here\n"
    "\n"
    "Some **bold** and *italic* and `code` text with a [link](https://example.com).\n"
    "\n"
    "- first item\n"
    "- second item\n"
    "\n"
    "```cpp\n"
    "int main() { return 0; }\n"
    "```\n"
    "\n"
    "| Name | Val |\n"
    "|---|---|\n"
    "| a | 1 |\n"
    "| b | 2 |\n"
    "\n"
    "> quoted line\n";

void test_legacy() {
    TEST("legacy heuristic kinds");
    auto lines = parseMarkdown(kSample, MarkdownBackend::Legacy);
    CHECK(anyKind(lines, 1), "heading kind 1");
    CHECK(anyKind(lines, 2), "fence kind 2");
    CHECK(anyKind(lines, 3), "bullet kind 3");
    CHECK(anyKind(lines, 4), "quote kind 4");
    CHECK(!anyFlag(lines, MdBold), "legacy carries no inline flags");
    PASS();
}

void test_md4c() {
    TEST("md4c spans and kinds");
    auto lines = parseMarkdown(kSample, MarkdownBackend::Md4c);
    CHECK(anyKind(lines, 1), "heading kind 1");
    CHECK(anyKind(lines, 2), "code kind 2");
    CHECK(anyKind(lines, 3), "bullet kind 3");
    CHECK(anyFlag(lines, MdBold), "strong flag");
    CHECK(anyFlag(lines, MdItalic), "emph flag");
    CHECK(anyFlag(lines, MdCode), "inline code flag");
    CHECK(anyFlag(lines, MdLink), "link flag");
    std::string text = joinText(lines);
    CHECK(text.find("Name | Val") != std::string::npos, "table row joined");
    CHECK(text.find("int main()") != std::string::npos, "code body present");
    CHECK(text.find("# Title here") != std::string::npos, "heading text kept");
    PASS();
}

void test_plain() {
    TEST("plain backend is raw lines");
    auto lines = parseMarkdown(kSample, MarkdownBackend::Plain);
    CHECK(lines.size() >= 10, "line count preserved");
    CHECK(!anyFlag(lines, MdBold), "no flags");
    CHECK(lines.front().text == "# Title here", "raw first line");
    PASS();
}

void test_cache_consistency() {
    TEST("cache returns same parse twice");
    const auto& a = parseMarkdownCached(kSample, MarkdownBackend::Md4c);
    const auto& b = parseMarkdownCached(kSample, MarkdownBackend::Md4c);
    CHECK(a.size() == b.size() && joinText(a) == joinText(b), "cached parse stable");
    PASS();
}

int main() {
    test_legacy();
    test_md4c();
    test_plain();
    test_cache_consistency();
    std::cout << "\n  " << passed << " passed, " << failed << " failed\n";
    return failed > 0 ? 1 : 0;
}
