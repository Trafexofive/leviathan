// Compaction invariant gate — the tests that keep context loss truthful.
//
// Each case asserts one of the plan's invariants
// (docs/plans/COMPACTION_PLAN.md, Phase E1). If any of these regress, the harness can
// silently withhold a source of truth again, so they run as a gate:
//   make test-compaction
#include <cstdio>
#include <string>
#include <vector>

#include "src/economy/compaction.hpp"
#include "src/manifest/manifest_loader.hpp"
#include <fstream>

using namespace leviathan;

static int failures = 0;

static void check(bool ok, const char* what, const std::string& detail = {}) {
    std::printf("%s  %-52s %s\n", ok ? "ok  " : "FAIL", what, detail.c_str());
    if (!ok) ++failures;
}

static bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

static bool inOrder(const std::vector<std::string>& before,
                    const std::vector<std::string>& after) {
    size_t j = 0;
    for (const auto& b : before) {
        if (j >= after.size()) return false;
        if (after[j] == b) ++j;
    }
    return true;
}

static CompactionConfig aggressiveConfig() {
    CompactionConfig c;
    c.configured = true;
    c.enabled = true;
    c.profile = "aggressive";
    c.filter.defaultPolicy.keep = "tail";
    c.filter.defaultPolicy.keepLast = 1;
    c.filter.defaultPolicy.truncateChars = 120;
    // A1.3: classified kinds resolve via their named tag (or baseline),
    // never via defaultPolicy — set the agent tag explicitly here.
    c.filter.tags["agent"] = CompactionTagPolicy{"tail", 1, 120, true};
    c.outputMode = "summarize_rules";
    return c;
}

