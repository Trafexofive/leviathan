// =============================================================================
// ask_tool built-in tool test
// =============================================================================
#include <json/json.h>

#include <chrono>
#include <iostream>
#include <sstream>
#include <unistd.h>

#include "../tools/ask_protocol.hpp"
#include "../tools/registry.hpp"

int main() {
    std::cout << "=== ask_tool built-in tool test ===\n";
    int passed = 0, failed = 0;
    auto check = [&](bool c, const std::string& n) {
        if (c) {
            passed++;
            std::cout << "  PASS: " << n << "\n";
        } else {
            failed++;
            std::cout << "  FAIL: " << n << "\n";
        }
    };

    leviathan::tools::registerDefaults();

    auto& reg = leviathan::tools::ToolRegistry::instance();
    auto fn = reg.get("ask_tool");
    check(fn != nullptr, "ask_tool registered in ToolRegistry");

    // Test: card chain with text input (simulate via stdin)
    Json::Value params;
    params["cards"] = Json::Value(Json::arrayValue);
    Json::Value card;
    card["id"] = "q1";
    card["type"] = "text";
    card["title"] = "Test question";
    card["message"] = "What is your answer?";
    params["cards"].append(card);

    // Write mock stdin
    std::istringstream mockInput("test-answer\n");
    std::streambuf* origCin = std::cin.rdbuf(mockInput.rdbuf());

    std::string output = fn(params);

    std::cin.rdbuf(origCin);

    Json::Value result;
    Json::CharReaderBuilder r;
    std::string errs;
    std::istringstream ss(output);
    check(Json::parseFromStream(r, ss, &result, &errs), "ask_tool returns valid JSON");
    check(result["success"].asBool(), "ask_tool succeeds");
    check(result["results"].isObject(), "ask_tool has results object");
    check(result["results"]["q1"].asString() == "test-answer", "ask_tool captures user input");
    check(result.isMember("cancelled") && !result["cancelled"].asBool(), "cancelled=false");
    check(result.isMember("answered") && result["answered"].isArray(), "answered[] present");

    Json::Value legacy;
    legacy["question"] = "pick one";
    Json::Value opts(Json::arrayValue);
    opts.append("a");
    opts.append("b");
    legacy["options"] = opts;
    legacy["default"] = "a";
    legacy["timeout"] = 7;
    auto n = leviathan::tools::normalizeAskParams(legacy);
    check(n["title"].asString() == "pick one", "legacy question → title");
    check(n["cards"][0]["type"].asString() == "choice", "legacy options → choice card");
    check(n["cards"][0]["id"].asString() == "response", "legacy card id=response");
    check(n["cards"][0]["defaultValue"].asString() == "a", "legacy default → defaultValue");
    check(n["timeout_sec"].asInt() == 7, "legacy timeout → timeout_sec");
    check(n["timeout_sec"].isNumeric(), "normalize fills timeout_sec numeric");
    Json::Value bare = leviathan::tools::normalizeAskParams(Json::Value(Json::objectValue));
    check(bare["timeout_sec"].asInt() == 120, "timeout_sec defaults to 120");
    check(bare["title"].asString() == "Agent asks", "title defaults to Agent asks");
    Json::Value zero = leviathan::tools::normalizeAskParams(Json::Value(Json::objectValue));
    zero["timeout_sec"] = 0;
    check(leviathan::tools::normalizeAskParams(zero)["timeout_sec"].asInt() == 120,
          "timeout_sec <= 0 normalizes to 120");

    Json::Value res = Json::Value(Json::objectValue);
    res["x"] = "y";
    auto ok = leviathan::tools::askResult(true, false, false, res);
    check(ok["success"].asBool() && !ok["cancelled"].asBool() && !ok["timed_out"].asBool() &&
              ok["count"].asInt() == 1 && ok["answered"][0].asString() == "x" &&
              !ok.isMember("error"),
          "askResult ok shape: success/cancelled/timed_out/results/answered/count");
    auto cancelled = leviathan::tools::askResult(true, true, false, res);
    check(!cancelled["success"].asBool() && cancelled["cancelled"].asBool() &&
              !cancelled["timed_out"].asBool(),
          "askResult cancel wins over success and timed_out=false");
    auto timedOut = leviathan::tools::askResult(true, true, true, Json::Value(Json::objectValue),
                                               "timed out");
    check(!timedOut["success"].asBool() && !timedOut["cancelled"].asBool() &&
              timedOut["timed_out"].asBool() && timedOut["count"].asInt() == 0 &&
              timedOut["error"].asString() == "timed out",
          "askResult timeout shape: success=false, cancelled=false, timed_out=true, error");
    // TTY stdin fallback timeout: fd 0 is an open pipe with no data; timeout_sec=1
    // must return canonical timed_out in ~1s instead of blocking on getline.
    {
        int fds[2] = {-1, -1};
        if (::pipe(fds) == 0) {
            const int saved = ::dup(STDIN_FILENO);
            ::dup2(fds[0], STDIN_FILENO);
            std::cin.clear();
            Json::Value tp;
            tp["title"] = "Timeout test";
            tp["timeout_sec"] = 1;
            Json::Value tc(Json::arrayValue);
            Json::Value c;
            c["id"] = "q";
            c["type"] = "text";
            c["title"] = "Answer?";
            tc.append(c);
            tp["cards"] = tc;
            auto t0 = std::chrono::steady_clock::now();
            std::string tout = fn(tp);
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
            Json::Value tr;
            std::istringstream ts(tout);
            Json::CharReaderBuilder tbr;
            std::string terr;
            const bool parsed = Json::parseFromStream(tbr, ts, &tr, &terr);
            ::dup2(saved, STDIN_FILENO);
            ::close(saved);
            ::close(fds[0]);
            ::close(fds[1]);
            check(parsed && tr["timed_out"].asBool() && !tr["success"].asBool() &&
                      !tr["cancelled"].asBool() && tr["count"].asInt() == 0 &&
                      tr.isMember("error"),
                  "stdin fallback respects timeout_sec and returns timed_out shape");
            check(ms >= 800 && ms < 4000, "stdin timeout returned near deadline");
            std::cin.clear();
        }
    }
    auto fail = leviathan::tools::askFailure("boom");
    check(fail.isMember("timed_out") && !fail["timed_out"].asBool() &&
              !fail["success"].asBool() && fail["error"].asString() == "boom",
          "askFailure emits canonical full shape");

    std::cout << "\n  " << passed << "/" << (passed + failed) << " passed\n";
    return failed == 0 ? 0 : 1;
}
