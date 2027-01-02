// The ask card (keys, layout, queue) and the chat cards of the other builtins.
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <string>
#include <thread>

#include "inkcell/surface.hpp"
#include "src/ui/bridge/agent_bridge.hpp"
#include "src/ui/chat/artifact_browser.hpp"
#include "src/ui/chat/card_menu.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/model/card_actions.hpp"
#include "src/ui/model/tool_cards.hpp"

using namespace leviathan;
using namespace leviathan::ui;
using inkcell::KeyCode;
using inkcell::KeyEvent;

namespace {
int failures = 0, passed = 0;
void check(bool ok, const std::string& name) {
    ok ? ++passed : ++failures;
    if (!ok) std::cout << "  FAIL: " << name << "\n";
}
Json::Value json(const std::string& s) {
    Json::Value v;
    if (!tryParseJsonBody(s, v)) std::cout << "  bad test json: " << s << "\n";
    return v;
}
KeyEvent key(KeyCode c) {
    KeyEvent e;
    e.code = c;
    return e;
}
KeyEvent ch(char c) {
    KeyEvent e;
    e.code = KeyCode::Character;
    e.ch = static_cast<char32_t>(c);
    return e;
}
chat::AskKey type(chat::DialogState& st, const std::string& s) {
    auto r = chat::AskKey::Ignored;
    for (char c : s) r = chat::handleAskCardKey(st, ch(c));
    return r;
}
chat::AskKey press(chat::DialogState& st, KeyCode c) { return chat::handleAskCardKey(st, key(c)); }
std::string draw(const chat::DialogState& st, int w, int h) {
    inkcell::Surface s({w, h});
    chat::drawAskCard(s, {0, 0, w, h}, st, 65000);
    std::string out;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) out += s.at({x, y}).glyph;
        out += "\n";
    }
    return out;
}
bool has(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }

void testKeys() {
    auto text = chat::parseDialogState(json(R"({"title":"T","cards":[{"id":"q","type":"text","title":"What?"}]})"));
    type(text, "fix jwt kid 1/2");
    check(press(text, KeyCode::Enter) == chat::AskKey::Completed &&
              text.results["q"].asString() == "fix jwt kid 1/2",
          "text: j, k, digits and / are typed, not navigation");

    auto pick = chat::parseDialogState(json(
        R"({"cards":[{"id":"c","type":"choice","title":"C","options":[{"label":"A","value":"a"},{"label":"B","value":"b","disabled":true},{"label":"D","value":"d"}]}]})"));
    press(pick, KeyCode::ArrowDown);
    check(press(pick, KeyCode::Enter) == chat::AskKey::Completed && pick.results["c"].asString() == "d",
          "choice: arrows skip a disabled option, the answer is its value");

    auto other = chat::parseDialogState(json(R"({"cards":[{"id":"c","type":"choice","title":"C","options":["a","b"]}]})"));
    press(other, KeyCode::ArrowDown);
    press(other, KeyCode::ArrowDown);
    type(other, "jk2");
    press(other, KeyCode::Enter);
    check(other.results["c"].asString() == "jk2", "choice: the last row takes a typed answer");

    std::string many = R"({"cards":[{"id":"c","type":"choice","title":"C","options":[)";
    for (int i = 0; i < 40; ++i) many += (i ? ",\"" : "\"") + std::string("opt-") + std::to_string(i) + "\"";
    auto filter = chat::parseDialogState(json(many + "]}]}"));
    type(filter, "/37");
    press(filter, KeyCode::Enter);
    check(filter.results["c"].asString() == "opt-37", "choice: / filters a long list");

    auto multi = chat::parseDialogState(json(
        R"({"cards":[{"id":"m","type":"multi_choice","title":"M","options":["a","b","c"],"minSelect":1,"maxSelect":2}]})"));
    check(press(multi, KeyCode::Enter) == chat::AskKey::Handled && has(multi.error, "at least 1"),
          "multi_choice: Enter below the minimum explains");
    type(multi, " j j ");
    check(multi.draft().checked.size() == 2 && has(multi.error, "2"), "multi_choice: the maximum holds");

    auto rank = chat::parseDialogState(json(R"({"cards":[{"id":"r","type":"ranker","title":"R","options":["a","b","c"]}]})"));
    type(rank, "J");
    press(rank, KeyCode::Enter);
    check(rank.results["r"][0].asString() == "b" && rank.results["r"][1].asString() == "a",
          "ranker: J carries the option down");

    auto num = chat::parseDialogState(json(
        R"({"cards":[{"id":"n","type":"number","title":"N","numberMin":1,"numberMax":9000,"defaultValue":"8080"}]})"));
    type(num, "99");
    check(num.draft().text.value == "99", "number: typing replaces the default");
    num.draft().text.value.clear();
    press(num, KeyCode::ArrowUp);
    check(num.draft().text.value == "8081", "number: arrows step from the default");
    num.draft().text.value.clear();
    press(num, KeyCode::Enter);
    check(tools::askText(num.results["n"]) == "8080", "number: Enter takes the default");

    auto two = chat::parseDialogState(json(
        R"({"cards":[{"id":"a","type":"text","title":"A"},{"id":"b","type":"confirm","title":"B"}]})"));
    type(two, "one");
    press(two, KeyCode::Enter);
    check(press(two, KeyCode::BackTab) == chat::AskKey::Handled && two.current()->id == "a" &&
              two.draft().text.value == "one",
          "Shift-Tab goes back with the answer kept");
    press(two, KeyCode::Enter);
    check(press(two, KeyCode::Escape) == chat::AskKey::Handled && two.confirmCancel,
          "Esc asks once when answers would be lost");
    check(press(two, KeyCode::Escape) == chat::AskKey::Cancelled, "a second Esc cancels");
}

