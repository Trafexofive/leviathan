// =============================================================================
// Agent prompt builders + output sanitize (peeled from agent.cpp)
// =============================================================================

#include "agent.hpp"
#include "agent_xml.hpp"
#include "agent_run_helpers.hpp"
#include "../economy/compaction.hpp"

#include <algorithm>
#include <chrono>
#include "../manifest/manifest_loader.hpp"

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "../feeds/feed_engine.hpp"

namespace leviathan {

namespace {
inline std::string xmlTextEsc(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else o += c;
    }
    return o;
}
}  // namespace

std::string Agent::buildSystemPrompt(const AgentContext &ctx) const {
    std::ostringstream ss;

    // ═══ <harness> — protocol spec (pre-indented in constructor) ═══
    ss << "<harness>\n  <protocol>\n";
    if (!harnessText_.empty()) {
        ss << harnessText_;
    } else {
        // Harness file missing — minimal self-contained contract (no external refs).
        ss << "    Emit protocol tags only. Bare text does not finalize.\n"
              "    <thought>…</thought>\n"
              "    <action type=\"tool|agent|relic|feed|workflow\" "
              "name=\"EXACT_FROM_ACTION_AVAILABLE\" id=\"unique\" "
              "mode=\"sync\">BODY</action>\n"
              "    <response>…</response>\n"
              "    <response final=\"true\">…</response>  only normal stop\n"
              "    Runtime injects <result status=\"ok|error|…\"> — never forge.\n"
              "    Never final=\"true\" in the same generation as <action>.\n"
              "    After results: act once more, recover once, or final.\n";
    }
    ss << "  </protocol>\n";
    ss << "  <info name=\"" << xmlAttr(config_.name) << "\" version=\""
       << xmlAttr(config_.version) << "\"/>\n";
    ss << "</harness>\n\n";

    // ═══ <system> — persona, system, tools, relics, context ═══
    ss << "<system>\n";

    // Persona block — identity/values (loaded from personaPath)
    if (!personaText_.empty()) {
        ss << "  <persona>\n";
        ss << indentText(personaText_, 4) << "\n";
        ss << "  </persona>\n";
    }

    // Operator / user context (context.user → USER.md). Ground truth about
    // who is driving the session — defaults, prefs, hard constraints.
    if (!userText_.empty()) {
        ss << "  <user_context path=\"" << xmlAttr(config_.userPath) << "\">\n";
        ss << indentText(userText_, 4) << "\n";
        ss << "  </user_context>\n";
    }

    // System prompt block — capabilities/tools/behavior (loaded from
    // systemPromptPath)
    if (!systemPrompt_.empty()) {
        ss << "  <system_prompt>\n";
        ss << indentText(systemPrompt_, 4) << "\n";
        ss << "  </system_prompt>\n";
    }

    // Always expose thinking_level so the model knows the operator budget.
    {
        const std::string lvl =
            config_.thinkingLevel.empty() ? std::string("medium")
                                          : config_.thinkingLevel;
        ss << "  <reasoning_policy level=\"" << xmlAttr(lvl) << "\"";
        if (config_.requireThought) ss << " require_thought=\"true\"";
        ss << ">\n";
        ss << "    thinking_level is operator-set. It budgets <thought> inside "
              "a generation — it does NOT grant extra generations of thinking.\n";
        if (lvl == "minimal") {
            ss << "    Act. At most one short <thought> line, and only if it "
                  "changes the next <action>. Prefer tools/final immediately.\n";
        } else if (lvl == "low") {
            ss << "    Brief <thought> then act in the SAME generation. Skip "
                  "deep deliberation and multi-turn thinking.\n";
        } else if (lvl == "high") {
            ss << "    Think thoroughly in <thought> THEN emit <action> or "
                  "final in the SAME generation. Do not spend a follow-up "
                  "generation only thinking.\n";
        } else {
            ss << "    Default: one compact <thought> is fine; then <action> or "
                  "<response final=\"true\"> in this generation.\n";
        }
        if (config_.requireThought)
            ss << "    Hard rule: emit at least one <thought> before each "
                  "<action>, still in the same generation.\n";
        ss << "    Native provider reasoning (hidden thinking tokens) already "
              "counts. Do not duplicate it as extra <thought> turns.\n";
        ss << "  </reasoning_policy>\n";
    }

    // Live skill laws (import.skills → SKILL.md). Absent = not claimed.
    auto skillIt = env_.find("__SKILLS_XML__");
    if (skillIt != env_.end() && !skillIt->second.empty()) {
        ss << "  <skills>\n";
        ss << indentText(skillIt->second, 4) << "\n";
        ss << "  </skills>\n";
    }

    // Optional prompt modules (import.files) — contracts/templates.
    auto modIt = env_.find("__PROMPT_MODULES_XML__");
    if (modIt != env_.end() && !modIt->second.empty()) {
        ss << "  <prompt_modules>\n";
        ss << indentText(modIt->second, 4) << "\n";
        ss << "  </prompt_modules>\n";
    }

    ss << "  <action_available>\n";

    ss << "    <tools>\n";
    // Continue turns already saw full schemas on iter 1. Re-dumping full
    // input_schema + usage_examples every generation is pure burn (~100KB+).
    // Names + short desc keep the catalog legal without starving history SoT.
    const bool slimTools = ctx.iteration > 1;
    if (slimTools) {
        ss << "        <!-- slim catalog: full schemas were on iteration 1 -->\n";
        for (const auto &[name, tool] : tools_) {
            ss << "        <tool name=\"" << xmlAttr(name) << "\"";
            if (!tool.description().empty() &&
                tool.description() != "See input_schema for parameters")
                ss << " desc=\"" << xmlAttr(tool.description()) << "\"";
            ss << "/>\n";
        }
    } else {
        auto schemaIt = env_.find("__TOOL_SCHEMAS__");
        bool hasSchemas = (schemaIt != env_.end() && !schemaIt->second.empty());
        // Dedup by tool name (set) — string find on the schema blob was fragile
        // and still allowed duplicate git_status / path-tool blocks.
        std::set<std::string> emittedTools;
        if (hasSchemas) {
            ss << schemaIt->second << "\n";
            // Record names already emitted in the schema blob.
            for (const auto &[name, tool] : tools_) {
                const std::string needle = "name=\"" + name + "\"";
                if (schemaIt->second.find(needle) != std::string::npos)
                    emittedTools.insert(name);
            }
        }
        for (const auto &[name, tool] : tools_) {
            if (emittedTools.count(name))
                continue;

            // Session-restored script tools keep scriptPath but historically lost
            // schema context. Recover nearest tool.yml so the model sees params.
            bool emittedRecoveredSchema = false;
            if (!tool.scriptPath().empty()) {
                std::filesystem::path scriptPath(tool.scriptPath());
                std::vector<std::filesystem::path> candidates = {
                    scriptPath.parent_path() / "tool.yml",
                    scriptPath.parent_path().parent_path() / "tool.yml"};
                for (const auto &candidate : candidates) {
                    if (!std::filesystem::exists(candidate))
                        continue;
                    auto recovered =
                        ManifestLoader::loadToolManifest(candidate.string());
                    if (recovered.name.empty() || recovered.name != name)
                        continue;
                    const auto &rc = config_.promptBuilding.runtimeCapabilities;
                    ss << ManifestLoader::toolSchemasToXml(
                        {recovered}, 8, rc.inputSchemas, rc.returnSchemas,
                        rc.usageExamples);
                    emittedRecoveredSchema = true;
                    emittedTools.insert(name);
                    break;
                }
            }
            if (emittedRecoveredSchema)
                continue;

            ss << "        <tool name=\"" << xmlAttr(name) << "\"";
            if (!tool.description().empty() &&
                tool.description() != "See input_schema for parameters")
                ss << " desc=\"" << xmlAttr(tool.description()) << "\"";
            ss << ">\n";
            // Last-resort card from ToolDef.params when tool.yml was not found.
            // Never leave builtins as bare "schema not loaded" if registry has params.
            if (!tool.params().empty()) {
                ss << "            <params card=\"true\">keys: ";
                bool first = true;
                for (const auto& p : tool.params()) {
                    if (!first)
                        ss << ", ";
                    first = false;
                    ss << p.name;
                    if (p.required)
                        ss << "*";
                }
                ss << "</params>\n";
            } else {
                ss << "            <params unavailable=\"true\">schema not loaded; "
                      "do not guess required JSON keys — check "
                      "manifests/built-in/tools/"
                   << xmlAttr(name)
                   << "/tool.yml resolution (CWD-independent)</params>\n";
            }
            ss << "        </tool>\n";
            emittedTools.insert(name);
        }
    }
    ss << "    </tools>\n";

    if (!relics_.empty()) {
        ss << "    <relics>\n";
        for (auto &name : relics_) {
            auto* r = relics::Reliquary::instance().find(name);
            const std::string in = r ? r->inputSchema() : std::string();
            const std::string out = r ? r->outputSchema() : std::string();
            if (in.empty() && out.empty()) {
                ss << "        <relic name=\"" << xmlAttr(name) << "\"/>\n";
            } else {
                ss << "        <relic name=\"" << xmlAttr(name) << "\">\n";
                if (!in.empty())
                    ss << "            <input_schema>" << xmlTextEsc(in)
                       << "</input_schema>\n";
                if (!out.empty())
                    ss << "            <output_schema>" << xmlTextEsc(out)
                       << "</output_schema>\n";
                ss << "        </relic>\n";
            }
        }
        ss << "    </relics>\n";
    }

    if (!feedNames().empty()) {
        ss << "    <feeds>\n";
        auto& eng = feeds::FeedEngine::instance();
        for (const auto &name : feedNames()) {
            const std::string in = eng.feedInputSchema(name);
            const std::string out = eng.feedOutputSchema(name);
            const auto tools = eng.feedManifestTools(name);
            if (in.empty() && out.empty() && tools.empty()) {
                ss << "        <feed name=\"" << xmlAttr(name) << "\"/>\n";
            } else {
                ss << "        <feed name=\"" << xmlAttr(name) << "\">\n";
                if (!in.empty())
                    ss << "            <input_schema>" << xmlTextEsc(in)
                       << "</input_schema>\n";
                if (!out.empty())
                    ss << "            <output_schema>" << xmlTextEsc(out)
                       << "</output_schema>\n";
                for (const auto& tool : tools) {
                    ss << "            <tool name=\"" << xmlAttr(tool.name) << "\"";
                    if (!tool.description.empty())
                        ss << " desc=\"" << xmlAttr(tool.description) << "\"";
                    if (tool.inputSchema.empty()) {
                        ss << "/>\n";
                    } else {
                        ss << ">\n                <input_schema>"
                           << xmlTextEsc(tool.inputSchema)
                           << "</input_schema>\n            </tool>\n";
                    }
                }
                ss << "        </feed>\n";
            }
        }
        ss << "    </feeds>\n";
    }

    if (!subAgents_.empty()) {
        // Slim cards: name + summary only. Child tools stay on the child.
        ss << "    <sub_agents>\n";
        for (const auto &[name, agent] : subAgents_) {
            const auto &cfg = agent->config();
            ss << "        <sub_agent name=\"" << xmlAttr(name) << "\"";
            if (!cfg.summary.empty())
                ss << " summary=\"" << xmlAttr(cfg.summary) << "\"";
            if (!cfg.model.empty())
                ss << " model=\"" << xmlAttr(cfg.model) << "\"";
            ss << "/>\n";
        }
        ss << "    </sub_agents>\n";
    }

    auto wfIt = env_.find("__WORKFLOW_XML__");
    if (wfIt != env_.end() && !wfIt->second.empty()) {
        ss << "    <workflows>\n";
        ss << indentText(wfIt->second, 8) << "\n";
        ss << "    </workflows>\n";
    }

    ss << "  </action_available>\n";

    ss << "  <manifest_count tools=\"" << tools_.size() << "\" relics=\""
       << relicNames().size() << "\" feeds=\"" << feedNames().size()
       << "\" agents=\"" << subAgentNames().size() << "\"/>\n";

    ss << "  <cwd>" << std::filesystem::current_path().string() << "</cwd>\n";
    ss << "</system>\n\n";

    // ═══ INLINE EXECUTION TRANSCRIPT ═══
    // Replay what actually happened. Agent/System prefixes are storage detail;
    // the model should see the same inline action → result → response stream.
    //
    // Order: optional compaction → history_cap window (recomputed every N user
    // turns, default 15) → emit. Session history_ on disk stays full.
    if (!history_.empty()) {
        const int userTurnsTotal = compaction::countUserTurns(history_);

        // Window only. Do not mutate history_ here — that is prompt() / turn-end.
        std::vector<std::string> promptHist = history_;
        const size_t prevTail = historyWindowStart_;
        size_t histStart = compaction::resolveHistoryWindowStart(
            promptHist.size(), config_.effectiveHistoryCap(),
            config_.effectiveTailEveryTurns(),
            userTurnsTotal, historyCapAppliedAtUserTurn_, historyWindowStart_);
        // TAIL harness once, when the frozen window actually moves.
        if (histStart > prevTail && histStart > 0 && ctx.iteration <= 1) {
            const int dropped = static_cast<int>(histStart);
            const int kept = static_cast<int>(promptHist.size() - histStart);
            lastCompactNote_ = buildCtxEconomyHarness(
                "TAIL", dropped, kept, compaction::estimateTokens(promptHist),
                config_.effectiveHistoryCap(), ctx.iteration,
                std::max(1, config_.iterationCap));
            lastEconomyCode_ = "TAIL";
            lastCompactUiPending_ = ctxEconomyUiLine("TAIL", dropped, kept);
        }

        if (!lastCompactNote_.empty()) {
            ss << "System: " << lastCompactNote_ << "\n\n";
        }

        size_t userTurn = 0;
        for (size_t hi = histStart; hi < promptHist.size(); hi++) {
            const auto &h = promptHist[hi];
            std::string emitted;
            if (h.rfind("Agent: ", 0) == 0) {
                emitted = h.substr(7);
            } else if (h.rfind("System: ", 0) == 0) {
                emitted = h.substr(8);
            } else if (h.rfind("User: ", 0) == 0) {
                userTurn++;
                // On iteration 1 the current request is sent as a real user
                // message, not replayed inside the system prompt transcript.
                if (ctx.iteration <= 1 && hi + 1 == history_.size() &&
                    h.substr(6) == ctx.userInput)
                    continue;
                emitted = "<user turn=\"" + std::to_string(userTurn) +
                          "\" source=\"human\"";
                if (!ctx.sessionId.empty())
                    emitted += " session=\"" + xmlAttr(ctx.sessionId) + "\"";
                emitted += ">" + h.substr(6) + "</user>";
            } else if (h.rfind("Parent(", 0) == 0) {
                // Parent-agent delegate — distinct from human operator turns.
                auto close = h.find(')');
                std::string from = "parent";
                std::string body = h;
                if (close != std::string::npos) {
                    from = h.substr(7, close - 7);
                    body = (close + 1 < h.size() && h[close + 1] == ':')
                               ? h.substr(close + 2)
                               : h.substr(close + 1);
                    if (!body.empty() && body[0] == ' ')
                        body = body.substr(1);
                }
                if (ctx.iteration <= 1 && hi + 1 == history_.size() &&
                    body == ctx.userInput)
                    continue;
                emitted =
                    "<user turn=\"parent\" source=\"parent_agent\" from=\"" +
                    xmlAttr(from) + "\">" + body + "</user>";
            } else {
                emitted = h;
            }
            ss << emitted;
            if (!emitted.empty() && emitted.back() != '\n')
                ss << '\n';
        }
    }

    return ss.str();
}

