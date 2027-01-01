// =============================================================================
// agent-lib-LEVIATHAN — Parser Unit Tests
// Tests the XML streaming parser with hand-crafted token sequences.
// =============================================================================

#include "src/protocol/parser.hpp"
#include "src/protocol/tool_hint.hpp"

#include <cassert>
#include <fstream>
#include <sstream>
#include <iostream>
#include <string>
#include <vector>

using namespace leviathan::protocol;

// ── Test harness ──────────────────────────────────────────────────────
struct TestHarness {
    std::vector<TokenEvent> events;
    std::vector<ParsedAction> actions;
    std::map<std::string, Json::Value> results;
    bool responseFinal = false;
    std::string responseText;

    void onEvent(const TokenEvent& ev) {
        events.push_back(ev);
        if (ev.type == TokenEvent::RESPONSE) {
            responseText += ev.content;
            if (ev.metadata.count("is_final") && ev.metadata.at("is_final") == "true")
                responseFinal = true;
        }
    }

    Json::Value executeAction(const ParsedAction& action) {
        actions.push_back(action);
        Json::Value r;
        r["success"] = true;
        r["id"] = action.id;
        r["name"] = action.name;
        r["result"] = "ok";
        return r;
    }
};

static int passed = 0, failed = 0;

#define TEST(name)                           \
    do {                                     \
        std::cout << "  " << name << "... "; \
    } while (0)
#define PASS()                 \
    do {                       \
        passed++;              \
        std::cout << "PASS\n"; \
    } while (0)
#define FAIL(msg)                             \
    do {                                      \
        failed++;                             \
        std::cout << "FAIL: " << msg << "\n"; \
    } while (0)
#define CHECK(cond, msg) \
    do {                 \
        if (!(cond)) {   \
            FAIL(msg);   \
            return;      \
        }                \
    } while (0)

// ═══════════════════════════════════════════════════════════════════════
// Test 1: Simple text passthrough (no tags)
// ═══════════════════════════════════════════════════════════════════════
void test_simple_text() {
    TEST("simple text passthrough");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("Hello", false);
    parser.feed(" world", false);
    parser.feed("!", true);

    CHECK(h.events.size() >= 1, "expected at least 1 TEXT event");
    CHECK(h.events[0].type == TokenEvent::TEXT, "first event should be TEXT");
    CHECK(h.events[0].content.find("Hello") != std::string::npos, "should contain Hello");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 2: Full response tag — one token
// ═══════════════════════════════════════════════════════════════════════
void test_response_single_token() {
    TEST("full response tag in one token");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<response final=\"true\">Hello, world!</response>", true);

    CHECK(!h.responseText.empty(), "expected response text");
    CHECK(h.responseFinal, "expected final=true");
    CHECK(h.responseText == "Hello, world!", "expected exact response text");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 3: Response tag — token-by-token (streaming)
// ═══════════════════════════════════════════════════════════════════════
void test_response_streaming() {
    TEST("response tag token-by-token");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    // Simulate DeepSeek streaming: one token at a time
    parser.feed("<", false);
    parser.feed("response", false);
    parser.feed(" final", false);
    parser.feed("=\"true", false);
    parser.feed("\"", false);
    parser.feed(">", false);
    parser.feed("Hello", false);
    parser.feed(",", false);
    parser.feed(" world", false);
    parser.feed("!", false);
    parser.feed("</response", false);
    parser.feed(">", true);

    CHECK(!h.responseText.empty(), "expected response text");
    CHECK(h.responseFinal, "expected final=true");
    CHECK(h.responseText == "Hello, world!", "expected exact response text");
    PASS();
}

void test_response_literal_protocol_tags() {
    TEST("response can contain literal protocol tag examples");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<response final=\"true\">", false);
    parser.feed("Use `<response>`, `<action type=\"tool\">`, and `<thought>` examples.", false);
    parser.feed(" Final answers look like `<response final=\"true\">ok</response>`.", false);
    parser.feed(" Do not emit `<result>` yourself.", false);
    parser.feed("</response>", true);

    CHECK(h.responseFinal, "expected final=true despite literal tags");
    CHECK(h.actions.empty(), "literal <action> example must not dispatch");
    CHECK(h.responseText.find("`<response>`") != std::string::npos,
          "should preserve literal response tag");
    CHECK(h.responseText.find("`<action type=\"tool\">`") != std::string::npos,
          "should preserve literal action tag");
    CHECK(h.responseText.find("`<response final=\"true\">ok</response>`") != std::string::npos,
          "should preserve literal closing response tag");
    CHECK(h.responseText.find("`<result>`") != std::string::npos,
          "should preserve literal result tag");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 4: Action tag — one token
// ═══════════════════════════════════════════════════════════════════════
void test_action_single_token() {
    TEST("full action tag in one token");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"s1\" mode=\"sync\">"
        "{\"path\":\".\"}"
        "</action>",
        true);

    // Should have: ACTION_START event + ACTION_RESULT event
    bool hasStart = false, hasResult = false;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::ACTION_START)
            hasStart = true;
        if (ev.type == TokenEvent::ACTION_RESULT)
            hasResult = true;
    }
    CHECK(hasStart, "expected ACTION_START event");
    CHECK(hasResult, "expected ACTION_RESULT event");

    auto result = parser.getResult("s1");
    CHECK(result.isMember("success") && result["success"].asBool(), "expected success result");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 5: Action tag — token-by-token (streaming)
// ═══════════════════════════════════════════════════════════════════════
void test_action_streaming() {
    TEST("action tag token-by-token");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    // Token by token — worst case streaming
    parser.feed("<", false);
    parser.feed("action", false);
    parser.feed(" ", false);
    parser.feed("type=\"tool\"", false);
    parser.feed(" ", false);
    parser.feed("name=\"exec\"", false);
    parser.feed(" ", false);
    parser.feed("id=\"s1\"", false);
    parser.feed(" ", false);
    parser.feed("mode=\"sync\"", false);
    parser.feed(">", false);
    parser.feed("{\"command\":\"ls\"}", false);
    parser.feed("</action", false);
    parser.feed(">", true);

    bool hasStart = false, hasResult = false;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::ACTION_START)
            hasStart = true;
        if (ev.type == TokenEvent::ACTION_RESULT)
            hasResult = true;
    }
    CHECK(hasStart, "expected ACTION_START event");
    CHECK(hasResult, "expected ACTION_RESULT event");

    auto result = parser.getResult("s1");
    CHECK(result.isMember("success") && result["success"].asBool(), "expected success result");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 6: Action + Response in sequence