void testLayout() {
    const char* q =
        R"({"title":"Deploy","message":"The build is green. The build is green. The build is green. The build is green. The build is green. The build is green. The build is green. LAST","cards":[{"id":"c","type":"choice","title":"Where to?","options":["o1","o2","o3","o4","o5","o6","o7","o8","o9","o10","o11","o12","o13","o14","o15","o16","o17","o18","o19","o20"]}]})";
    for (auto size : {std::pair<int, int>{120, 30}, {76, 16}, {44, 30}, {30, 8}}) {
        auto st = chat::parseDialogState(json(q));
        const std::string at = std::to_string(size.first) + "x" + std::to_string(size.second);
        const int h = chat::askCardHeight(st, size.first, size.second);
        check(h > 0 && h <= size.second, "height fits " + at);
        check(has(draw(st, size.first, h), "o1"), "first option shows at " + at);
        for (int i = 0; i < 19; ++i) press(st, KeyCode::ArrowDown);
        check(has(draw(st, size.first, h), "o20"), "the list follows the cursor at " + at);
    }
    auto sec = chat::parseDialogState(json(R"({"cards":[{"id":"s","type":"secret","title":"Token"}]})"));
    type(sec, "hunter2");
    check(!has(draw(sec, 80, 16), "hunter2"), "a secret is never drawn");
}

void testContract() {
    std::vector<tools::AskCard> cards;
    std::string err;
    check(!tools::parseAskCards(tools::normalizeAskParams(json(
              R"({"cards":[{"id":"c","type":"choice","title":"C"}]})")), cards, err) && !err.empty(),
          "a choice without options is refused with a reason");
    check(tools::parseAskCards(tools::normalizeAskParams(json(
              R"({"questions":[{"id":"a","question":"Why?"}]})")), cards, err) &&
              cards.size() == 1 && cards[0].title == "Why?",
          "questions / question work as cards / title");
    check(tools::askTranscript(cards, Json::Value(Json::objectValue)).empty(),
          "nothing answered, nothing listed");
    cards.clear();
    tools::parseAskCards(tools::normalizeAskParams(json(
        R"({"cards":[{"id":"u","type":"text","title":"User"},{"id":"p","type":"secret","title":"Pass"},{"id":"k","type":"confirm","title":"Go?","yesLabel":"Ship"}]})")),
        cards, err);
    Json::Value r;
    r["u"] = "ada";
    r["p"] = "hunter2";
    r["k"] = true;
    const std::string model = tools::askOutput(cards, r), shown = tools::askTranscript(cards, r);
    check(has(model, "hunter2") && has(model, "k: true"), "the model gets what was typed");
    check(!has(shown, "hunter2") && has(shown, "Go?  →  Ship"), "the chat shows labels and hides secrets");
    check(tools::askTranscriptFromOutput(cards, model) == shown,
          "a session restored from history shows the same card");
}

