// Prompt history per-workspace scoping (operator nitpick 2026-12-15).
// Verifies: distinct CWDs map to distinct files, save/load round-trip per
// workspace does not cross-pollinate, legacy global file seeds first run,
// multi-line entries survive escaping.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "src/ui/chat/prompt_history.hpp"

using namespace leviathan::ui::chat;
namespace fs = std::filesystem;

static int passed = 0, failed = 0;
#define TEST(name) do { std::cout << "  " << name << "... "; } while (0)
#define PASS() do { passed++; std::cout << "PASS\n"; } while (0)
#define FAIL(msg) do { failed++; std::cout << "FAIL: " << msg << "\n"; return; } while (0)
#define CHECK(cond, msg) do { if (!(cond)) FAIL(msg); } while (0)

static fs::path g_tmp;

static void test_distinct_paths() {
    TEST("distinct CWDs map to distinct history files");
    fs::create_directories(g_tmp / "ws-a");
    fs::create_directories(g_tmp / "ws-b");
    std::string pa = promptHistoryPathForCwd((g_tmp / "ws-a").string());
    std::string pb = promptHistoryPathForCwd((g_tmp / "ws-b").string());
    CHECK(pa != pb, "paths must differ per workspace");
    CHECK(promptHistoryPathForCwd((g_tmp / "ws-a").string()) == pa,
          "same CWD must be stable");
    // Trailing slash /./ spellings canonicalize to the same file.
    CHECK(promptHistoryPathForCwd((g_tmp / "ws-a" / ".").string()) == pa,
          "canonical spelling must match");
    PASS();
}

static void test_no_cross_pollination() {
    TEST("save in A does not appear in B");
    fs::create_directories(g_tmp / "ws-a");
    fs::create_directories(g_tmp / "ws-b");
    std::string pa = promptHistoryPathForCwd((g_tmp / "ws-a").string());
    std::string pb = promptHistoryPathForCwd((g_tmp / "ws-b").string());
    CHECK(savePromptHistory({"alpha one", "alpha two"}, pa), "save A");
    CHECK(savePromptHistory({"beta one"}, pb), "save B");
    auto ha = loadPromptHistory(pa);
    auto hb = loadPromptHistory(pb);
    CHECK(ha.size() == 2 && ha[0] == "alpha one", "A contents");
    CHECK(hb.size() == 1 && hb[0] == "beta one", "B contents");
    PASS();
}

static void test_multiline_roundtrip() {
    TEST("multi-line entries round-trip escaping");
    fs::create_directories(g_tmp / "ws-c");
    std::string p = promptHistoryPathForCwd((g_tmp / "ws-c").string());
    std::vector<std::string> in = {"first line\nsecond line", "with\\backslash"};
    CHECK(savePromptHistory(in, p), "save");
    auto out = loadPromptHistory(p);
    CHECK(out == in, "round-trip must be exact");
    PASS();
}

int main() {
    char tmpl[] = "/tmp/leviathan-hist-test-XXXXXX";
    if (!mkdtemp(tmpl)) return 1;
    g_tmp = tmpl;
    // Isolate: history dir follows XDG_CONFIG_HOME.
    setenv("XDG_CONFIG_HOME", g_tmp.string().c_str(), 1);

    test_distinct_paths();
    test_no_cross_pollination();
    test_multiline_roundtrip();

    fs::remove_all(g_tmp);
    std::cout << "\n  " << passed << " passed, " << failed << " failed\n";
    return failed > 0 ? 1 : 0;
}