std::string Agent::buildUserPrompt(const AgentContext &ctx) const {
    // Surface initiator identity in the live user message so the model can
    // tell a human operator apart from a parent-agent delegate without
    // relying solely on history replay.
    if (ctx.source == PromptSource::ParentAgent) {
        std::string from = ctx.sourceName.empty() ? "parent" : ctx.sourceName;
        return std::string("[FROM parent agent \"") + from + "\"]\n" +
               ctx.userInput;
    }
    return ctx.userInput;
}

std::string Agent::buildDynamicContextPrompt() const {
    std::ostringstream ss;

    if (!pinned_.empty()) {
        ss << "<pinned_context>\n"
              "  <description>Files the agent pinned via context_pin. "
              "Persist until context_unpin.</description>\n";
        for (auto &[key, e] : pinned_) {
            ss << "  <file path=\"" << xmlAttr(e.displayPath) << "\" bytes=\""
               << e.bytes << "\">\n";
            ss << e.content;
            if (!e.content.empty() && e.content.back() != '\n')
                ss << '\n';
            ss << "  </file>\n";
        }
        ss << "</pinned_context>\n";
    }

    if (!peeking_.empty()) {
        if (ss.tellp() > 0)
            ss << "\n";
        ss << "<ephemeral_context>\n"
              "  <description>Files peeked via context_peek. Auto-evicted "
              "after their cycle count expires.</description>\n";
        for (auto &[key, e] : peeking_) {
            ss << "  <file path=\"" << xmlAttr(e.displayPath) << "\" bytes=\""
               << e.bytes << "\" cycles_remaining=\"" << e.cyclesRemaining
               << "\">\n";
            ss << e.content;
            if (!e.content.empty() && e.content.back() != '\n')
                ss << '\n';
            ss << "  </file>\n";
        }
        ss << "</ephemeral_context>\n";
    }

    if (!feeds_.empty()) {
        auto feedResults = feeds::FeedEngine::instance().pollAll();
        auto toolSpecs = feeds::FeedEngine::instance().feedToolSpecs();
        bool any = false;
        for (auto &fr : feedResults) {
            if (!feeds_.count(fr.name))
                continue;
            if (!any) {
                if (ss.tellp() > 0)
                    ss << "\n";
                ss << "<feeds>\n  <description>Dynamic system context "
                      "refreshed each turn. "
                      "Bottom-loaded for prompt-cache stability. "
                      "Each feed may also expose tools — invoke via "
                      "<action type=\"feed\" name=\"<feed>.<tool>\" "
                      ".../>.</description>\n";
                any = true;
            }
            ss << "  <" << fr.name << ">\n";
            ss << "  " << fr.summary << "\n";
            auto specIt = toolSpecs.find(fr.name);
            if (specIt != toolSpecs.end() && !specIt->second.empty()) {
                ss << "    <tools>\n";
                for (const auto &spec : specIt->second) {
                    if (spec.inputSchema.empty()) {
                        ss << "      <tool name=\"" << spec.name
                           << "\" description=\"" << xmlAttr(spec.description) << "\"/>\n";
                    } else {
                        ss << "      <tool name=\"" << spec.name
                           << "\" description=\"" << xmlAttr(spec.description) << "\">\n"
                           << "        <input_schema>" << xmlTextEsc(spec.inputSchema)
                           << "</input_schema>\n      </tool>\n";
                    }
                }
                ss << "    </tools>\n";
            }
            ss << "  </" << fr.name << ">\n";
        }
        if (any)
            ss << "</feeds>\n";
    }

    {
        std::string planXml = renderPlanXml();
        if (!planXml.empty()) {
            if (ss.tellp() > 0) ss << "\n";
            ss << planXml;
        }
    }

    if (!contextFeeds_.empty()) {
        if (ss.tellp() > 0)
            ss << "\n";
        ss << "<context_feeds>\n  <description>LLM-requested dynamic context "
              "from prior "
              "turns.</description>\n";
        for (auto &feed : contextFeeds_) {
            ss << "  " << feed << "\n";
        }
        ss << "</context_feeds>\n";
    }

    return ss.str();
}