void testQueue() {
    AgentBridge bridge;
    auto ask = [&](const char* id) {
        return bridge.requestAsk(json(std::string(R"({"cards":[{"id":")") + id + R"(","type":"text","title":"Q"}]})"));
    };
    auto pending = [&] {
        for (int i = 0; i < 500; ++i) {
            for (const auto& e : bridge.drain())
                if (e.kind == UiEventKind::AskDialog) return chat::parseDialogState(e.json);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return chat::DialogState{};
    };
    auto a = std::async(std::launch::async, [&] { return ask("a"); });
    auto first = pending();
    auto b = std::async(std::launch::async, [&] { return ask("b"); });
    Json::Value r;
    r[first.current()->id] = "1";
    bridge.completeAsk(r, first.ask);
    auto second = pending();
    check(a.get()["results"]["a"].asString() == "1" && second.current() && second.current()->id == "b",
          "a second question waits for the first");
    bridge.completeAsk(r, first.ask);  // late answer to the first card
    check(b.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout,
          "an answer to an old card doesn't land on the next one");
    bridge.cancelAllAsks();
    check(b.get()["cancelled"].asBool(), "stopping the run cancels what is waiting");
}

void testToolCards() {
    auto body = [](const char* name, const char* args) { return toolCardBody(name, json(args)); };
    check(body("exec", R"({"command":"make -j4","cwd":"src","timeout":60})") ==
              "$ make -j4\nin src  ·  stops after 60 s", "exec card");
    check(body("fs_read", R"({"path":"a.c","offset":10,"limit":5})") == "a.c  ·  lines 10 to 14", "fs_read card");
    check(body("fs_write", R"({"path":"a","op":"replace_text","old_text":"x\ny","new_text":"z"})") ==
              "a  ·  replace 2 lines with 1 line", "fs_write card");
    check(body("grep", R"({"pattern":"foo","paht":"src"})") == "foo  ·  in .\npaht: src",
          "an argument the tool doesn't know stays visible");
    check(body("my_tool", R"({"x":1})").empty(), "other tools keep their own rendering");

    const std::string full = R"({"command":"echo \"caf\u00e9\" | wc -c","cwd":"/tmp/x","timeout":30})";
    bool parses = true;
    for (size_t n = 1; n < full.size(); ++n) {
        Json::Value v;
        if (!tryParseJsonBody(closePartialJson(full.substr(0, n)), v) || !v.isObject()) {
            parses = false;
            std::cout << "  at " << n << ": " << full.substr(0, n) << "\n";
        }
    }
    check(parses, "a streaming body is readable at every byte");

    std::string log;
    for (int i = 1; i <= 50; ++i) log += std::to_string(i) + "\n";
    const std::string failed = clipMiddle(log, 10, 0), ok = clipMiddle(log, 10, 4);
    check(has(failed, "41 earlier lines") && has(failed, "\n50"), "a failed command keeps its end");
    check(ok.rfind("1\n2\n3\n4\n… 41 more lines", 0) == 0 && has(ok, "\n50"), "a long output keeps both ends");

    check(chat::wrapWordsLossless("a    b", 20) == std::vector<std::string>{"a    b"} &&
              chat::wrapWordsLossless("          deep", 20) == std::vector<std::string>{"          deep"},
          "wrapping keeps columns and indentation");
    const auto w = chat::wrapWordsLossless("one  two three", 8);
    check(w.size() == 2 && w[0] == "one  two" && w[1] == "three", "a break drops only its own blanks");
}
// ── what a card does ─────────────────────────────────────────────────

TimelineRow row(TimelineKind k, const std::string& tool, const std::string& id, const std::string& body, bool ok = true) {
    TimelineRow r;
    r.kind = k;
    r.actionType = "tool";
    r.actionName = tool;
    r.actionId = id;
    r.body = body;
    r.ok = ok;
    return r;
}
cards::Card card(const std::string& tool, const std::string& args, const std::string& result, bool ok = true) {
    std::deque<TimelineRow> rows{row(TimelineKind::Action, tool, "1", args),
                                 row(TimelineKind::Result, tool, "1", "3ms · 9B" + std::string(ok ? "" : " · exit 1") + "\n" + result, ok)};
    return cards::cardAt(rows, &rows[1]);
}
std::string offers(const cards::Card& c) {
    std::string out;
    for (const auto& a : cards::actionsFor(c)) out += (out.empty() ? "" : " ") + a.id;
    return out;
}