// ═══════════════════════════════════════════════════════════════════════
void test_action_then_response() {
    TEST("action then response");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"s1\" mode=\"sync\">{\"path\":\".\"}</action>",
        false);
    parser.feed("<response final=\"true\">Files listed.</response>", true);

    bool hasResult = false;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::ACTION_RESULT)
            hasResult = true;
    }
    CHECK(hasResult, "expected ACTION_RESULT");
    CHECK(h.responseFinal, "expected final response");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 7: Thought tag (should be internal, not in response)
// ═══════════════════════════════════════════════════════════════════════
void test_thought_tag() {
    TEST("thought tag is internal");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<thought>Let me think about this.</thought>", false);
    parser.feed("<response final=\"true\">Here is the answer.</response>", true);

    bool hasThought = false;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::THOUGHT)
            hasThought = true;
    }
    CHECK(hasThought, "expected THOUGHT event");
    CHECK(h.responseText == "Here is the answer.", "response should not include thought");
    PASS();
}

void test_thinking_tag_alias() {
    // <thinking> must fuse to the same THOUGHT stream as <thought>/<think> so
    // the harness context is uniform regardless of which alias the model
    // emits — real test-time-compute thinking and harness-time thinking
    // (model emitting <thinking>...</thinking> organically) look identical
    // downstream.
    TEST("<thinking> tag aliases to thought and closes on </thinking>");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<thinking>reasoning across the thinking tag</thinking>", true);
    bool hasThought = false;
    std::string thoughtText;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::THOUGHT && !ev.metadata.count("end")) {
            hasThought = true;
            thoughtText = ev.content;
        }
    }
    CHECK(hasThought, "<thinking> must emit a THOUGHT event (fused stream)");
    CHECK(thoughtText == "reasoning across the thinking tag",
          "<thinking> body routes to THOUGHT content");
    PASS();
}

void test_thought_streams_accumulate_live() {
    // Real test-time-compute thinking arrives as a stream of partial tokens
    // (the provider sends '\x01'-prefixed chunks) and harness-time thinking
    // arrives as <thought> chunks. Both must accumulate into the same single
    // thought row in the chat so the operator SEES the reasoning being typed
    // — not a wall of text at the end. This test feeds the thought body
    // token-by-token and asserts the parser emits a single accumulated
    // THOUGHT event with the full body (the agent loop back-appends to the
    // last THOUGHT ProtocolEvent, so even if multiple THOUGHT events fire the
    // timeline shows one growing row).
    TEST("thought stream accumulates progressively across tokens");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<thought>part ", false);
    parser.feed("one ", false);
    parser.feed("part two</thought>", true);
    int thoughtCount = 0;
    std::string body;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::THOUGHT) {
            ++thoughtCount;
            body += ev.content;
        }
    }
    CHECK(thoughtCount >= 1, "thought stream emits at least one THOUGHT event");
    CHECK(body == "part one part two",
          "thought body accumulates across streamed chunks");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 8: Variable resolution — ${id}
// ═══════════════════════════════════════════════════════════════════════
void test_variable_resolution() {
    TEST("variable resolution ${id} / ${id.field} dispatch-time");
    std::string step2Cmd;
    std::string step3Cmd;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        if (a.id == "step2" && a.params.isMember("command"))
            step2Cmd = a.params["command"].asString();
        if (a.id == "step3" && a.params.isMember("command"))
            step3Cmd = a.params["command"].asString();
        Json::Value r;
        r["success"] = true;
        r["id"] = a.id;
        r["name"] = a.name;
        r["result"] = "ok";
        r["output"] = "hello-from-" + a.id;
        return r;
    });

    parser.feed(
        "<action type=\"tool\" name=\"exec\" id=\"step1\" mode=\"sync\">"
        "{\"command\":\"echo hello\"}</action>",
        false);

    // Field path
    parser.feed(
        "<action type=\"tool\" name=\"exec\" id=\"step2\" mode=\"sync\" depends_on=\"step1\">"
        "{\"command\":\"${step1.result}\"}</action>",
        false);

    // ${id} shorthand → output (CANON §6)
    parser.feed(
        "<action type=\"tool\" name=\"exec\" id=\"step3\" mode=\"sync\" depends_on=\"step1\">"
        "{\"command\":\"${step1}\"}</action>",
        true);

    CHECK(parser.getResult("step1").isObject(), "step1 should have result");
    CHECK(parser.getResult("step2").isObject(), "step2 should have result");
    CHECK(step2Cmd == "ok", (std::string("step2 cmd expected 'ok', got '") + step2Cmd + "'").c_str());
    CHECK(step3Cmd == "hello-from-step1",
          (std::string("${id} shorthand expected output, got '") + step3Cmd + "'").c_str());
    PASS();
}

void test_clear_results_keeps_used_ids() {
    TEST("clearResults keeps usedActionIds across iterations");
    int execCount = 0;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        (void)a;
        execCount++;
        Json::Value r;
        r["success"] = true;
        r["output"] = "x";
        return r;
    });
    bool sawDupReplayError = false;
    parser.onEvent([&](const TokenEvent& ev) {
        if (ev.type == TokenEvent::ERROR &&
            ev.metadata.count("reason") &&
            ev.metadata.at("reason") == "duplicate_action_id_replay")
            sawDupReplayError = true;
    });

    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"same\" mode=\"sync\">{\"path\":\".\"}</action>",
        true);
    CHECK(execCount == 1, "first action should execute");

    parser.clearResults();  // end of iteration — must NOT free the id

    // Duplicate id of a SUCCESSFULLY-completed action now idempotently replays
    // the retained result (fixes the non-recovering stall: a model that
    // re-emits an id sees its prior result instead of a deadlocking error).
    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"same\" mode=\"sync\">{\"path\":\"/tmp\"}</action>",
        true);
    CHECK(execCount == 1, "duplicate id after clearResults must not re-execute");
    CHECK(!sawDupReplayError, "duplicate id replay is not emitted as an ERROR event");
    Json::Value dup = parser.getResult("same");
    CHECK(dup.isObject() && dup.get("success", false).asBool(),
          "replayed duplicate returns the prior successful result");
    PASS();
}