// ═══════════════════════════════════════════════════════════════════════
// Sanitize output — strip protocol XML tags
// ═══════════════════════════════════════════════════════════════════════

std::string Agent::sanitize(const std::string &output) {
    // Linear state-machine tag stripper — 10-20x faster than regex on large
    // outputs
    static const std::vector<std::string> tags = {"action", "result", "thought",
                                                  "context_feed", "response"};
    std::string out;
    out.reserve(output.size());
    size_t i = 0, n = output.size();
    while (i < n) {
        if (output[i] != '<') {
            out += output[i++];
            continue;
        }
        bool matched = false;
        for (auto &tag : tags) {
            size_t tagLen = tag.size();
            // <tag> or </tag>
            bool isClose = (i + 1 < n && output[i + 1] == '/');
            size_t nameStart = isClose ? i + 2 : i + 1;
            if (n - nameStart >= tagLen &&
                output.compare(nameStart, tagLen, tag) == 0) {
                size_t close = output.find('>', nameStart + tagLen);
                if (close == std::string::npos)
                    break;
                if (isClose) {
                    i = close + 1;
                    matched = true;
                    break;
                }
                // Find matching closing tag
                std::string endTag = "</" + tag + ">";
                size_t endPos = output.find(endTag, close);
                if (endPos == std::string::npos)
                    break;
                i = endPos + endTag.size();
                matched = true;
                break;
            }
        }
        if (!matched)
            out += output[i++];
    }
    size_t start = out.find_first_not_of(" \t\n\r");
    size_t end = out.find_last_not_of(" \t\n\r");
    return (start == std::string::npos) ? ""
                                        : out.substr(start, end - start + 1);
}