void testActions() {
    namespace fs = std::filesystem;
    const fs::path was = fs::current_path(), dir = fs::temp_directory_path() / ("lev-cards-" + std::to_string(::getpid()));
    fs::create_directories(dir / "src");
    fs::current_path(dir);
    std::ofstream("src/a.cpp") << "one\ntwo\nthree\n";

    auto c = card("fs_read", R"({"path":"src/a.cpp","offset":2,"limit":2})", "2 | two\n3 | three");
    check(cards::defaultFor(c, {}) == "file" && cards::placeOf(c).text() == "src/a.cpp:2-3", "a read opens the file at its lines");
    c = card("fs_read", R"({"file_path":"src/a.cpp"})", "1 | one");
    check(cards::placeOf(c).text() == "src/a.cpp", "a read by another name is the same read");
    c = card("fs_read", R"({"path":"gone.cpp"})", "path not found", false);
    check(cards::defaultFor(c, {}) == "text" && !has(offers(c), "file"), "a failed read shows why");
    c = card("fs_write", R"({"path":"src/a.cpp","old_text":"two","new_text":"2"})", "1 line changed\n2 - two\n2 + 2");
    check(cards::defaultFor(c, {}) == "diff" && cards::placeOf(c).from == 2, "an edit opens its diff");
    c = card("apply_patch", "*** Begin Patch\n*** Update File: src/a.cpp\n-two\n+2\n*** End Patch", "ok");
    check(cards::defaultFor(c, {}) == "diff" && cards::placeOf(c).path == "src/a.cpp", "a patch opens its diff");

    c = card("exec", R"({"command":"make","cwd":"src"})", "boom", false);
    check(cards::defaultFor(c, {}) == "menu" && offers(c) == "edit rerun output args", "a failed command asks what to do");
    check(cards::commandOf(c) == "cd 'src' && make", "running it again keeps its folder");
    c = card("exec", R"({"argv":["printf","it's","a b"]})", "x");
    check(cards::commandOf(c) == "printf 'it'\\''s' 'a b'", "argv is quoted for the shell");
    check(cards::defaultFor(c, {}) == "output" && cards::defaultFor(c, {{"command", "rerun"}}) == "rerun",
          "Settings changes what Enter does");
    check(cards::defaultFor(c, {{"command", "page"}}) == "output", "a choice the card can't do falls back");

    std::deque<TimelineRow> turns{row(TimelineKind::Action, "exec", "1", R"({"command":"old"})"),
                                  row(TimelineKind::Result, "exec", "1", "old out"),
                                  row(TimelineKind::Action, "exec", "1", R"({"command":"new"})")};
    check(!cards::cardAt(turns, &turns[2]).result && cards::cardAt(turns, &turns[0]).result,
          "a card never takes the result of another turn's call");

    cards::Lines any;
    auto at = [&](const std::string& tool, std::vector<std::string> lines, size_t i) {
        any.tool = tool;
        return cards::targetOf(lines, i, any).place.text();
    };
    check(at("grep", {"src/a.cpp:2: two"}, 0) == "src/a.cpp:2", "a match leads to its line");
    check(at("", {"src/a.cpp:3:1: error: no"}, 0) == "src/a.cpp:3", "a compiler error leads to its line");
    check(at("tree", {"├── src", "│   └── a.cpp (14 B)"}, 1) == "src/a.cpp", "a tree line leads to its file");
    check(at("squeezer", {"src/a.cpp  cpp", "  2: int two()"}, 1) == "src/a.cpp:2", "a signature leads to its line");
    check(at("grep", {"gone.cpp:2: two", "12:30 lunch"}, 0).empty() && at("", {"12:30 lunch"}, 0).empty(),
          "text that names no file leads nowhere");

    for (const auto& t : cards::types())
        for (const auto& id : t.choices)
            check(cards::choiceLabel(id) != id, std::string("Settings has a name for ") + t.id + " " + id);

    // The menu: letters, Enter, Esc.
    chat::CardMenuState m;
    chat::openCardMenu(m, card("exec", R"({"command":"make"})", "boom", false), "edit");
    check(m.open && chat::handleCardMenuKey(m, ch('r')) == "rerun" && !m.open, "a letter picks from the menu");
    chat::openCardMenu(m, card("exec", R"({"command":"make"})", "boom", false), "edit");
    chat::handleCardMenuKey(m, ch('j'));
    check(chat::handleCardMenuKey(m, key(KeyCode::Enter)) == "rerun", "Enter takes the line under the cursor");
    chat::openCardMenu(m, card("exec", R"({"command":"make"})", "boom", false), "edit");
    check(chat::handleCardMenuKey(m, key(KeyCode::Escape)).empty() && !m.open, "Esc closes it and runs nothing");

    fs::current_path(was);
    fs::remove_all(dir);
}

void testAskMouse() {
    Json::Value p = json(R"({"cards":[{"id":"q","type":"choice","title":"Where?","options":["north","south"]}]})");
    auto st = chat::parseDialogState(p);
    inkcell::Surface s({80, 20});
    chat::drawAskCard(s, {0, 0, 80, 20}, st, 65000);
    int y = -1;
    for (int r = 0; r < 20; ++r) {
        std::string line;
        for (int x = 0; x < 80; ++x) line += s.at({x, r}).glyph;
        if (has(line, "south")) y = r;
    }
    KeyEvent e;
    e.code = KeyCode::Mouse;
    e.mouse_x = 6;
    e.mouse_y = y;
    e.mouse_button = inkcell::MouseButton::Left;
    e.mouse_press = true;
    check(chat::handleAskCardMouse(st, e) == chat::AskKey::Handled, "a click moves to an option");
    check(chat::handleAskCardMouse(st, e) == chat::AskKey::Completed, "a click on the picked option answers");
}
}  // namespace

int main() {
    testKeys();
    testLayout();
    testContract();
    testQueue();
    testToolCards();
    testActions();
    testAskMouse();
    std::cout << "tool cards: " << passed << "/" << (passed + failures) << " passed\n";
    return failures ? 1 : 0;
}