void test_duplicate_id_no_retained_rejects() {
    TEST("duplicate id without retained success is rejected, not re-executed");
    int execCount = 0;
    std::string lastId;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        execCount++;
        lastId = a.id;
        Json::Value r;
        r["protocol_error"] = true;
        r["success"] = false;
        return r;
    });
    bool sawReject = false;
    parser.onEvent([&](const TokenEvent& ev) {
        if (ev.type == TokenEvent::ERROR &&
            ev.metadata.count("reason") &&
            ev.metadata.at("reason") == "duplicate_action_id_rejected")
            sawReject = true;
    });
    // First completion is a protocol_error (not replayable). A reused id must
    // NOT be remapped and re-executed — side effects must not run twice.
    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"a\" mode=\"sync\">"
        "{\"path\":\".\"}</action>", true);
    parser.clearResults();
    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"a\" mode=\"sync\">"
        "{\"path\":\".\"}</action>", true);
    CHECK(sawReject, "duplicate id without retained success emits rejection ERROR");
    CHECK(execCount == 1, "rejected duplicate id does not re-execute");
    CHECK(lastId == "a", "original action id remains untouched");
    Json::Value dup = parser.getResult("a");
    CHECK(dup.isObject() && dup.get("protocol_error", false).asBool(),
          "rejected duplicate result carries protocol_error");
    PASS();
}

void test_hollow_object_then_full_body() {
    TEST("hollow {} then full body: empty rejected, full executes");
    int execCount = 0;
    std::string lastBody;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        execCount++;
        // JSON bodies land in params; content may be empty after parse.
        if (a.params.isMember("path") && a.params["path"].isString())
            lastBody = a.params["path"].asString();
        else
            lastBody = a.content;
        Json::Value r;
        r["success"] = true;
        r["output"] = "ok";
        return r;
    });
    int emptyErrs = 0;
    parser.onEvent([&](const TokenEvent& ev) {
        if (ev.type == TokenEvent::ERROR && ev.metadata.count("reason") &&
            ev.metadata.at("reason") == "empty_action_body")
            ++emptyErrs;
    });
    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"t1\" mode=\"sync\">{}</action>"
        "<action type=\"tool\" name=\"list\" id=\"t1\" mode=\"sync\">"
        "{\"path\":\".\"}</action>",
        true);
    CHECK(emptyErrs >= 1, "hollow {} emits empty_action_body");
    CHECK(execCount == 1, "only full body reaches executor");
    CHECK(lastBody == "." || lastBody.find(".") != std::string::npos,
          "executor saw full body path");
    PASS();
}

void test_body_without_path_is_not_hollow() {
    TEST("a grep body with a pattern and no path runs");
    int ran = 0;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        ran += a.params["pattern"].asString() == "TODO";
        Json::Value r;
        r["success"] = true;
        return r;
    });
    parser.feed("<action type=\"tool\" name=\"grep\" id=\"g\">{\"pattern\": \"TODO\"}</action>", true);
    CHECK(ran == 1, "grep was rejected as empty");
    PASS();
}

void test_invalid_json_body_fail_closed() {
    TEST("invalid JSON body fail-closed");
    int execCount = 0;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        (void)a;
        execCount++;
        Json::Value r;
        r["success"] = true;
        return r;
    });
    bool sawJsonError = false;
    parser.onEvent([&](const TokenEvent& ev) {
        if (ev.type == TokenEvent::ERROR &&
            ev.metadata.count("reason") &&
            ev.metadata.at("reason") == "invalid_json_body")
            sawJsonError = true;
    });

    parser.feed(
        "<action type=\"tool\" name=\"exec\" id=\"bad1\" mode=\"sync\">"
        "{\"command\": \"echo hi\""
        "</action>",
        true);

    CHECK(execCount == 0, "invalid JSON must not execute tool");
    CHECK(sawJsonError, "expected invalid_json_body error");
    Json::Value r = parser.getResult("bad1");
    CHECK(r.isObject() && r.get("protocol_error", false).asBool(),
          "expected protocol_error result");
    PASS();
}

void test_depends_on_async_rejected() {
    TEST("depends_on + async → protocol_error");
    int execCount = 0;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        (void)a;
        execCount++;
        Json::Value r;
        r["success"] = true;
        r["output"] = "ok";
        return r;
    });
    bool sawModeError = false;
    parser.onEvent([&](const TokenEvent& ev) {
        if (ev.type == TokenEvent::ERROR &&
            ev.metadata.count("reason") &&
            ev.metadata.at("reason") == "depends_on_mode")
            sawModeError = true;
    });

    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"p1\" mode=\"sync\">{\"path\":\".\"}</action>"
        "<action type=\"tool\" name=\"list\" id=\"c1\" mode=\"async\" depends_on=\"p1\">"
        "{\"path\":\"/tmp\"}</action>",
        true);
    parser.waitForActions();

    CHECK(execCount == 1, "only producer should execute");
    CHECK(sawModeError, "expected depends_on_mode error");
    Json::Value c1 = parser.getResult("c1");
    CHECK(c1.isObject() && c1.get("protocol_error", false).asBool(),
          "expected protocol_error on consumer");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test 9: Text between tags should be emitted as TEXT events