// Chat message assembly for one runLoop iteration
// ═══════════════════════════════════════════════════════════════════════
// Prompt Building
// ═══════════════════════════════════════════════════════════════════════

ChatMessages Agent::buildChatPrompt(const AgentContext &ctx) const {
    ChatMessages msgs;
    msgs.push_back(ChatMessage::system(buildSystemPrompt(ctx)));
    // First iteration: current user request is a real user message.
    // Later iterations: system prompt already embeds the action/result
    // transcript, BUT many providers (opencode-go, some OpenRouter routes)
    // reject system-only payloads as "chat content is empty" / "No user
    // query found". Always send a non-empty user message.
    if (ctx.iteration <= 1) {
        std::string u = buildUserPrompt(ctx);
        if (u.find_first_not_of(" \t\n\r") == std::string::npos) {
            u = "(empty user input — continue from system context)";
        }
        msgs.push_back(ChatMessage::user(u));
    } else {
        // Carry the newest history tail so the provider sees real user-role
        // content without a vacuous "continue" one-liner.
        std::ostringstream cont;
        cont << "<harness kind=\"runtime\" code=\"continue\" iteration=\""
             << ctx.iteration << "\">\n"
             << "Prior actions/results are in the system transcript above.\n"
             << "Emit the next <action> batch, or <response final=\"true\">.\n"
             << "Do not re-emit completed action ids.\n";
        // Last few history lines (truncated) — proof of work for picky APIs.
        int n = static_cast<int>(history_.size());
        int from = std::max(0, n - 6);
        if (from < n) {
            cont << "\n--- recent history tail ---\n";
            for (int i = from; i < n; ++i) {
                const std::string& h = history_[static_cast<size_t>(i)];
                if (h.size() > 1200)
                    cont << h.substr(0, 1200) << "…\n";
                else
                    cont << h << "\n";
            }
        }
        cont << "</harness>";
        msgs.push_back(ChatMessage::user(cont.str()));
    }
    std::string dynamicTail = buildDynamicContextPrompt();
    if (!dynamicTail.empty()) {
        // Dynamic context is intentionally last for prompt-cache friendliness,
        // but it is runtime/system context, not another user request.
        msgs.push_back(ChatMessage::system(dynamicTail));
    }
    // Final guard: never ship a messages[] with zero non-empty user/assistant
    // content (opencode-go 400 chat content is empty).
    bool hasUserContent = false;
    for (const auto& m : msgs) {
        if (m.role == ChatRole::USER &&
            m.content.find_first_not_of(" \t\n\r") != std::string::npos) {
            hasUserContent = true;
            break;
        }
    }
    if (!hasUserContent) {
        msgs.push_back(ChatMessage::user(
            "<harness code=\"continue\">Continue. Emit action or final "
            "response.</harness>"));
    }
    return msgs;
}