int main() {
    // ── E1.1 / E1.4: instructions survive an aggressive profile ────────────
    {
        std::vector<std::string> hist;
        const std::string longUser = "User: " + std::string(600, 'u');
        const std::string longParent = "Parent(boss): " + std::string(600, 'p');
        hist.push_back(longUser);
        hist.push_back(longParent);
        for (int i = 0; i < 12; ++i)
            hist.push_back("Agent: filler line " + std::to_string(i));

        auto cfg = aggressiveConfig();
        cfg.filter.tags["user"].keep = "none";
        cfg.filter.tags["parent"].keep = "none";
        cfg.filter.tags["user"].truncateChars = 40;
        cfg.filter.tags["parent"].truncateChars = 40;

        auto r = compaction::compactHistory(hist, cfg);
        bool userIntact = false, parentIntact = false;
        for (const auto& l : r.lines) {
            if (l == longUser) userIntact = true;
            if (l == longParent) parentIntact = true;
        }
        check(userIntact, "user instruction survives keep:none + truncate:40");
        check(parentIntact, "parent instruction survives keep:none + truncate:40");
        check(inOrder(hist, r.lines), "ordering preserved");
    }

    // ── E1.2: error results are never dropped ─────────────────────────────
    {
        std::vector<std::string> hist;
        hist.push_back("User: run the build");
        const std::string err =
            "System: result tool=make id=#1 {\"success\": false, \"error\": \"missing target\"}";
        hist.push_back(err);
        for (int i = 0; i < 20; ++i)
            hist.push_back("Agent: noise " + std::to_string(i));

        auto cfg = aggressiveConfig();
        cfg.filter.tags["system"].keep = "none";
        auto r = compaction::compactHistory(hist, cfg);
        bool kept = false;
        for (const auto& l : r.lines)
            if (l.rfind(err.substr(0, 60), 0) == 0) kept = true;
        check(kept, "error result survives keep:none");
    }

    // ── A1: result:{keep: all} actually keeps tool results ────────────────
    {
        std::vector<std::string> hist;
        hist.push_back("User: go");
        const std::string res = "System: result tool=cat id=#7 hello world body";
        hist.push_back(res);
        for (int i = 0; i < 20; ++i)
            hist.push_back("Agent: noise " + std::to_string(i));

        auto cfg = aggressiveConfig();
        cfg.filter.tags["system"].keep = "none";
        cfg.filter.tags["result"].keep = "all";
        auto r = compaction::compactHistory(hist, cfg);
        bool kept = false;
        for (const auto& l : r.lines)
            if (l.rfind("System: result tool=cat", 0) == 0) kept = true;
        check(kept, "result:{keep:all} keeps results despite system:keep:none");
    }

    // ── A2: elision is visible and quantified ─────────────────────────────
    {
        const std::string body = std::string(4000, 'x');
        const std::string cut = compaction::truncateBody(body, 200);
        check(cut.size() <= 260, "elided body is near the budget",
              "size=" + std::to_string(cut.size()));
        check(contains(cut, "[elided"), "elision marker present");
        // humanBytes renders 4000 bytes as 3.9KB; the invariant is that a
        // total is stated at all, not the rounding.
        check(contains(cut, "]") && contains(cut, " of "),
              "marker states the total size");
    }

    // ── E1.5: idempotent-ish — short bodies are untouched ─────────────────
    {
        const std::string small = "System: short";
        check(compaction::truncateBody(small, 200) == small,
              "short body untouched by elision");
    }

    // ── E1.7: measured, not guessed ───────────────────────────────────────
    {
        std::vector<std::string> hist;
        for (int i = 0; i < 10; ++i)
            hist.push_back("Agent: " + std::string(500, 'a'));
        auto cfg = aggressiveConfig();
        auto r = compaction::compactHistory(hist, cfg);
        check(r.lines.size() < hist.size(), "compaction removed lines",
              std::to_string(r.dropped) + " dropped");
    }



    // ── A4: action<->result pairing ───────────────────────────────────────
    {
        std::vector<std::string> hist;
        hist.push_back("User: run cat");
        hist.push_back("System: action tool=cat id=#5 {\"path\":\"a.txt\"}");
        hist.push_back("System: result tool=cat id=#5 hello body");
        for (int i = 0; i < 10; ++i)
            hist.push_back("Agent: noise " + std::to_string(i));

        auto cfg = aggressiveConfig();
        cfg.filter.tags["system"].keep = "tail";
        cfg.filter.tags["system"].keepLast = 1;
        // A3: unarchived Source lines never drop — enable the archive so
        // tail-drop is truthful and pairing rescue is what keeps the pair.
        cfg.archiveEnabled = true;
        cfg.archiveSink = "artifact";
        auto r = compaction::compactHistory(hist, cfg);

        bool actionKept = false, resultKept = false;
        for (const auto& l : r.lines) {
            if (l.rfind("System: action tool=cat id=#5", 0) == 0) actionKept = true;
            if (l.rfind("System: result tool=cat id=#5", 0) == 0) resultKept = true;
        }
        check(actionKept == resultKept, "action and result kept together",
              std::string("action=") + (actionKept ? "1" : "0") +
                  " result=" + (resultKept ? "1" : "0"));
        check(r.pairedRescued >= 1, "pairing rescued the orphan",
              "rescued=" + std::to_string(r.pairedRescued));
    }

    // ── A6: idempotence — markers never stack ─────────────────────────────
    {
        std::vector<std::string> hist;
        for (int i = 0; i < 8; ++i)
            hist.push_back("System: result tool=cat id=#9 " + std::string(900, 'z'));
        auto cfg = aggressiveConfig();
        cfg.filter.tags["system"].keep = "all";
        cfg.filter.tags["system"].truncateChars = 120;

        auto once = compaction::compactHistory(hist, cfg);
        auto twice = compaction::compactHistory(once.lines, cfg);
        check(once.lines == twice.lines, "compact twice is byte-identical");
        check(once.elidedLines > 0, "elision counted",
              std::to_string(once.elidedLines) + " lines");
    }

    // ── A7: measured accounting ────────────────────────────────────────────
    {
        std::vector<std::string> hist;
        for (int i = 0; i < 6; ++i)
            hist.push_back("Agent: " + std::string(400, 'm'));
        auto cfg = aggressiveConfig();
        cfg.filter.tags["agent"].keepLast = 1;  // explicit tag (A1.3: no default fallthrough)
        auto r = compaction::compactHistory(hist, cfg);
        check(r.bytesBefore > r.bytesAfter, "bytes measured and decreased",
              std::to_string(r.bytesBefore) + " -> " + std::to_string(r.bytesAfter));
        check(r.tokensAfter <= r.tokensBefore, "tokens measured and not increased");
    }

    // ── A1.3: explicit kind table, no silent default fallthrough ──
    {
        // Agent lines with NO agent tag: baseline tail-12 applies, NOT
        // defaultPolicy.keepLast=1.
        std::vector<std::string> hist;
        for (int i = 0; i < 20; ++i)
            hist.push_back("Agent: line " + std::to_string(i));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.filter.defaultPolicy.keep = "tail"; cfg.filter.defaultPolicy.keepLast = 1;
        cfg.outputMode = "summarize_rules";
        auto r = compaction::compactHistory(hist, cfg);
        check(r.lines.size() == 12, "A1.3 missing agent tag -> baseline tail 12",
              std::to_string(r.lines.size()));
        // Other lines DO use defaultPolicy (explicit mayUseDefault).
        std::vector<std::string> hist2;
        for (int i = 0; i < 10; ++i)
            hist2.push_back("raw line " + std::to_string(i));
        auto r2 = compaction::compactHistory(hist2, cfg);
        check(r2.lines.size() == 1, "A1.3 Other -> defaultPolicy tail 1",
              std::to_string(r2.lines.size()));
        // Explicit tail keepLast=0 keeps none (no inheritance).
        CompactionConfig cfg3 = cfg;
        cfg3.filter.tags["other"] = CompactionTagPolicy{"tail", 0, 0, true};
        auto r3 = compaction::compactHistory(hist2, cfg3);
        check(r3.lines.empty(), "A1.3 explicit tail keepLast=0 keeps none");
    }

    // ── A1.4: unknown tags/keeps/profiles rejected loudly at load ─────
    {
        CompactionConfig bad;
        bad.profile = "turbo";
        bad.filter.tags["bogus"] = CompactionTagPolicy{"tail", 4, 0, true};
        bad.filter.tags["agent"] = CompactionTagPolicy{"shred", 4, 0, true};
        auto errs = compaction::validateCompactionConfig(bad);
        std::string joined;
        for (auto& e : errs) joined += e + ";";
        check(errs.size() == 3, "A1.4 validator flags profile+tag+keep", joined);
        check(contains(joined, "unknown compaction profile"), "A1.4 bad profile named");
        check(contains(joined, "unknown compaction tag"), "A1.4 bogus tag named");
        check(contains(joined, "unknown keep"), "A1.4 bad keep named");
        CompactionConfig good;
        good.profile = "balanced";
        good.filter.tags["agent"] = CompactionTagPolicy{"tail", 4, 0, true};
        check(compaction::validateCompactionConfig(good).empty(),
              "A1.4 valid config clean");
        // Loader: bogus tag dropped + error recorded (temp manifest).
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec) / "leviathan_a14_test";
        fs::create_directories(dir, ec);
        const fs::path yml = dir / "agent.yml";
        {
            std::ofstream out(yml);
            out << "kind: Agent\n"
                << "name: a14-probe\n"
                << "runtime:\n"
                << "  compaction:\n"
                << "    enabled: true\n"
                << "    profile: balanced\n"
                << "    policy:\n"
                << "      tags:\n"
                << "        bogus: { keep: tail, keep_last: 3 }\n"
                << "        agent: { keep: shred, keep_last: 3 }\n";
        }
        auto loaded = ManifestLoader::loadAgentConfig(yml.string());
        check(!loaded.compaction.validationErrors.empty(),
              "A1.4 loader records validation errors",
              std::to_string(loaded.compaction.validationErrors.size()));
        check(loaded.compaction.filter.tags.count("bogus") == 0,
              "A1.4 loader drops unknown tag");
        check(loaded.compaction.filter.tags.count("agent") == 0 ||
                  loaded.compaction.filter.tags["agent"].keep != "shred",
              "A1.4 loader drops bad-keep tag");
        fs::remove_all(dir, ec);
    }
    // ── A2.3: marker counts toward the truncate budget ───────────────
    {
        bool bounded = true;
        std::string bad;
        for (int total : {100, 500, 2000, 10000, 250000}) {
            const std::string s(static_cast<size_t>(total), 'x');
            for (int budget : {40, 64, 120, 200, 800}) {
                if (budget >= total) continue;
                auto out = compaction::truncateBody(s, budget);
                if ((int)out.size() > budget ||
                    out.find("[elided ") == std::string::npos) {
                    bounded = false;
                    bad = "total=" + std::to_string(total) +
                          " budget=" + std::to_string(budget) +
                          " got=" + std::to_string(out.size());
                }
            }
        }
        check(bounded, "A2.3 result + marker within budget", bad);
        const std::string s(10000, 'y');
        auto out = compaction::truncateBody(s, 200);
        check(out.find("of " + compaction::humanBytes(10000)) !=
                  std::string::npos,
              "A2.3 marker reports true total",
              compaction::humanBytes(10000));
    }
    // ── A3.5: class x profile protection matrix ───────────────────────
    {
        auto countPrefix = [](const std::vector<std::string>& ls,
                              const char* pfx) {
            int n = 0;
            for (const auto& l : ls)
                if (l.rfind(pfx, 0) == 0) ++n;
            return n;
        };
        auto countIn = [](const std::string& hay, const char* needle) {
            int n = 0;
            for (size_t pos = 0; (pos = hay.find(needle, pos)) != std::string::npos;
                 pos += std::string(needle).size())
                ++n;
            return n;
        };
        std::vector<std::string> hist;
        for (int i = 0; i < 8; ++i) hist.push_back("User: instruction " + std::to_string(i));
        for (int i = 0; i < 4; ++i) hist.push_back("Parent(parent): brief " + std::to_string(i));
        for (int i = 0; i < 20; ++i)
            hist.push_back("System: result tool=cat body-" + std::to_string(i) +
                           " " + std::string(300, 's'));
        for (int i = 0; i < 20; ++i)
            hist.push_back("Agent: prose " + std::to_string(i));
        for (int i = 0; i < 3; ++i)
            hist.push_back("System: [elided 1KB of 2KB]");
        const int nUser = 8, nParent = 4, nSource = 20;
        for (const char* prof : {"trim", "light", "balanced", "aggressive", "archive_first"}) {
            CompactionConfig cfg;
            cfg.configured = true;
            cfg.enabled = true;
            cfg.profile = prof;
            compaction::applyProfile(cfg);
            auto r = compaction::compactHistory(hist, cfg);
            const bool archOn = cfg.archiveEnabled && cfg.archiveSink != "none";
            int keptSrc = countPrefix(r.lines, "System: result");
            int archSrc = archOn ? countIn(r.archiveBody, "System: result") : 0;
            check(countPrefix(r.lines, "User: ") == nUser &&
                      countPrefix(r.lines, "Parent(") == nParent,
                  (std::string("A3.5 ") + prof + ": instructions intact").c_str(),
                  std::to_string(countPrefix(r.lines, "User: ")) + "+" +
                      std::to_string(countPrefix(r.lines, "Parent(")));
            if (archOn) {
                check(keptSrc + archSrc == nSource,
                      (std::string("A3.5 ") + prof + ": source kept-or-archived").c_str(),
                      std::to_string(keptSrc) + "+" + std::to_string(archSrc));
            } else {
                check(keptSrc == nSource,
                      (std::string("A3.5 ") + prof + ": source never dropped unarchived").c_str(),
                      std::to_string(keptSrc));
            }
        }
    }
    // ── A4.4: single paired marker when both pair members elided ─────
    {
        std::vector<std::string> hist;
        hist.push_back("User: run cat");
        hist.push_back("System: action tool=cat id=#7 " + std::string(900, 'a'));
        hist.push_back("System: result tool=cat id=#7 " + std::string(900, 'b'));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.profile = "balanced";
        compaction::applyProfile(cfg);
        cfg.filter.tags["system"].truncateChars = 120;
        cfg.filter.tags["result"].truncateChars = 120;  // System lines take finer result tag
        cfg.filter.tags["system"].keepLast = 50;
        auto r = compaction::compactHistory(hist, cfg);
        int byteMarkers = 0, pairedMarkers = 0;
        bool resultPaired = false;
        for (const auto& l : r.lines) {
            if (l.find("[elided with paired id=") != std::string::npos) {
                ++pairedMarkers;
                if (l.rfind("System: result", 0) == 0) resultPaired = true;
            } else if (l.find("[elided ") != std::string::npos) {
                ++byteMarkers;
            }
        }
        check(byteMarkers == 1 && pairedMarkers == 1 && resultPaired,
              "A4.4 one byte marker + one paired marker",
              "byte=" + std::to_string(byteMarkers) +
                  " paired=" + std::to_string(pairedMarkers));
        check(r.durationUs >= 0, "A7.1 duration measured");
    }

    // ── A6.3: compact x3 byte-identical after the first pass ─────────
    {
        std::vector<std::string> hist;
        hist.push_back("User: brief");
        hist.push_back("System: result tool=cat id=#9 " + std::string(700, 'z'));
        hist.push_back("Agent: prose " + std::string(700, 'q'));
        for (int i = 0; i < 6; ++i)
            hist.push_back("Agent: tail " + std::to_string(i));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.profile = "balanced";
        compaction::applyProfile(cfg);
        auto r1 = compaction::compactHistory(hist, cfg);
        auto r2 = compaction::compactHistory(r1.lines, cfg);
        auto r3 = compaction::compactHistory(r2.lines, cfg);
        check(r1.lines == r2.lines && r2.lines == r3.lines,
              "A6.3 compact x3 byte-identical after first");
    }
    // ── C1: context ledger (machine-parseable, measured, Chrome) ──────
    {
        std::vector<std::string> hist;
        for (int i = 0; i < 6; ++i) hist.push_back("User: instruction " + std::to_string(i));
        for (int i = 0; i < 24; ++i)
            hist.push_back("System: result tool=t body-" + std::to_string(i) + " " + std::string(300, 's'));
        for (int i = 0; i < 10; ++i)
            hist.push_back("Agent: prose " + std::to_string(i) + " " + std::string(200, 'p'));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.profile = "balanced";
        compaction::applyProfile(cfg);
        auto r = compaction::compactHistory(hist, cfg);
        check(contains(r.note, "<context_ledger>") && contains(r.note, "</context_ledger>"),
              "C1.1 ledger block emitted");
        check(contains(r.note, "dropped: " + std::to_string(r.dropped)),
              "C1.1 ledger dropped count measured");
        check(contains(r.note, "intact_instruction: 6"),
              "C1.1 ledger intact instructions counted");
        check(contains(r.note, "tokens: " + std::to_string(r.tokensBefore) + "->" +
                             std::to_string(r.tokensAfter)),
              "C1.1 ledger token delta measured");
        check(contains(r.note, "oldest_retained:"), "C1.1 oldest retained reported");
        int droppedSum = 0;
        for (const auto& [k, v] : r.droppedByClass) { (void)k; droppedSum += v; }
        check(droppedSum == r.dropped, "C1.1 per-class drops sum to total");
        // C1.3: a ledger-bearing System line classifies Chrome (droppable,
        // regenerated) \u2014 never Source-protected.

        const std::string ledgerLine = "System: <harness code=\"COMPACT\">" + r.note;
        check(compaction::classifySourceClass(ledgerLine, compaction::LineKind::System) ==
                  compaction::SourceClass::Chrome,
              "C1.3 ledger line is Chrome class");
        // Nothing dropped/elided -> no ledger.
        CompactionConfig quiet;
        quiet.configured = true; quiet.enabled = true; quiet.profile = "balanced";
        compaction::applyProfile(quiet);
        std::vector<std::string> small = {"User: hi", "Agent: hello"};
        auto rq = compaction::compactHistory(small, quiet);
        check(rq.note.empty(), "C1 quiet histories get no ledger");
    }

    // ── C2: ctx:// retrieval round-trip ──────────────────────────────
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec) / "leviathan_c2_test";
        fs::remove_all(base, ec);
        const std::string body = "# compact archive\n\n## dropped [system]\n\nSystem: result secret-body-123\n";
        check(compaction::writeArchiveAtomic((base / "sess99").string(), "t7.md", body,
                                           "{\"file\":\"t7.md\"}"),
              "C2 archive seeded");
        auto got = compaction::readCtxAddress("ctx://sess99/7", base.string());
        check(got && *got == body, "C2.3 elide -> peek bytes match original");
        check(!compaction::readCtxAddress("ctx://sess99/8", base.string()),
              "C2 missing turn -> nullopt");
        check(!compaction::readCtxAddress("ctx://../etc/7", base.string()),
              "C2 traversal rejected");
        check(!compaction::readCtxAddress("ctx://sess99/../../secret", base.string()),
              "C2 nested traversal rejected");
        check(!compaction::readCtxAddress("http://x/7", base.string()),
              "C2 non-ctx scheme rejected");
        fs::remove_all(base, ec);
    }
    // ── C3: summarize_llm slice = dropped narrative only ─────────────
    {
        std::vector<std::string> hist;
        hist.push_back("User: brief");
        for (int i = 0; i < 20; ++i)
            hist.push_back("Agent: narrative-" + std::to_string(i) + " " + std::string(200, 'n'));
        for (int i = 0; i < 6; ++i)
            hist.push_back("System: result tool=t body-" + std::to_string(i) + " " + std::string(200, 's'));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.profile = "balanced";
        compaction::applyProfile(cfg);
        cfg.outputMode = "summarize_llm";
        cfg.filter.tags["agent"].keepLast = 2;
        cfg.filter.tags["system"].keepLast = 2;
        auto r = compaction::compactHistory(hist, cfg);
        check(r.summaryPending, "C3.1 slice pending after narrative drops");
        check(contains(r.summarySlice, "narrative-0"), "C3.1 slice carries dropped narrative");
        check(!contains(r.summarySlice, "System: result"), "C3.2 source lines excluded from slice");
        check(r.summarySliceTokens > 0, "C3.4 slice tokens measured",
              std::to_string(r.summarySliceTokens));
        int placeholders = 0;
        for (const auto& l : r.lines)
            if (l == "Agent: [compact summary pending]") ++placeholders;
        check(placeholders == 1, "C3 exactly one summary placeholder");
        check(contains(r.note, "summarize: pending slice_tokens="),
              "C3 ledger declares pending cost");
        // Rules mode never pends.
        CompactionConfig rules = cfg;
        rules.outputMode = "summarize_rules";
        auto rr = compaction::compactHistory(hist, rules);
        check(!rr.summaryPending && rr.summarySlice.empty(),
              "C3 rules mode has no slice");
    }
    // ── B3.1: unknown keys + contradictions are loud load errors ─────
    {
        CompactionConfig bad;
        bad.profile = "trim";
        bad.outputMode = "summarize_llm";
        bad.triggerContextPct = 1.7;
        bad.filter.tags["agent"] = CompactionTagPolicy{"tail", -2, 0, true};
        auto errs = compaction::validateCompactionConfig(bad);
        std::string joined;
        for (auto& e : errs) joined += e + ";";
        check(contains(joined, "contradiction: trim profile forbids"),
              "B3.1 trim+llm contradiction named");
        check(contains(joined, "context_pct out of"), "B3.1 bad pct named");
        check(contains(joined, "negative keep_last"), "B3.1 negative keep_last named");
        // Loader: unknown top-level key reported with file:line.
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec) / "leviathan_b31_test";
        fs::create_directories(dir, ec);
        const fs::path yml = dir / "agent.yml";
        {
            std::ofstream out(yml);
            out << "kind: Agent\n"
                << "name: b31-probe\n"
                << "runtime:\n"
                << "  compaction:\n"
                << "    enabled: true\n"
                << "    bogus_key: 42\n"
                << "    profile: balanced\n";
        }
        auto loaded = ManifestLoader::loadAgentConfig(yml.string());
        std::string ljoined;
        for (auto& e : loaded.compaction.validationErrors) ljoined += e + ";";
        check(contains(ljoined, "unknown compaction key 'bogus_key'"),
              "B3.1 unknown key named", ljoined);
        check(contains(ljoined, yml.string() + ":"),
              "B3.1 error carries file:line", ljoined);
        fs::remove_all(dir, ec);
    }
    // ── D3.1: rebuild pre-compaction history from archive + retained ──
    {
        std::vector<std::string> hist;
        hist.push_back("User: brief");
        for (int i = 0; i < 10; ++i)
            hist.push_back("Agent: narrative-" + std::to_string(i));
        for (int i = 0; i < 4; ++i)
            hist.push_back("System: result tool=t body-" + std::to_string(i));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.profile = "balanced";
        compaction::applyProfile(cfg);
        cfg.filter.tags["agent"].keepLast = 2;
        cfg.filter.tags["agent"].truncateChars = 0;  // identity transform
        cfg.filter.tags["system"].truncateChars = 0;
        auto r = compaction::compactHistory(hist, cfg);
        check(r.dropped > 0 && !r.archiveBody.empty(), "D3.1 drops archived");
        auto rebuilt = compaction::rebuildHistory(r.archiveBody, r.lines);
        check(rebuilt == hist, "D3.1 rebuild == original (no elision)",
              std::to_string(rebuilt.size()) + " vs " + std::to_string(hist.size()));
        // Legacy archive without @index: dropped append at end, retained first.
        const std::string legacyArch =
            "## dropped [agent]\n\nAgent: legacy-gone\n\n";
        auto reb2 = compaction::rebuildHistory(legacyArch, {"User: brief"});
        check(reb2.size() == 2 && reb2[0] == "User: brief" &&
                  reb2[1] == "Agent: legacy-gone",
              "D3.1 legacy archive appends dropped at end");
    }
    // ── F1.2: protect: [] opt-out drops source protection (explicit) ──
    {
        std::vector<std::string> hist;
        hist.push_back("User: brief");
        for (int i = 0; i < 20; ++i)
            hist.push_back("System: result tool=t body-" + std::to_string(i));
        CompactionConfig cfg;
        cfg.configured = true; cfg.enabled = true;
        cfg.profile = "aggressive";  // archive off
        compaction::applyProfile(cfg);
        auto keptDefault = compaction::compactHistory(hist, cfg);
        int srcDefault = 0;
        for (const auto& l : keptDefault.lines)
            if (l.rfind("System: result", 0) == 0) ++srcDefault;
        check(srcDefault == 20, "F1.2 default: source protected unarchived",
              std::to_string(srcDefault));
        cfg.protectSource = false;  // protect: [] opt-out
        auto keptOptOut = compaction::compactHistory(hist, cfg);
        int srcOptOut = 0;
        for (const auto& l : keptOptOut.lines)
            if (l.rfind("System: result", 0) == 0) ++srcOptOut;
        check(srcOptOut < 20, "F1.2 opt-out: source droppable unarchived",
              std::to_string(srcOptOut));
    }
    // ── A8: atomic archive write + index ───────────────────────────────
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec) / "leviathan_a8_test";
        fs::remove_all(dir, ec);
        const bool ok = compaction::writeArchiveAtomic(
            dir.string(), "t7.md", "# dropped body\n User: keepme\n",
            "{\"file\":\"t7.md\",\"turn\":7,\"dropped\":1}");
        check(ok, "A8 atomic write succeeds");
        check(fs::exists(dir / "t7.md", ec), "A8 archive file exists");
        check(!fs::exists(dir / "t7.md.tmp", ec), "A8 no temp file left");
        std::ifstream idx(dir / "index.jsonl");
        std::string line;
        std::getline(idx, line);
        check(line.find("\"t7.md\"") != std::string::npos &&
                  line.find("\"turn\":7") != std::string::npos,
              "A8 index line recorded", line);
        // Fail-closed: dir path under a regular file cannot be created.
        const fs::path blocker = dir / "blocker";
        { std::ofstream bf(blocker); bf << "x"; }
        check(!compaction::writeArchiveAtomic((blocker / "sub").string(),
                                              "t1.md", "body", "{}"),
              "A8 write under regular file fails");
        fs::remove_all(dir, ec);
    }
    // ── E2: property generator — invariants over randomized histories ──
    {
        uint64_t rngState = 0xC0FFEE123456789ULL;
        auto rnd = [&]() -> uint64_t {
            rngState += 0x9E3779B97F4A7C15ULL;
            uint64_t z = rngState;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            return z ^ (z >> 31);
        };
        auto below = [&](uint64_t n) { return (int)(rnd() % n); };
        const char* profiles[] = {"trim", "light", "balanced", "aggressive", "archive_first"};

        auto transformCache = [&](const std::string& line, const CompactionConfig& c) {
            return compaction::transformLine(line, c);
        };

        int fuzzFails = 0;
        const int kCases = 10000;
        for (int tc = 0; tc < kCases; ++tc) {
            // Generate history
            std::vector<std::string> hist;
            const int nLines = below(30);
            int pairSeq = 0;
            for (int i = 0; i < nLines; ++i) {
                const int roll = below(100);
                const std::string body(below(400), 'x');
                if (roll < 12) {
                    hist.push_back("User: instruction " + std::to_string(i) + " " + body);
                } else if (roll < 18) {
                    hist.push_back("Parent(p): brief " + std::to_string(i));
                } else if (roll < 48) {
                    hist.push_back("System: result tool=t body-" + std::to_string(i) + " " + body);
                } else if (roll < 54) {
                    hist.push_back("System: result tool=t {\"success\":false,\"error\":\"boom\"} " + body);
                } else if (roll < 64) {
                    const int id = ++pairSeq;
                    hist.push_back("System: action tool=t id=#" + std::to_string(id) + " " + body);
                    hist.push_back("System: result tool=t id=#" + std::to_string(id) + " " + body);
                } else if (roll < 90) {
                    hist.push_back("Agent: prose " + std::to_string(i) + " <thought>hidden</thought> " + body);
                } else if (roll < 95) {
                    hist.push_back("System: [elided 1KB of 2KB]");
                } else {
                    hist.push_back("raw other " + std::to_string(i) + " " + body);
                }
            }
            CompactionConfig cfg;
            cfg.configured = true;
            cfg.enabled = true;
            cfg.profile = profiles[below(5)];
            compaction::applyProfile(cfg);
            // Random tag overrides
            if (below(3) == 0) cfg.filter.tags["result"].keepLast = below(6);
            if (below(3) == 0) cfg.filter.tags["agent"].truncateChars = below(200);
            if (below(4) == 0) cfg.filter.tags["system"].keep = (below(2) ? "all" : "tail");

            auto r = compaction::compactHistory(hist, cfg);
            auto r2 = compaction::compactHistory(hist, cfg);
            const bool archOn = cfg.archiveEnabled && cfg.archiveSink != "none";

            bool ok = true;
            const char* why = "";
            // Determinism
            if (r.lines != r2.lines) { ok = false; why = "nondeterministic"; }
            // Measured accounting
            if (ok) {
                size_t sum = 0;
                for (const auto& l : r.lines) sum += l.size();
                if (sum != r.bytesAfter) { ok = false; why = "bytesAfter mismatch"; }
                if (r.tokensAfter != compaction::estimateTokens(r.lines)) { ok = false; why = "tokensAfter mismatch"; }
                if (r.dropped + r.kept != (int)hist.size()) { ok = false; why = "dropped+kept != input"; }
            }
            // Instructions intact + ordering. Only protected lines are
            // matched (their texts are unique): droppable lines must not
            // consume output matches (duplicate Chrome lines would steal
            // a later line's slot in a naive greedy alignment).
            if (ok) {
                size_t scan = 0;
                for (const auto& drive : hist) {
                    if (compaction::classifySourceClass(drive, compaction::classifyLine(drive)) !=
                        compaction::SourceClass::Instruction)
                        continue;
                    const auto want = transformCache(drive, cfg);
                    bool found = false;
                    for (size_t j = scan; j < r.lines.size(); ++j) {
                        if (r.lines[j] == want) { scan = j + 1; found = true; break; }
                    }
                    if (!found) { ok = false; why = "instruction lost"; break; }
                }
            }
            // Source truthfulness: kept-transformed or archived verbatim
            if (ok) {
                for (const auto& drive : hist) {
                    if (compaction::classifyLine(drive) != compaction::LineKind::System) continue;
                    if (compaction::classifySourceClass(drive, compaction::LineKind::System) ==
                        compaction::SourceClass::Chrome) continue;
                    const auto want = transformCache(drive, cfg);
                    bool inOut = false;
                    for (const auto& l : r.lines) if (l == want) { inOut = true; break; }
                    const bool inArch = archOn && r.archiveBody.find(drive) != std::string::npos;
                    if (!inOut && !inArch) { ok = false; why = "source line lost"; break; }
                }
            }
            // Pairing: action/result presence in output must agree
            if (ok) {
                std::map<std::string, std::pair<bool, bool>> pairPresence;
                for (const auto& drive : hist) {
                    const auto cid = compaction::correlationId(drive);
                    if (cid.empty()) continue;
                    const auto want = transformCache(drive, cfg);
                    bool inOut = false;
                    for (const auto& l : r.lines) {
                        if (l == want) { inOut = true; break; }
                        // A4.4: elided results carry the paired marker instead
                        // of their byte marker — accept that variant too.
                        if (l.find("[elided with paired id=" + cid + "]") != std::string::npos &&
                            l.rfind("System: result", 0) == 0) { inOut = true; break; }
                    }
                    auto& pr = pairPresence[cid];
                    if (drive.find("action") != std::string::npos) pr.first = inOut;
                    else if (drive.find("result") != std::string::npos) pr.second = inOut;
                }
                for (const auto& [cid, pr] : pairPresence) {
                    (void)cid;
                    if (pr.first != pr.second) { ok = false; why = "pair split"; break; }
                }
            }
            if (!ok) {
                ++fuzzFails;
                std::printf("  [E2 fail] case=%d profile=%s invariant=%s\n", tc, cfg.profile.c_str(), why);
if (fuzzFails == 1) {
    for (size_t li = 0; li < hist.size(); ++li)
        std::printf("    in[%zu]=%.60s\n", li, hist[li].c_str());
    for (size_t li = 0; li < r.lines.size(); ++li)
        std::printf("    out[%zu]=%.60s\n", li, r.lines[li].c_str());
}
                if (fuzzFails >= 3) break;
            }
        }
        check(fuzzFails == 0, "E2 property fuzz 10k cases x profiles",
              std::to_string(fuzzFails) + " failures");
    }
    std::printf("\n%s\n", failures == 0 ? "compaction invariants: PASS"
                                         : "compaction invariants: FAIL");
    return failures == 0 ? 0 : 1;
}