// ═══════════════════════════════════════════════════════════════════════
void test_text_between_tags() {
    TEST("text between tags");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("Before ", false);
    parser.feed(
        "<action type=\"tool\" name=\"list\" id=\"s1\" mode=\"sync\">{\"path\":\".\"}</action>",
        false);
    parser.feed(" between ", false);
    parser.feed("<response final=\"true\">After</response>", true);

    bool hasText = false, hasResponse = false;
    for (auto& ev : h.events) {
        if (ev.type == TokenEvent::TEXT) {
            if (ev.content.find("Before") != std::string::npos)
                hasText = true;
        }
        if (ev.type == TokenEvent::RESPONSE)
            hasResponse = true;
    }
    CHECK(hasText, "expected TEXT events between tags");
    CHECK(hasResponse, "expected RESPONSE event");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// PP01 — nested-tag depth: action body contains </action> as a quoted
// string (e.g. agent emitting an example snippet). Current parser does
// plain substring search for </action>, truncating the JSON at the inner
// closer. Expected: outer action's content is the FULL JSON, and the
// dispatched action's parameter survives intact.
// ═══════════════════════════════════════════════════════════════════════
void test_PP01_nested_action_substring() {
    TEST("PP01 nested </action> in JSON body");
    TestHarness h;
    std::string snippetCaptured;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        if (a.params.isMember("snippet"))
            snippetCaptured = a.params["snippet"].asString();
        Json::Value r;
        r["success"] = true;
        r["id"] = a.id;
        return r;
    });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed(
        "<action type=\"tool\" name=\"echo\" id=\"e1\" mode=\"sync\">"
        "{\"snippet\": \"<action></action>\"}"
        "</action>",
        true);

    CHECK(!snippetCaptured.empty(), "snippet should be parsed from JSON body");
    CHECK(
        snippetCaptured == "<action></action>",
        (std::string("snippet truncated by inner closer: got '") + snippetCaptured + "'").c_str());
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// PP02 — closingTagStart math correctness across response + action paths.
// Pin the boundary: content should end exactly before `</tag>`, no extra
// byte, no missing byte.
// ═══════════════════════════════════════════════════════════════════════
void test_PP02_closing_tag_boundary() {
    TEST("PP02 closing-tag boundary exact");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<response final=\"true\">EXACT_CONTENT_NO_EXTRA</response>", true);

    CHECK(h.responseText == "EXACT_CONTENT_NO_EXTRA",
          (std::string("response truncated/extended: '") + h.responseText + "'").c_str());
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// PP03 — injectResult must not self-deadlock. Run with a timeout watchdog.
// ═══════════════════════════════════════════════════════════════════════
#include <atomic>
#include <chrono>
#include <future>
#include <thread>
void test_PP03_injectResult_no_deadlock() {
    TEST("PP03 injectResult does not deadlock");
    // Heap-allocate parser so we can leak it cleanly if the worker deadlocks.
    auto parser = std::make_shared<Parser>([](const ParsedAction& a) -> Json::Value {
        Json::Value r;
        r["success"] = true;
        r["id"] = a.id;
        return r;
    });

    // Seed a pending action so dispatchPending() walks the queue.
    parser->feed(
        "<action type=\"tool\" name=\"x\" id=\"a1\" mode=\"sync\" depends_on=\"injected\">"
        "{}</action>",
        false);

    std::atomic<bool> done{false};
    std::thread worker([parser, &done] {
        Json::Value v;
        v["success"] = true;
        parser->injectResult("injected", v);
        done.store(true);
    });

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline && !done.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

    if (!done.load()) {
        worker.detach();  // leak; otherwise we'd block program exit
        FAIL("injectResult deadlocked (timed out after 2s)");
        return;
    }
    worker.join();
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// PP04 — async actions must not race on shared maps. Run many async
// actions; expect no crash and all results recorded.
// ═══════════════════════════════════════════════════════════════════════
void test_PP04_async_race_smoke() {
    TEST("PP04 async actions don't crash under load");
    std::atomic<int> count{0};
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        count++;
        Json::Value r;
        r["success"] = true;
        r["id"] = a.id;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return r;
    });

    for (int i = 0; i < 50; ++i) {
        std::string id = "a" + std::to_string(i);
        std::string xml =
            "<action type=\"tool\" name=\"x\" id=\"" + id + "\" mode=\"async\">{}</action>";
        parser.feed(xml, false);
    }
    parser.feed("", true);
    parser.waitForActions(std::chrono::seconds(10));

    CHECK(count.load() == 50,
          (std::string("expected 50 executions, got ") + std::to_string(count.load())).c_str());
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// PP05 — unresolved ${id.path} refs must be preserved, not collapsed to empty.
// Runtime-level expansion may resolve script-tool output fields later.
// ═══════════════════════════════════════════════════════════════════════
void test_PP05_unresolved_refs_preserved() {
    TEST("PP05 unresolved refs preserved");
    std::string captured;
    Parser parser([&](const ParsedAction& a) -> Json::Value {
        if (a.params.isMember("sources"))
            captured = a.params["sources"].asString();
        Json::Value r;
        r["success"] = true;
        r["id"] = a.id;
        return r;
    });

    parser.feed(
        "<action type=\"tool\" name=\"eval\" id=\"e1\" mode=\"sync\">"
        "{\"sources\":\"${s1.hits}\"}"
        "</action>",
        true);

    CHECK(captured == "${s1.hits}",
          (std::string("unresolved ref was not preserved: '") + captured + "'").c_str());
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// PP06 — action attrs become params and text body is preserved.
// ═══════════════════════════════════════════════════════════════════════
void test_PP06_action_attrs_and_text_body() {
    TEST("PP06 action attrs + text body preserved");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed(
        "<action type=\"tool\" name=\"simple_fs_write\" id=\"w1\" path=\"tmp_2.py\" "
        "append=\"false\" offset=\"1\" mode=\"sync\">hello world</action>",
        true);

    CHECK(!h.actions.empty(), "expected captured action");
    const auto& a = h.actions.front();
    CHECK(a.name == "simple_fs_write", "expected simple_fs_write action");
    CHECK(a.id == "w1", "expected id w1");
    CHECK(a.params.isObject(), "expected attrs as params object");
    CHECK(a.params["path"].asString() == "tmp_2.py", "expected path attr in params");
    CHECK(a.params["append"].isBool() && !a.params["append"].asBool(),
          "expected bool attr coercion");
    CHECK(a.params["offset"].isInt() && a.params["offset"].asInt() == 1,
          "expected int attr coercion");
    CHECK(a.content == "hello world", "expected text body in content");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// Test: LLM-emitted result tags are ignored
// ═══════════════════════════════════════════════════════════════════════
void test_model_result_tags_ignored() {
    TEST("model-emitted result tags ignored");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<result id=\"fake\" status=\"ok\">{\"success\":true}</result>", false);
    parser.feed("<response final=\"true\">done</response>", true);

    CHECK(parser.getResult("fake").isNull(), "LLM-emitted <result> must not enter result map");
    CHECK(h.responseFinal, "expected final response");
    CHECK(h.responseText == "done", "expected response text");
    PASS();
}

// ═══════════════════════════════════════════════════════════════════════
// main
// ═══════════════════════════════════════════════════════════════════════

void test_provisional_action_on_open_tag() {
    // Opening <action ...> should emit ACTION_START before </action> arrives
    // so the UI can paint the card while the body streams.
    TEST("provisional ACTION_START on open tag before body closes");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });

    parser.feed("<action type=\"tool\" name=\"exec\" id=\"e1\">", false);
    bool sawProvisional = false;
    for (const auto& ev : h.events) {
        if (ev.type == TokenEvent::ACTION_START && ev.action && ev.action->id == "e1" &&
            ev.metadata.count("provisional") && ev.metadata.at("provisional") == "true")
            sawProvisional = true;
    }
    CHECK(sawProvisional, "expected provisional ACTION_START before body close");

    size_t n = h.events.size();
    parser.feed("{\"command\":\"true\"}</action>", true);
    bool sawFinal = false;
    for (size_t i = n; i < h.events.size(); ++i) {
        if (h.events[i].type == TokenEvent::ACTION_START && h.events[i].action &&
            h.events[i].action->id == "e1")
            sawFinal = true;
    }
    CHECK(sawFinal, "expected final ACTION_START after body close (same id)");
    CHECK(!h.actions.empty(), "executor runs once on full close, not provisional");
    PASS();
}