int Agent::estimatedPromptTokens() const {
    // The footer calls this EVERY frame while a turn is live. estimateTokens
    // is a per-byte UTF-8 scan; full-SoT history on a long session is MBs,
    // so the scan was 3ms+ per frame at 2.4MB and scales linearly — the
    // long-session framerate killer. Cache keyed on (agent, entry count,
    // total bytes): every history mutation changes at least one (push/pop/
    // clear change count; compaction/tail rewrites change total bytes).
    // Same-length in-place rewrites would go stale — none exist; history is
    // append-mostly and compaction replaces with different-length summaries.
    // Single-slot thread_local: only the scene reads this, one agent/frame.
    // Lives here (not as Agent members) while agent.hpp carries operator WIP.
    thread_local const Agent* t_agent = nullptr;
    thread_local size_t t_count = 0;
    thread_local size_t t_bytes = 0;
    thread_local int t_tokens = 0;
    const size_t count = history_.size();
    size_t bytes = 0;
    for (const auto& h : history_) bytes += h.size();
    if (this != t_agent || count != t_count || bytes != t_bytes) {
        t_agent = this;
        t_count = count;
        t_bytes = bytes;
        t_tokens = static_cast<int>(compaction::estimateTokens(history_) + 4000);
    }
    return t_tokens;
}