void test_no_actions_after_streamed_final() {
    TEST("streamed final response blocks following actions");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<response final=\"true\">done</response>"
                "<action type=\"tool\" name=\"exec\" id=\"after\">"
                "{\"command\":\"true\"}</action>", true);
    CHECK(h.responseFinal, "streamed final metadata observed");
    CHECK(h.actions.empty(), "no action executed after streamed final response");
    PASS();
}

void test_malformed_timeout_attr_no_throw() {
    TEST("malformed action timeout attr does not throw");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\" name=\"sleep\" id=\"t1\" timeout=\"abc\">"
                "{\"seconds\":1}</action>", true);
    CHECK(h.actions.size() == 1, "action still parsed/executed once");
    PASS();
}

void test_flush_truncated_response_and_action() {
    TEST("EOF flush preserves truncated response / reports unterminated action");
    {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        parser.feed("<response final=\"true\">partial body", true);
        CHECK(h.responseFinal, "truncated final response closes as final");
        CHECK(h.responseText == "partial body", "truncated body emitted as RESPONSE");
        CHECK(h.actions.empty(), "no action");
    }
    {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        parser.feed("<action type=\"tool\" name=\"exec\" id=\"trunc\">{\"comm", true);
        bool sawErr = false, sawTail = false;
        for (const auto& ev : h.events)
            if (ev.type == TokenEvent::ERROR &&
                ev.metadata.count("reason") && ev.metadata.at("reason") == "unterminated_action") {
                sawErr = true;
                if (ev.content.find("tail:") != std::string::npos &&
                    ev.metadata.count("tail") && !ev.metadata.at("tail").empty())
                    sawTail = true;
            }
        CHECK(sawErr, "unterminated action emits ERROR");
        CHECK(sawTail, "unterminated action error includes offending tail + hint");
        CHECK(h.actions.empty(), "truncated action not executed");
    }
    PASS();
}

void test_xml_parameter_tags() {
    TEST("<parameter name=...> XML params execute like JSON");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\" name=\"exec\" id=\"xp1\">"
                "<parameter name=\"command\">ls -la && git status --short</parameter>"
                "<parameter name=\"cwd\">/tmp</parameter>"
                "<parameter name=\"max_entries\">50</parameter>"
                "</action>", true);
    CHECK(h.actions.size() == 1, "parameter action executed");
    CHECK(h.actions[0].params["command"].asString() == "ls -la && git status --short",
          "command string preserved incl &&");
    CHECK(h.actions[0].params["cwd"].asString() == "/tmp", "cwd preserved");
    CHECK(h.actions[0].params["max_entries"].isInt() &&
              h.actions[0].params["max_entries"].asInt() == 50,
          "numeric scalar coerced");
    PASS();
}

void test_self_closing_action_attrs() {
    TEST("self-closing action with scalar attrs executes");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\" name=\"tree\" id=\"a1\" path=\".\" "
                "max_depth=\"3\" gitignore=\"true\"/>", true);
    CHECK(h.actions.size() == 1, "self-closing action executed");
    CHECK(h.actions[0].params["path"].asString() == ".", "path attr");
    CHECK(h.actions[0].params["max_depth"].isInt() &&
              h.actions[0].params["max_depth"].asInt() == 3, "int attr coerced");
    CHECK(h.actions[0].params["gitignore"].isBool() &&
              h.actions[0].params["gitignore"].asBool(), "bool attr coerced");
    PASS();
}

void test_self_closing_action_trailing_ws() {
    TEST("self-closing action tolerates whitespace before > ( / > )");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\" name=\"tree\" id=\"a2\" path=\".\" / >", true);
    CHECK(h.actions.size() == 1, "whitespace self-close executed");
    CHECK(h.actions[0].name == "tree" && h.actions[0].params["path"].asString() == ".",
          "attrs parsed despite whitespace before >");
    PASS();
}

void test_missing_action_name_is_lenient() {
    TEST("missing name/id auto-filled instead of protocol_error");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\"><command>echo hi</command></action>"
                "<action type=\"tool\"><path>/tmp/x</path></action>", true);
    CHECK(h.actions.size() == 2, "both actions executed exactly once");
    CHECK(h.actions[0].name == "exec", "missing name inferred exec from command");
    CHECK(!h.actions[0].id.empty(), "missing id auto-generated");
    CHECK(!h.actions[1].name.empty(), "missing name gets generated fallback");
    CHECK(h.actions[1].name.rfind("__auto_action_", 0) == 0,
          "fallback name is generated, not protocol error");
    bool protoErr = false;
    for (const auto& ev : h.events)
        if (ev.type == TokenEvent::ERROR &&
            ev.metadata.count("reason") && ev.metadata.at("reason") == "invalid_json_body")
            protoErr = true;
    CHECK(!protoErr, "missing name does not emit invalid_json_body protocol_error");
    PASS();
}

void test_stray_quote_after_lt_in_prose() {
    TEST("stray '\"' after '<' in prose does not stall the tag scan");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("note: a <b \"hi> ok\n"
                "<action type=\"tool\" name=\"exec\" id=\"sq1\" command=\"echo x\"/>", true);
    CHECK(h.actions.size() == 1, "action after prose with stray quote still executes");
    PASS();
}

void test_action_attr_gt_in_quoted_value() {
    TEST("quoted '>' in action attrs does not truncate the opening tag");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\" name=\"exec\" id=\"gt1\" "
                "command=\"ls 2>/dev/null | head\" timeout_ms=\"15000\"/>", true);
    CHECK(h.actions.size() == 1, "self-closing action with '>' in attr executed");
    CHECK(h.actions[0].params["command"].asString() == "ls 2>/dev/null | head",
          "command attr preserved verbatim");
    bool sawErr = false;
    for (const auto& ev : h.events)
        if (ev.type == TokenEvent::ERROR && ev.metadata.count("reason") &&
            ev.metadata.at("reason") == "unterminated_action")
            sawErr = true;
    CHECK(!sawErr, "no unterminated_action at EOF");
    PASS();
}


// Observed live (opencode-go / deepseek-v4.1-flash): the model opens a
// <thought>, plans, then writes its actions before closing the thought:
//   <thought>plan...\n<action .../>\n<action .../></thought>
// Everything parsed as thinking, 0 actions ran, and the turn was lost.
static const char* kUnclosedThought =
    "<thought>Plan: read two files.\n\n"
    "<action type=\"tool\" name=\"fs_read\" id=\"ut1\" path=\"a.cpp\"/>\n"
    "  <action type=\"tool\" name=\"fs_read\" id=\"ut2\">{\"path\":\"b.cpp\"}</action>\n"
    "</thought>";

void test_action_inside_unclosed_thought_executes() {
    TEST("line-start <action> inside an unclosed <thought> closes it and executes");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed(kUnclosedThought, true);
    CHECK(h.actions.size() == 2, "both actions executed");
    CHECK(h.actions.size() == 2 && h.actions[0].id == "ut1" && h.actions[1].id == "ut2",
          "in order, ids intact");
    std::string thought;
    for (const auto& ev : h.events)
        if (ev.type == TokenEvent::THOUGHT) thought += ev.content;
    CHECK(thought.find("Plan: read two files.") != std::string::npos, "plan kept as thought");
    CHECK(thought.find("fs_read") == std::string::npos, "action text not painted as thought");
    std::string resp;
    for (const auto& ev : h.events)
        if (ev.type == TokenEvent::RESPONSE) resp += ev.content;
    CHECK(resp.find("</thought>") == std::string::npos, "stray </thought> not shown to user");
    PASS();
}

void test_action_inside_unclosed_thought_streamed() {
    TEST("same repair holds when fed one byte at a time");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    std::string in = kUnclosedThought;
    for (char c : in) parser.feed(std::string(1, c), false);
    parser.feed("", true);
    CHECK(h.actions.size() == 2, "both actions executed under 1-byte streaming");
    PASS();
}

void test_action_mention_in_thought_not_executed() {
    TEST("mid-line <action mention inside a thought stays thought");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<thought>I could use `<action type=\"tool\" name=\"exec\" id=\"m1\" "
                "command=\"ls\"/>` but reading is enough.</thought>", true);
    CHECK(h.actions.empty(), "no action from a backticked mid-line mention");
    PASS();
}