bool Agent::applyCtxEconomyInPlace(int iteration, bool force,
                                   const std::string& sessionId) const {
    if (history_.empty())
        return false;
    const int userTurns = compaction::countUserTurns(history_);
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    bool any = false;
    auto run = [&](const CompactionConfig& cfg, const char* code) {
        if (!cfg.enabled)
            return;
        const size_t tokEst = compaction::estimateTokens(history_) + 4000;
        if (!force && !compaction::shouldTrigger(cfg, tokEst, userTurns,
                                                 lastCompactAtUserTurn_, nowMs,
                                                 lastCompactWallMs_))
            return;
        auto cr = compaction::compactHistory(history_, cfg);
        if (std::getenv("LEVIATHAN_DEBUG_COMPACT"))
            std::fprintf(stderr, "[compact-dbg] code=%s hist=%zu did=%d dropped=%d pending=%d\n", code, history_.size(), (int)cr.didCompact, cr.dropped, (int)cr.summaryPending);
        if (const char* dbgFile = std::getenv("LEVIATHAN_DEBUG_COMPACT_FILE")) {
            std::ofstream df(dbgFile, std::ios::app);
            df << code << " hist=" << history_.size() << " did=" << (int)cr.didCompact
               << " dropped=" << cr.dropped << " elided=" << cr.elidedLines
               << " archEn=" << (int)cfg.archiveEnabled << " sink=" << cfg.archiveSink
               << " prot=" << (int)cfg.protectSource
               << " defKeep=" << cfg.filter.defaultPolicy.keep               << "/" << cfg.filter.defaultPolicy.keepLast
               << " sampleKind=" << (history_.size() > 1 ? (int)compaction::classifyLine(history_[1]) : -1)
               << " sample=" << (history_.size() > 1 ? history_[1].substr(0, 50) : "?")
               << " sample2=" << (history_.size() > 2 ? history_[2].substr(0, 50) : "?")
               << " sid=" << sessionId << "\n";
        }
        if (!cr.didCompact)
            return;
        // A8 fail-closed: the archive must be durably written BEFORE the
        // history is replaced. Any failure aborts compaction entirely —
        // elision markers must never point at missing bodies.
            auto classJson = [](const std::map<std::string, int>& m) {
                std::string out = "{";
                bool first = true;
                for (const auto& [k, v] : m) {
                    if (!first) out += ",";
                    first = false;
                    out += "\"" + k + "\":" + std::to_string(v);
                }
                return out + "}";
            };
            auto recordJson = [&](const std::string& fileName) {
                std::ostringstream js;
                js << "{\"file\":\"" << fileName << "\",\"turn\":" << userTurns
                   << ",\"code\":\"" << code << "\",\"profile\":\"" << cfg.profile << "\""
                   << ",\"dropped\":" << cr.dropped << ",\"kept\":" << cr.kept
                   << ",\"bytes\":" << cr.archiveBody.size()
                   << ",\"tokens_before\":" << cr.tokensBefore
                   << ",\"tokens_after\":" << cr.tokensAfter
                   << ",\"duration_us\":" << cr.durationUs
                   << ",\"address\":\"ctx://" << sessionId << "/" << userTurns << "\""
                   << ",\"dropped_by_class\":" << classJson(cr.droppedByClass)
                   << ",\"elided_by_class\":" << classJson(cr.elidedByClass)
                   << ",\"intact_by_class\":" << classJson(cr.intactByClass) << "}";
                return js.str();
            };
        const bool archiveRequired =
            cfg.archiveEnabled && cfg.archiveSink != "none" &&
            (cr.dropped > 0 || cr.elidedLines > 0);
        bool archiveWritten = false;
        if (archiveRequired && sessionId.empty()) {
            // Fail closed (A8.4): never elide sources toward a missing archive.
            std::fprintf(stderr,
                         "[compact] archive required but no session id - "
                         "compaction ABORTED, history intact\n");
            return;
        }
        if (archiveRequired && !sessionId.empty()) {
            const char* ext = (cfg.archiveFormat == "jsonl") ? ".jsonl" : ".md";
            const std::string fileName =
                "t" + std::to_string(userTurns) + ext;
            const std::string dir =
                (session::leviathanDataRoot() / "compact" / sessionId).string();
            const std::string idxLine = recordJson(fileName);
            const bool bodyOk = !cr.archiveBody.empty();
            if (!bodyOk ||
                !compaction::writeArchiveAtomic(dir, fileName, cr.archiveBody,
                                                 idxLine)) {
                std::fprintf(stderr,
                             "[compact] archive write failed (%s/%s) - "
                             "compaction ABORTED, history intact\n",
                             dir.c_str(), fileName.c_str());
                return;
            }
            archiveWritten = true;
        } else if (archiveRequired && cr.archiveBody.empty()) {
            std::fprintf(stderr,
                         "[compact] dropped=%d but archive body empty - "
                         "compaction ABORTED, history intact\n",
                         cr.dropped);
            return;
        }
        history_ = std::move(cr.lines);
        lastCompactAtUserTurn_ = userTurns;
        lastCompactWallMs_ = nowMs;
        lastEconomyCode_ = code;
        lastCompactNote_ = buildCtxEconomyHarness(
            code, cr.dropped, cr.kept, compaction::estimateTokens(history_),
            config_.effectiveHistoryCap(), iteration,
            std::max(1, config_.iterationCap));
        // C1: append the machine-parseable context ledger (Chrome class).
        if (!cr.note.empty()) {
            std::string ledger = cr.note;
            if (archiveWritten) {
                // C2.2: advertise retrieval address inside the ledger.
                const std::string line =
                    "retrieve: context_peek ctx://" + sessionId + "/" +
                    std::to_string(userTurns) + "\n";
                const size_t close = ledger.rfind("</context_ledger>");
                if (close != std::string::npos)
                    ledger.insert(close, line);
                else
                    ledger += "\n" + line;
            }
            lastCompactNote_ += "\n" + ledger;
        }
        // C3: resolve the LLM summary placeholder (bounded, costed,
        // loud fallback to rules). Source lines never enter the slice.
        if (cr.summaryPending) {
            const int cap = std::max(64, std::min(4096, cfg.summarizeMaxTokens));
            std::string summ;
            bool llmOk = false;
            const char* llmFail = provider_ ? "llm empty" : "no provider";
            if (provider_ && !cr.summarySlice.empty()) {
                const int savedMax = provider_->getMaxTokens();
                const double savedTemp = provider_->getTemperature();
                try {
                    provider_->setMaxTokens(cap);
                    provider_->setTemperature(0.3);
                    ChatMessages msgs;
                    msgs.push_back(ChatMessage::system(
                        "You compress dropped conversation narrative for a coding-agent context budget. Preserve facts, names, numbers and decisions verbatim where possible. Output ONLY the summary as plain text, no preamble."));
                    msgs.push_back(ChatMessage::user(cr.summarySlice));
                    summ = provider_->generate(msgs);
                } catch (...) {
                    summ.clear();
                }
                provider_->setMaxTokens(savedMax);
                provider_->setTemperature(savedTemp);
                while (!summ.empty() &&
                       (summ.front() == ' ' || summ.front() == '\n' || summ.front() == '\r' || summ.front() == '\t'))
                    summ.erase(summ.begin());
                while (!summ.empty() &&
                       (summ.back() == ' ' || summ.back() == '\n' || summ.back() == '\r' || summ.back() == '\t'))
                    summ.pop_back();
                llmOk = !summ.empty();
            }
            const int narrDropped = [&]() {
                auto it = cr.droppedByClass.find("narrative");
                return it == cr.droppedByClass.end() ? 0 : it->second;
            }();
            for (auto& h : history_) {
                if (h == "Agent: [compact summary pending]") {
                    h = llmOk ? ("Agent: " + compaction::truncateBody(summ, cap * 4))
                              : ("Agent: [narrative dropped " +
                                 std::to_string(narrDropped) +
                                 " lines - see ledger/archive]");
                }
            }
            const std::string pending =
                "summarize: pending slice_tokens=" + std::to_string(cr.summarySliceTokens);
            const std::string done = llmOk
                ? ("summarize: llm in=" + std::to_string(cr.summarySliceTokens) +
                   " out=" + std::to_string((int)compaction::estimateTokens(summ)))
                : (std::string("summarize: fallback rules (") + llmFail + ")");
            if (auto pos = lastCompactNote_.find(pending); pos != std::string::npos)
                lastCompactNote_.replace(pos, pending.size(), done);
        }
        lastCompactUiPending_ = ctxEconomyUiLine(code, cr.dropped, cr.kept, (long long)cr.tokensBefore, (long long)cr.tokensAfter);
        // D1.1: archive-off runs still leave a structured record.
        if (!archiveWritten && !sessionId.empty()) {
            std::error_code recEc;
            const auto recDir = session::leviathanDataRoot() / "compact" / sessionId;
            std::filesystem::create_directories(recDir, recEc);
            if (!recEc) {
                std::ofstream rec(recDir / "records.jsonl", std::ios::binary | std::ios::app);
                if (rec) {
                    rec << recordJson("") << "\n";
                    rec.flush();
                    if (!rec)
                        std::fprintf(stderr, "[compact] record write failed (%s) - telemetry only\n", recDir.string().c_str());
                }
            }
        }
        lastCompactArchive_ = cr.archiveBody;
        any = true;
    };
    if (config_.trim.filterEnabled && config_.trim.enabled)
        run(compactionConfigFromTrim(config_.trim), "TRIM");
    if (config_.compaction.enabled)
        run(config_.compaction, "COMPACT");
    return any;
}

void Agent::compactHistoryInPlaceIfConfigured() {
    applyCtxEconomyInPlace(0, /*force=*/true, lastSessionId_);
}

}  // namespace leviathan