// ── Fixture helpers (real raw model output, tests/fixtures/model-output) ──
static std::string readFixture(const std::string& name) {
    std::ifstream f("tests/fixtures/model-output/deepseek-v4.1-flash/" + name);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void feedWhole(Parser& p, const std::string& in) { p.feed(in, true); }
static void feedBytes(Parser& p, const std::string& in) {
    for (char c : in) p.feed(std::string(1, c), false);
    p.feed("", true);
}

// DeepSeek's native tool-call template leaked as text (dsml-leak-iter-*.txt).
void test_dsml_leak_json_body_fixture() {
    TEST("DSML leak, JSON bodies closed by </｜DSML｜ parameter> (iter-0012)");
    const std::string in = readFixture("dsml-leak-iter-0012.txt");
    CHECK(!in.empty(), "fixture present");
    for (int bytewise = 0; bytewise < 2; ++bytewise) {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        bytewise ? feedBytes(parser, in) : feedWhole(parser, in);
        CHECK(h.actions.size() == 4, "4 actions parsed");
        CHECK(h.actions[0].id == "ls_docs" && h.actions[0].name == "list", "first action canonical");
        CHECK(h.actions[0].params["path"].asString() == "docs", "JSON body kept");
        CHECK(h.actions[3].id == "wc_loop_files" && h.actions[3].name == "exec", "last action");
        CHECK(h.actions[3].params["timeout_ms"].asInt() == 15000, "int param kept");
        for (const auto& ev : h.events)
            CHECK(ev.type != TokenEvent::ERROR, "no protocol error");
    }
    PASS();
}

void test_dsml_leak_attr_form_and_orphan_params() {
    TEST("DSML leak, self-closing attr form + orphan parameter group (iter-0002)");
    const std::string in = readFixture("dsml-leak-iter-0002.txt");
    CHECK(!in.empty(), "fixture present");
    for (int bytewise = 0; bytewise < 2; ++bytewise) {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        bytewise ? feedBytes(parser, in) : feedWhole(parser, in);
        CHECK(h.actions.size() == 6, "5 invokes + 1 orphan parameter group");
        CHECK(h.actions[0].id == "parser_cpp_2" && h.actions[0].name == "fs_read", "first");
        CHECK(h.actions[0].params["offset"].asInt() == 400, "attr int kept");
        CHECK(h.actions[4].id == "grep_action_syntax_core", "orphan group takes id from its id parameter");
        CHECK(h.actions[4].params["pattern"].asString() == "action type=|action type=", "orphan pattern kept");
        CHECK(h.actions[4].params["path"].asString() == "src/core", "orphan params kept");
        CHECK(h.actions[5].id == "grep_action_syntax_prompts" && h.actions[5].name == "grep", "last");
    }
    PASS();
}

void test_dsml_parameter_children() {
    TEST("DSML <｜DSML｜ parameter> children inside an invoke");
    const std::string in =
        "<\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "function_calls>\n"
        "<\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "invoke name=\"fs_read\">\n"
        "<\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "parameter name=\"path\" string=\"true\">a.cpp</\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "parameter>\n"
        "<\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "parameter name=\"limit\" string=\"false\">20</\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "parameter>\n"
        "</\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "invoke>\n"
        "</\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "function_calls>";
    for (int bytewise = 0; bytewise < 2; ++bytewise) {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        bytewise ? feedBytes(parser, in) : feedWhole(parser, in);
        CHECK(h.actions.size() == 1, "one action");
        CHECK(h.actions[0].name == "fs_read" && h.actions[0].type == ActionType::TOOL, "tool name");
        CHECK(h.actions[0].params["path"].asString() == "a.cpp", "path");
        CHECK(h.actions[0].params["limit"].asInt() == 20, "limit coerced");
    }
    PASS();
}

void test_dsml_literal_mentions_untouched() {
    TEST("DSML syntax quoted in <response>, <thought> or a code span stays literal");
    const std::string tag = "<\xEF\xBD\x9c" "DSML" "\xEF\xBD\x9c" "invoke name=\"fs_read\"/>";
    const std::string in = "<thought>the model leaked " + tag + " once</thought>\n"
                           "Use `" + tag + "` as the example.\n"
                           "<response final=\"true\">It looks like " + tag + " here.</response>";
    for (int bytewise = 0; bytewise < 2; ++bytewise) {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        bytewise ? feedBytes(parser, in) : feedWhole(parser, in);
        CHECK(h.actions.empty(), "no action from quoted DSML");
        CHECK(h.responseText.find("invoke name=\"fs_read\"/>") != std::string::npos,
              "response keeps the quoted syntax");
    }
    PASS();
}

// Observed live (child-element-action.txt): a reasoning dump that mentions
// `<action>` in prose many times and ends with the two real actions. Prose
// mentions opened phantom actions that swallowed the real ones, so the turn
// ended with unterminated_action and 0 actions.
void test_prose_action_mentions_do_not_swallow_real_actions() {
    TEST("prose `<action>` mentions never open an action (child-element-action fixture)");
    const std::string in = readFixture("child-element-action.txt");
    CHECK(!in.empty(), "fixture present");
    for (int bytewise = 0; bytewise < 2; ++bytewise) {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        bytewise ? feedBytes(parser, in) : feedWhole(parser, in);
        CHECK(h.actions.size() == 2, "the two real trailing actions execute");
        CHECK(h.actions.size() == 2 && h.actions[0].id == "g_native_prov" &&
                  h.actions[1].id == "count_errs",
              "ids intact");
        for (const auto& ev : h.events)
            CHECK(ev.type != TokenEvent::ERROR, "no unterminated_action");
    }
    PASS();
}

// The form the task describes: <action> with no attributes, everything as
// child elements. name was only half-inferred, id was lost to __auto_N and
// type/name/id leaked into the tool params.
void test_child_element_action_envelope() {
    TEST("<action> with type/name/id/params as child elements");
    const char* forms[] = {
        "<action>\n<type>tool</type>\n<name>fs_read</name>\n<id>r1</id>\n"
        "<path>src/a.cpp</path>\n<limit>20</limit>\n</action>",
        "<action><type>tool</type><name>fs_read</name><id>r1</id>"
        "<params>{\"path\":\"src/a.cpp\",\"limit\":20}</params></action>",
        "<action><name>fs_read</name><id>r1</id>"
        "<parameter name=\"path\">src/a.cpp</parameter>"
        "<parameter name=\"limit\">20</parameter></action>",
    };
    for (const char* f : forms) {
        for (int bytewise = 0; bytewise < 2; ++bytewise) {
            TestHarness h;
            Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
            parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
            bytewise ? feedBytes(parser, f) : feedWhole(parser, f);
            CHECK(h.actions.size() == 1, "one action");
            CHECK(h.actions[0].id == "r1", "id taken from <id>");
            CHECK(h.actions[0].name == "fs_read", "name taken from <name>");
            CHECK(h.actions[0].params["path"].asString() == "src/a.cpp", "path param");
            CHECK(h.actions[0].params["limit"].asInt() == 20, "limit param");
            CHECK(!h.actions[0].params.isMember("id") && !h.actions[0].params.isMember("name") &&
                      !h.actions[0].params.isMember("type") &&
                      !h.actions[0].params.isMember("params"),
                  "envelope keys do not leak into tool params");
        }
    }
    PASS();
}

void test_child_element_keeps_param_named_name() {
    TEST("a <name> child stays a tool param when name= attr is present");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool\" name=\"mk\" id=\"k1\"><name>foo</name></action>", true);
    CHECK(h.actions.size() == 1 && h.actions[0].name == "mk", "attr name wins");
    CHECK(h.actions[0].params["name"].asString() == "foo", "child stays a param");
    PASS();
}

// malformed-attrs-0007: type="tool name" (two attributes fused) with the tool
// implied by the body; malformed-attrs-0004: the id written as name=, no id=.
void test_fused_type_attr_repaired() {
    TEST("type=\"tool name\" / type=\"tool exec\" repaired (malformed-attrs-0007)");
    {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        feedWhole(parser, readFixture("malformed-attrs-0007.txt"));
        CHECK(h.actions.size() == 4, "all four actions run");
        CHECK(h.actions[2].id == "ls_dev" && h.actions[2].type == ActionType::TOOL &&
                  h.actions[2].name == "exec",
              "fused type -> tool, name inferred from body");
    }
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    parser.feed("<action type=\"tool grep\" id=\"g1\">{\"pattern\":\"x\",\"path\":\"src\"}</action>", true);
    CHECK(h.actions.size() == 1 && h.actions[0].name == "grep" &&
              h.actions[0].type == ActionType::TOOL,
          "second word becomes the tool name when name= is absent");
    PASS();
}

void test_id_in_name_gets_actionable_error() {
    TEST("unknown tool whose name is really an id: error names the fix (malformed-attrs-0004)");
    TestHarness h;
    Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
    parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
    feedWhole(parser, readFixture("malformed-attrs-0004.txt"));
    CHECK(h.actions.size() == 5, "five actions parsed");
    CHECK(h.actions[3].name == "ls_tests" && h.actions[3].id.rfind("__auto_", 0) == 0,
          "id-less action keeps name, id is generated");
    const std::vector<std::string> tools = {"fs_read", "list", "grep", "exec", "tree"};
    std::string msg = toolNotAvailableMessage(h.actions[3].name, h.actions[3].id, tools);
    CHECK(msg.find("`ls_tests` is not a tool") != std::string::npos, "says it is not a tool");
    CHECK(msg.find("put the id in name=") != std::string::npos, "names the likely mistake");
    CHECK(msg.find("id=\"ls_tests\"") != std::string::npos, "shows the corrected attribute");
    CHECK(msg.find("fs_read, list, grep, exec, tree") != std::string::npos, "lists tools");
    std::string typo = toolNotAvailableMessage("fs_raed", "x1", tools);
    CHECK(typo.find("did you mean `fs_read`?") != std::string::npos, "near-miss suggested");
    std::string noname = toolNotAvailableMessage("__auto_action_3", "p1", tools);
    CHECK(noname.find("no tool name") != std::string::npos, "nameless action explained");
    PASS();
}

// Transcript damage: tags the parser does not own were dropped from text, so
// `I'll call <name>fs_read</name>\n<id>r1</id>` replayed as bare values on
// separate lines and the model imitated that form. Text keeps ordinary tags.
void test_unknown_tags_kept_verbatim_in_text() {
    TEST("ordinary tags in bare text are kept verbatim; protocol echo still dropped");
    for (int bytewise = 0; bytewise < 2; ++bytewise) {
        TestHarness h;
        Parser parser([&](const ParsedAction& a) { return h.executeAction(a); });
        parser.onEvent([&](const TokenEvent& ev) { h.onEvent(ev); });
        const std::string in =
            "I'll call <name>fs_read</name>\n<id>r1</id>\n<path>a.cpp</path>\n"
            "</context_feed><harness>x</harness> end";
        bytewise ? feedBytes(parser, in) : feedWhole(parser, in);
        std::string text;
        for (const auto& ev : h.events)
            if (ev.type == TokenEvent::TEXT) text += ev.content;
        CHECK(text.find("<name>fs_read</name>\n<id>r1</id>\n<path>a.cpp</path>") !=
                  std::string::npos,
              "child tags survive in text");
        CHECK(text.find("</context_feed>") == std::string::npos, "protocol close still dropped");
        CHECK(h.actions.empty(), "no action");
    }
    PASS();
}

int main() {
    std::cout.setf(std::ios::unitbuf);
    std::cout << "\n╔══════════════════════════════════════════╗\n";
    std::cout << "║   LEVIATHAN Parser Unit Tests                  ║\n";
    std::cout << "╚══════════════════════════════════════════╝\n\n";

    test_simple_text();
    test_response_single_token();
    test_response_streaming();
    test_response_literal_protocol_tags();
    test_action_single_token();
    test_action_streaming();
    test_action_then_response();
    test_thought_tag();
    test_thinking_tag_alias();
    test_thought_streams_accumulate_live();
    test_variable_resolution();
    test_text_between_tags();
    test_PP01_nested_action_substring();
    test_PP02_closing_tag_boundary();
    test_PP03_injectResult_no_deadlock();
    test_PP04_async_race_smoke();
    test_PP05_unresolved_refs_preserved();
    test_PP06_action_attrs_and_text_body();
    test_model_result_tags_ignored();
    test_clear_results_keeps_used_ids();
    test_duplicate_id_no_retained_rejects();
    test_invalid_json_body_fail_closed();
    test_hollow_object_then_full_body();
    test_body_without_path_is_not_hollow();
    test_depends_on_async_rejected();
    test_provisional_action_on_open_tag();
    test_no_actions_after_streamed_final();
    test_malformed_timeout_attr_no_throw();
    test_flush_truncated_response_and_action();
    test_xml_parameter_tags();
    test_self_closing_action_attrs();
    test_self_closing_action_trailing_ws();
    test_action_attr_gt_in_quoted_value();
    test_stray_quote_after_lt_in_prose();
    test_missing_action_name_is_lenient();
    test_action_inside_unclosed_thought_executes();
    test_action_inside_unclosed_thought_streamed();
    test_action_mention_in_thought_not_executed();
    test_dsml_leak_json_body_fixture();
    test_dsml_leak_attr_form_and_orphan_params();
    test_dsml_parameter_children();
    test_dsml_literal_mentions_untouched();
    test_prose_action_mentions_do_not_swallow_real_actions();
    test_child_element_action_envelope();
    test_child_element_keeps_param_named_name();
    test_fused_type_attr_repaired();
    test_id_in_name_gets_actionable_error();
    test_unknown_tags_kept_verbatim_in_text();

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";

    return failed > 0 ? 1 : 0;
}
