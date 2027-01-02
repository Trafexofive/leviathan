// ─────────────────────────────────────────────────────────────────────────────
// Workflow Engine — loads manifest YAML, EXECUTES steps as a runtime sequence.
// Now delegates to sovereign Workflow objects (src/workflows/workflow.hpp).
// ─────────────────────────────────────────────────────────────────────────────
#pragma once
#include <json/json.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../manifest/yaml_json.hpp"
#include "workflow.hpp"

namespace leviathan::workflows {

namespace fs = std::filesystem;

// ═══════════════════════════════════════════════════════════════════════════
// ═══════════════════════════════════════════════════════════════════════════
// SchemaValidator — slice 1: minimal JSON Schema validator
//
// Supports: type, required, properties, items, enum.
// Does NOT support: $ref, allOf, oneOf, anyOf, pattern, format, etc.
// Add features incrementally as needed.
// ═══════════════════════════════════════════════════════════════════════════
struct ValidationError {
    std::string path;     // e.g. "input.environment"
    std::string message;  // e.g. "must be one of [staging, production]"
};

class SchemaValidator {
   public:
    // Validate `value` against `schema`. Returns empty vector on success.
    static std::vector<ValidationError> validate(const Json::Value& value,
                                                  const Json::Value& schema,
                                                  const std::string& basePath = "") {
        std::vector<ValidationError> errors;
        validateInto(value, schema, basePath, errors);
        return errors;
    }

   private:
    static void validateInto(const Json::Value& v, const Json::Value& s,
                              const std::string& p, std::vector<ValidationError>& e) {
        if (s.isNull() || !s.isObject())
            return;

        if (s.isMember("type")) {
            std::string expected = s["type"].asString();
            if (!typeMatches(v, expected))
                e.push_back({p, "expected type " + expected});
        }

        if (s.isMember("enum") && s["enum"].isArray()) {
            bool found = false;
            for (const auto& opt : s["enum"]) {
                if (v == opt) { found = true; break; }
            }
            if (!found) {
                std::string opts;
                for (Json::ArrayIndex i = 0; i < s["enum"].size(); i++) {
                    if (i) opts += ", ";
                    opts += s["enum"][i].asString();
                }
                e.push_back({p, "must be one of [" + opts + "]"});
            }
        }

        if (v.isObject() && s.isMember("required") && s["required"].isArray()) {
            for (const auto& req : s["required"]) {
                std::string key = req.asString();
                if (!v.isMember(key))
                    e.push_back({p.empty() ? key : p + "." + key, "is required"});
            }
        }

        if (v.isObject() && s.isMember("properties") && s["properties"].isObject()) {
            for (const auto& key : v.getMemberNames()) {
                if (s["properties"].isMember(key))
                    validateInto(v[key], s["properties"][key],
                                  p.empty() ? key : p + "." + key, e);
            }
        }

        if (v.isArray() && s.isMember("items") && s["items"].isObject()) {
            for (Json::ArrayIndex i = 0; i < v.size(); i++) {
                validateInto(v[i], s["items"],
                              p + "[" + std::to_string(i) + "]", e);
            }
        }
    }

    static bool typeMatches(const Json::Value& v, const std::string& t) {
        if (t == "object") return v.isObject();
        if (t == "array") return v.isArray();
        if (t == "string") return v.isString();
        if (t == "number") return v.isNumeric() && !v.isBool();
        if (t == "integer") return v.isIntegral() && !v.isBool();
        if (t == "boolean") return v.isBool();
        if (t == "null") return v.isNull();
        return true;
    }
};

// ═══════════════════════════════════════════════════════════════════════════
// WorkflowEngine — orchestrates Workflow objects, parses YAML, executes steps
// ═══════════════════════════════════════════════════════════════════════════
class WorkflowEngine {
   public:
    static WorkflowEngine& instance() {
        static WorkflowEngine e;
        return e;
    }

    // ── Load workflow manifest from YAML path ──
    // Read a workflow manifest from disk again. Returns the fresh definition; the
    // old one is kept, because another session may be running it.
    Workflow& reload(const std::string& path) {
        std::lock_guard<std::recursive_mutex> lock(cacheMu_);
        if (auto old = manifestCache_.extract(path)) retired_.push_back(std::move(old));
        return load(path);
    }

    Workflow& load(const std::string& path) {
        std::lock_guard<std::recursive_mutex> lock(cacheMu_);
        // Check cache first
        auto cacheIt = manifestCache_.find(path);
        if (cacheIt != manifestCache_.end())
            return cacheIt->second;

        WorkflowManifest wf;
        std::ifstream f(path);
        if (!f) {
            static Workflow empty;
            return empty;
        }

        std::string yaml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto root = ManifestYaml::parse(yaml);
        wf.name = ManifestYaml::get(root, "name");
        wf.version = ManifestYaml::get(root, "version");
        wf.summary = ManifestYaml::get(root, "summary");
        wf.description = ManifestYaml::get(root, "description");

        auto* stepsNode = ManifestYaml::find(root, "steps");
        if (stepsNode)
            for (auto& step : stepsNode->children)
                wf.steps.push_back(parseStep(step));

        // Slice 1: input/output schemas
        wf.inputSchema = parseYamlValue(ManifestYaml::find(root, "input_schema"));
        wf.outputSchema = parseYamlValue(ManifestYaml::find(root, "output_schema"));

        // Slice 13: inheritance
        wf.extends = ManifestYaml::get(root, "extends");

        // Slice 10: auto-checkpoint
        std::string ac = ManifestYaml::get(root, "auto_checkpoint");
        wf.autoCheckpoint = (ac == "true" || ac == "1" || ac == "yes");

        // Slice 9: feed triggers (top-level)
        auto* triggersNode = ManifestYaml::find(root, "triggers");
        if (triggersNode)
            for (auto& t : triggersNode->children)
                if (!t.value.empty())
                    wf.triggers.push_back(t.value);

        auto* importNode = ManifestYaml::find(root, "import");
        if (importNode) {
            auto* toolsNode = ManifestYaml::find(*importNode, "tools");
            if (toolsNode)
                for (auto& t : toolsNode->children)
                    if (!t.value.empty())
                        wf.importTools.push_back(t.value);
            auto* relicsNode = ManifestYaml::find(*importNode, "relics");
            if (relicsNode)
                for (auto& r : relicsNode->children)
                    if (!r.value.empty())
                        wf.importRelics.push_back(r.value);
        }
        auto* tagsNode = ManifestYaml::find(root, "tags");
        if (tagsNode)
            for (auto& t : tagsNode->children)
                if (!t.value.empty())
                    wf.tags.push_back(t.value);

        manifestCache_.emplace(path, Workflow(wf));
        nameIndex_[wf.name] = path;

        // Slice 13: resolve extends (workflow inheritance).
        // If wf.extends is set, the parent workflow is loaded and its steps
        // are prepended to this workflow's steps. Tags and import lists are
        // inherited; this workflow's own fields override.
        if (!wf.extends.empty()) {
            auto parentIt = nameIndex_.find(wf.extends);
            if (parentIt != nameIndex_.end()) {
                WorkflowManifest parent = manifestCache_.at(parentIt->second).manifest();
                // Prepend parent steps, then add child steps.
                std::vector<WorkflowStep> merged;
                merged.insert(merged.end(), parent.steps.begin(), parent.steps.end());
                merged.insert(merged.end(), wf.steps.begin(), wf.steps.end());
                wf.steps = std::move(merged);
                // Inherit tags and imports if child didn't set them
                if (wf.tags.empty()) wf.tags = parent.tags;
                if (wf.importTools.empty()) wf.importTools = parent.importTools;
                if (wf.importRelics.empty()) wf.importRelics = parent.importRelics;
                // Update the cached manifest with the merged version
                manifestCache_.at(path) = Workflow(wf);
            }
        }

        return manifestCache_.at(path);
    }

    // ── Execute a loaded workflow ──
    WorkflowResult execute(const WorkflowManifest& wf, const WorkflowRuntime& rt,
                           const Json::Value& givenParams = Json::Value()) {
        Json::Value inputParams = givenParams;
        applyDefaults(inputParams, wf.inputSchema);
        WorkflowResult result;
        result.workflowName = wf.name;
        result.success = true;

        // Slice 1: input schema validation
        if (!wf.inputSchema.isNull() && wf.inputSchema.isObject()) {
            auto errs = SchemaValidator::validate(inputParams, wf.inputSchema, "input");
            if (!errs.empty()) {
                result.success = false;
                for (auto& e : errs)
                    result.diagnostics.push_back("input schema: " + e.path + " " + e.message);
                result.error = "input validation failed (" + std::to_string(errs.size()) + " errors)";
                return result;
            }
        }

        auto t0 = std::chrono::steady_clock::now();

        // Symbol table: step_id → result JSON (populated as steps execute)
        std::map<std::string, Json::Value> symbols;

        // Seed with any input params under "input" key
        if (!inputParams.isNull() && !inputParams.empty()) {
            symbols["input"] = inputParams;
        }

        auto emitProgress = [&](const WorkflowStep& step, StepProgress::Phase phase,
                                double ms = 0.0, const std::string& summary = {},
                                const std::string& error = {}) {
            if (!rt.onProgress) return;
            StepProgress p;
            p.id = step.id;
            p.type = step.type;
            p.phase = phase;
            p.elapsedMs = ms;
            p.summary = summary;
            p.error = error;
            rt.onProgress(p);
        };

        bool returned = false;  // a return step, at any depth, ends the run

        std::function<bool(const std::vector<WorkflowStep>&, WorkflowResult&)> execSteps;
        execSteps = [&](const std::vector<WorkflowStep>& steps, WorkflowResult& res) -> bool {
            for (auto& step : steps) {
                if (returned)
                    return true;
                if (rt.shouldCancel && rt.shouldCancel()) {
                    res.success = false;
                    res.error = "cancelled";
                    return false;
                }

                // Slice 11: per-step timing
                auto stepStart = std::chrono::steady_clock::now();
                bool stepOk = true;
                bool stepSkipped = false;
                emitProgress(step, StepProgress::Phase::Enter);

                auto stepElapsedMs = [&]() -> double {
                    return std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - stepStart)
                               .count() /
                           1000.0;
                };
                auto recordMetric = [&](bool ok) {
                    WorkflowResult::StepMetric m;
                    m.id = step.id;
                    m.type = step.type;
                    m.elapsedMs = stepElapsedMs();
                    m.success = ok;
                    res.stepMetrics.push_back(m);
                    return m.elapsedMs;
                };
                auto abortStep = [&](const std::string& err) -> bool {
                    double ms = recordMetric(false);
                    emitProgress(step, StepProgress::Phase::Fail, ms, {}, err);
                    res.success = false;
                    res.error = err;
                    return false;
                };
                auto skipRest = [&](const std::string& diag) {
                    if (!diag.empty()) res.diagnostics.push_back(diag);
                    double ms = recordMetric(false);
                    emitProgress(step, StepProgress::Phase::Skip, ms);
                };

                // Resolve params against current symbol table
                Json::Value resolvedParams = resolveParams(step.params, symbols);

                // Slice 1: per-step params schema validation
                if (!step.paramsSchema.isNull() && step.paramsSchema.isObject()) {
                    auto errs = SchemaValidator::validate(resolvedParams, step.paramsSchema, step.id);
                    if (!errs.empty()) {
                        for (auto& e : errs)
                            res.diagnostics.push_back("step " + step.id + " params: " + e.path + " " + e.message);
                        if (step.onError == "abort") {
                            return abortStep("step " + step.id + " params validation failed");
                        }
                    }
                }

                if (step.type == "tool") {
                    auto out = executeToolStep(step, resolvedParams, rt, symbols);
                    // A failed step still answers: later steps and the caller
                    // can read what it said.
                    if (symbols.count(step.id)) {
                        res.outputs[step.id] = symbols[step.id];
                        res.stepIds.push_back(step.id);
                        res.stepOutputs.push_back(symbols[step.id]);
                    }
                    if (!out.success) {
                        if (step.onError == "abort")
                            return abortStep(out.error);
                        if (step.onError == "skip") {
                            skipRest("step " + step.id + " failed: " + out.error);
                            continue;
                        }
                        stepOk = false;
                        res.diagnostics.push_back("step " + step.id + " failed: " + out.error);
                    }
                } else if (step.type == "agent") {
                    auto out = executeAgentStep(step, resolvedParams, rt, symbols);
                    // A failed step still answers: later steps and the caller
                    // can read what it said.
                    if (symbols.count(step.id)) {
                        res.outputs[step.id] = symbols[step.id];
                        res.stepIds.push_back(step.id);
                        res.stepOutputs.push_back(symbols[step.id]);
                    }
                    if (!out.success) {
                        if (step.onError == "abort")
                            return abortStep(out.error);
                        if (step.onError == "skip") {
                            skipRest("step " + step.id + " failed: " + out.error);
                            continue;
                        }
                        stepOk = false;
                        res.diagnostics.push_back("step " + step.id + " failed: " + out.error);
                    }
                } else if (step.type == "condition") {
                    bool condMet = evalCondition(step.condition, symbols);
                    if (condMet && !step.thenSteps.empty()) {
                        if (!execSteps(step.thenSteps, res))
                            return abortStep(res.error.empty() ? "condition branch failed" : res.error);
                    } else if (!condMet && !step.elseSteps.empty()) {
                        if (!execSteps(step.elseSteps, res))
                            return abortStep(res.error.empty() ? "condition branch failed" : res.error);
                    }
                } else if (step.type == "parallel") {
                    auto out = executeParallelSteps(step.steps, rt, symbols);
                    Json::Value combined;
                    for (auto& [id, v] : out) {
                        symbols[id] = v;
                        combined[id] = v;
                    }
                    symbols[step.id] = combined;
                    res.outputs[step.id] = combined;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(combined);
                } else if (step.type == "workflow") {
                    if (rt.executeWorkflow) {
                        auto subResult = rt.executeWorkflow(step.workflow, resolvedParams);
                        Json::Value wfVal;
                        wfVal["success"] = subResult.success;
                        wfVal["outputs"] = Json::Value(Json::objectValue);
                        for (auto& [k, v] : subResult.outputs)
                            wfVal["outputs"][k] = v;
                        symbols[step.id] = wfVal;
                        res.outputs[step.id] = wfVal;
                        res.stepIds.push_back(step.id);
                        res.stepOutputs.push_back(wfVal);
                        if (!subResult.success && step.onError == "abort")
                            return abortStep(subResult.error.empty() ? "sub-workflow failed"
                                                                     : subResult.error);
                    }
                } else if (step.type == "loop") {
                    // Runs the body until the condition holds, or max_iterations
                    // times when there is none.
                    bool met = step.condition.empty();
                    for (int iter = 0; iter < step.maxIterations && !returned; iter++) {
                        if (rt.shouldCancel && rt.shouldCancel())
                            break;  // reported at the next step
                        if (!step.condition.empty() && evalCondition(step.condition, symbols)) {
                            met = true;
                            break;
                        }
                        if (!execSteps(step.body, res))
                            return abortStep(res.error.empty() ? "loop body failed" : res.error);
                    }
                    if (!met && !returned && !evalCondition(step.condition, symbols)) {
                        const std::string why = "loop " + step.id + " stopped after " +
                                                std::to_string(step.maxIterations) +
                                                " rounds and its condition never held";
                        if (step.onError == "abort")
                            return abortStep(why);
                        stepOk = false;
                        res.diagnostics.push_back(why);
                    }
                }
                else if (step.type == "human") {
                    Json::Value promptParams;
                    promptParams["prompt"] = resolveString(step.prompt, symbols);
                    promptParams["default"] = step.defaultValue;
                    promptParams["timeout_sec"] = step.humanTimeoutSec;
                    Json::Value response;
                    if (rt.executeHuman)
                        response = rt.executeHuman(step.id, promptParams);
                    else
                        response = step.defaultValue;
                    if (!step.responseVar.empty())
                        symbols[step.responseVar] = response;
                    symbols[step.id] = response;
                    res.outputs[step.id] = response;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(response);
                }
                else if (step.type == "relic") {
                    Json::Value out;
                    if (rt.executeRelic)
                        out = rt.executeRelic(step.relic, step.action, resolvedParams);
                    symbols[step.id] = out;
                    res.outputs[step.id] = out;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(out);
                    if (!out.isObject() || !out.get("success", false).asBool()) {
                        if (step.onError == "abort")
                            return abortStep("relic " + step.relic + "." + step.action + " failed");
                        stepOk = false;
                        res.diagnostics.push_back("step " + step.id + " relic failed");
                    }
                }
                else if (step.type == "feed") {
                    Json::Value out;
                    if (rt.executeFeed)
                        out = rt.executeFeed(step.feed, resolvedParams);
                    else
                        out = Json::Value(Json::objectValue);
                    symbols[step.id] = out;
                    res.outputs[step.id] = out;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(out);
                }
                else if (step.type == "emit") {
                    Json::Value resolvedPayload = resolveJsonDeep(step.emitPayload, symbols);
                    Json::Value event;
                    event["event"] = step.emitEvent;
                    event["payload"] = resolvedPayload;
                    if (rt.executeEmit)
                        rt.executeEmit(step.emitEvent, resolvedPayload);
                    symbols[step.id] = event;
                    res.outputs[step.id] = event;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(event);
                }
                else if (step.type == "map" || step.type == "reduce") {
                    // Runs every step of the body for each element. The last
                    // step's answer is the element's result (map) or the new
                    // accumulator (reduce).
                    const bool reduce = step.type == "reduce";
                    Json::Value list = resolveJsonDeep(step.over, symbols);
                    if (const Json::Value* named = list.isString() ? lookup(list.asString(), symbols) : nullptr)
                        list = *named;
                    if (!list.isArray()) {
                        const std::string why = step.type + " " + step.id + ": over is not a list";
                        if (step.onError == "abort")
                            return abortStep(why);
                        skipRest(why);
                        continue;
                    }
                    Json::Value acc = reduce ? Json::Value(step.initial) : Json::Value(Json::arrayValue);
                    for (const auto& element : list) {
                        if (step.steps.empty())
                            break;
                        if (reduce)
                            symbols[step.accVar] = acc;
                        symbols[step.asVar] = element;
                        if (!execSteps(step.steps, res))
                            return abortStep(res.error.empty() ? step.type + " body failed" : res.error);
                        auto last = symbols.find(step.steps.back().id);
                        if (last == symbols.end())
                            continue;
                        if (reduce)
                            acc = last->second;
                        else
                            acc.append(last->second);
                    }
                    symbols[step.id] = acc;
                    res.outputs[step.id] = acc;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(acc);
                }
                else if (step.type == "switch") {
                    std::string sw = resolveString(step.switchOn, symbols);
                    bool matched = false;
                    for (auto& [val, stSteps] : step.switchCases) {
                        if (val == sw) {
                            matched = true;
                            if (!execSteps(stSteps, res))
                                return abortStep(res.error.empty() ? "switch case failed" : res.error);
                            break;
                        }
                    }
                    if (!matched && !step.switchDefault.empty()) {
                        if (!execSteps(step.switchDefault, res))
                            return abortStep(res.error.empty() ? "switch default failed" : res.error);
                    }
                    Json::Value empty(Json::objectValue);
                    symbols[step.id] = empty;
                    res.outputs[step.id] = empty;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(empty);
                }
                else if (step.type == "checkpoint") {
                    Json::Value ckpt;
                    ckpt["id"] = step.id;
                    ckpt["message"] = resolveString(step.checkpointMessage, symbols);
                    ckpt["state"] = resolveJsonDeep(step.checkpointState, symbols);
                    if (rt.executeCheckpoint)
                        rt.executeCheckpoint(step.id, ckpt);
                    symbols[step.id] = ckpt;
                    res.outputs[step.id] = ckpt;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(ckpt);
                }
                else if (step.type == "return") {
                    Json::Value rv = resolveJsonDeep(step.returnValue, symbols);
                    symbols[step.id] = rv;
                    res.outputs[step.id] = rv;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(rv);
                    res.success = true;
                    res.returned = rv;
                    returned = true;
                    {
                        double ms = recordMetric(true);
                        emitProgress(step, StepProgress::Phase::Ok, ms);
                    }
                    return true;
                }
                else if (step.type == "try_catch") {
                    bool caught = false;
                    if (!execSteps(step.tryBody, res)) {
                        // Body aborted — catch recovers unless catch also fails.
                        caught = true;
                        res.success = true;
                        res.error.clear();
                        if (!execSteps(step.catchBody, res))
                            return abortStep(res.error.empty() ? "catch body failed" : res.error);
                    }
                    if (!step.finallyBody.empty()) {
                        const bool wasReturned = std::exchange(returned, false);
                        struct Restore {
                            bool& r; bool was;
                            ~Restore() { r = r || was; }
                        } restore{returned, wasReturned};
                        if (!execSteps(step.finallyBody, res))
                            return abortStep(res.error.empty() ? "finally body failed" : res.error);
                    }
                    Json::Value tc;
                    tc["caught"] = caught;
                    symbols[step.id] = tc;
                    res.outputs[step.id] = tc;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(tc);
                }
                else if (step.type == "parallel_race") {
                    Json::Value out(Json::objectValue);
                    if (rt.executeParallelRace)
                        out = rt.executeParallelRace(step.steps, symbols);
                    else {
                        auto p = executeParallelSteps(step.steps, rt, symbols);
                        for (auto& [k, v] : p) out[k] = v;
                    }
                    symbols[step.id] = out;
                    res.outputs[step.id] = out;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(out);
                }
                else if (step.type == "parallel_join") {
                    auto outMap = executeParallelSteps(step.steps, rt, symbols);
                    Json::Value out(Json::objectValue);
                    bool anyFailed = false;
                    for (auto& [id, v] : outMap) {
                        out[id] = v;
                        if (v.isObject() && v.isMember("success") && !v["success"].asBool())
                            anyFailed = true;
                    }
                    if (anyFailed && step.onError == "abort")
                        return abortStep("parallel_join " + step.id + " had failures");
                    symbols[step.id] = out;
                    res.outputs[step.id] = out;
                    res.stepIds.push_back(step.id);
                    res.stepOutputs.push_back(out);
                }
                // Slice 11: record per-step metric + UI progress
                auto stepEnd = std::chrono::steady_clock::now();
                WorkflowResult::StepMetric m;
                m.id = step.id;
                m.type = step.type;
                m.elapsedMs = std::chrono::duration_cast<std::chrono::microseconds>(stepEnd - stepStart).count() / 1000.0;
                m.success = stepOk && !stepSkipped;
                res.stepMetrics.push_back(m);
                if (stepSkipped)
                    emitProgress(step, StepProgress::Phase::Skip, m.elapsedMs);
                else if (!stepOk)
                    emitProgress(step, StepProgress::Phase::Fail, m.elapsedMs, {}, res.error);
                else
                    emitProgress(step, StepProgress::Phase::Ok, m.elapsedMs);
            }
            return true;
        };

        execSteps(wf.steps, result);

        auto t1 = std::chrono::steady_clock::now();
        result.elapsedMs =
            std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() / 1000.0;

        return result;
    }

    // ── Execute by Workflow object (convenience) ──
    WorkflowResult execute(const Workflow& workflow, const WorkflowRuntime& rt,
                           const Json::Value& params = Json::Value()) {
        return execute(workflow.manifest(), rt, params);
    }

    // ── Cache access ──
    WorkflowManifest getCached(const std::string& pathOrName) {
        std::lock_guard<std::recursive_mutex> lock(cacheMu_);
        // Try exact path match first
        auto it = manifestCache_.find(pathOrName);
        if (it != manifestCache_.end())
            return it->second.manifest();
        // Try name-based lookup (for dispatch by workflow name)
        auto nameIt = nameIndex_.find(pathOrName);
        if (nameIt != nameIndex_.end()) {
            auto cacheIt = manifestCache_.find(nameIt->second);
            if (cacheIt != manifestCache_.end())
                return cacheIt->second.manifest();
        }
        return WorkflowManifest{};
    }

    /// Get the Workflow object by path or name
    const Workflow* findWorkflow(const std::string& pathOrName) {
        std::lock_guard<std::recursive_mutex> lock(cacheMu_);
        auto it = manifestCache_.find(pathOrName);
        if (it != manifestCache_.end())
            return &it->second;
        auto nameIt = nameIndex_.find(pathOrName);
        if (nameIt != nameIndex_.end()) {
            auto cacheIt = manifestCache_.find(nameIt->second);
            if (cacheIt != manifestCache_.end())
                return &cacheIt->second;
        }
        return nullptr;
    }

    /// List cached workflow names
    std::vector<std::string> listWorkflows() const {
        std::vector<std::string> names;
        std::lock_guard<std::recursive_mutex> lock(cacheMu_);
        for (const auto& [path, wf] : manifestCache_)
            names.push_back(wf.name());
        return names;
    }

    // ── Convenience: execute by name (load + run) ──
    WorkflowResult run(const std::string& nameOrPath, const WorkflowRuntime& rt,
                       const Json::Value& params = Json::Value()) {
        WorkflowManifest wf = getCached(nameOrPath);
        if (wf.name.empty()) {
            // Try to load from filesystem
            if (fs::exists(nameOrPath)) {
                auto& loaded = load(nameOrPath);
                if (loaded.isValid()) {
                    return execute(loaded.manifest(), rt, params);
                }
            }
            WorkflowResult r;
            r.success = false;
            r.error = "Workflow not found: " + nameOrPath;
            return r;
        }
        return execute(wf, rt, params);
    }

    // ── Convert workflow to XML for prompt injection ──
    std::string toXml(const WorkflowManifest& wf) {
        return Workflow(wf).toXml();
    }

   private:
    struct StepOutcome {
        bool success = false;
        std::string error;
    };

    using Symbols = std::map<std::string, Json::Value>;

    // ── References: ${step}, ${step.field}, ${step.list.0.name} ──
    static const std::regex& refRe() {
        static const std::regex re(R"(\$\{([A-Za-z_][\w-]*(?:\.[\w-]+)*)\})");
        return re;
    }

    // The value a dotted path names, or nullptr. A step that failed still has one.
    static const Json::Value* lookup(const std::string& path, const Symbols& symbols) {
        std::istringstream parts(path);
        std::string part;
        std::getline(parts, part, '.');
        auto it = symbols.find(part);
        if (it == symbols.end())
            return nullptr;
        const Json::Value* v = &it->second;
        while (std::getline(parts, part, '.')) {
            if (v->isObject() && v->isMember(part)) {
                v = &(*v)[part];
            } else if (v->isArray() && part.size() < 9 &&
                       part.find_first_not_of("0123456789") == std::string::npos &&
                       (Json::ArrayIndex)std::stoul(part) < v->size()) {
                v = &(*v)[(Json::ArrayIndex)std::stoul(part)];
            } else {
                return nullptr;
            }
        }
        return v;
    }

    static std::string toText(const Json::Value& v) {
        if (v.isString())
            return v.asString();
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        w["emitUTF8"] = true;
        return Json::writeString(w, v);
    }

    static std::string resolveString(const std::string& s, const Symbols& symbols) {
        std::string out;
        auto at = s.cbegin();
        for (std::smatch m; std::regex_search(at, s.cend(), m, refRe()); at = m.suffix().first) {
            out += m.prefix();
            const Json::Value* v = lookup(m[1], symbols);
            // ${HOME} in a command is the shell's, not ours.
            const std::string path = m[1];
            const bool foreign = path.find('.') == std::string::npos && !symbols.count(path);
            out += v ? toText(*v) : foreign ? m[0].str() : "null";
        }
        return out.append(at, s.cend());
    }

    // Resolve the references in any JSON value. A string that is one reference
    // takes the value itself, with its type; one that reads as JSON after
    // resolution is parsed.
    static Json::Value resolveJsonDeep(const Json::Value& v, const Symbols& symbols) {
        if (v.isString()) {
            const std::string s = v.asString();
            std::smatch m;
            if (std::regex_match(s, m, refRe())) {
                const Json::Value* found = lookup(m[1], symbols);
                if (found && !found->isString())
                    return *found;
            }
            std::string expanded = resolveString(s, symbols);
            if (!expanded.empty() && (expanded.front() == '{' || expanded.front() == '[')) {
                Json::Value parsed;
                Json::CharReaderBuilder r;
                std::string errs;
                std::istringstream ss(expanded);
                if (Json::parseFromStream(r, ss, &parsed, &errs))
                    return parsed;
            }
            return expanded;
        }
        if (v.isObject()) {
            Json::Value out(Json::objectValue);
            for (const auto& k : v.getMemberNames())
                out[k] = resolveJsonDeep(v[k], symbols);
            return out;
        }
        if (v.isArray()) {
            Json::Value out(Json::arrayValue);
            for (const auto& e : v)
                out.append(resolveJsonDeep(e, symbols));
            return out;
        }
        return v;
    }

    static Json::Value resolveParams(const Json::Value& params, const Symbols& symbols) {
        return resolveJsonDeep(params, symbols);
    }

    // Fill in the `default` of every property the caller left out.
    static void applyDefaults(Json::Value& v, const Json::Value& schema) {
        if (!schema.isObject() || !schema["properties"].isObject())
            return;
        if (v.isNull())
            v = Json::Value(Json::objectValue);
        if (!v.isObject())
            return;
        for (const auto& k : schema["properties"].getMemberNames()) {
            const Json::Value& p = schema["properties"][k];
            if (!p.isObject())
                continue;
            if (!v.isMember(k) && p.isMember("default"))
                v[k] = p["default"];
            else if (v.isMember(k) && v[k].isObject())
                applyDefaults(v[k], p);
        }
    }

    // ── Execute a single tool step ──
    StepOutcome executeToolStep(const WorkflowStep& step, const Json::Value& params,
                                const WorkflowRuntime& rt,
                                std::map<std::string, Json::Value>& symbols) {
        int attempts = 1 + step.maxRetries;
        StepOutcome out;
        symbols.erase(step.id);
        for (int attempt = 0; attempt < attempts; attempt++) {
            if (!rt.executeTool) {
                out.error = "no tool executor configured";
                return out;
            }
            Json::Value result = rt.executeTool(step.tool, params);
            bool ok = result.get("success", false).asBool();
            symbols[step.id] = result;

            if (ok) {
                out.success = true;
                return out;
            }

            out.error = result.get("error", "").asString();
            if (out.error.empty())
                out.error = step.tool + " failed";
        }
        return out;
    }

    // ── Execute a single agent step ──
    // Read an optional bool field from a JSON params blob, defaulting to
    // false. Accepts `true`/`false` strings and real booleans.
    static bool readBoolParam(const Json::Value& params, const std::string& key) {
        if (!params.isMember(key))
            return false;
        const auto& v = params[key];
        if (v.isBool())
            return v.asBool();
        if (v.isString()) {
            const auto& s = v.asString();
            return s == "true" || s == "1" || s == "yes";
        }
        return false;
    }

    // Build a WorkflowAgentInvocation from a step's resolved params. The
    // instruction field falls back to "query" or "Execute task" so existing
    // step definitions keep working.
    static WorkflowAgentInvocation makeAgentInvocation(const std::string& name,
                                                        const Json::Value& params) {
        WorkflowAgentInvocation inv;
        inv.name = name;
        if (params.isMember("instruction") && params["instruction"].isString())
            inv.instruction = params["instruction"].asString();
        else if (params.isMember("query") && params["query"].isString())
            inv.instruction = params["query"].asString();
        else
            inv.instruction = "Execute task";
        inv.ephemeral = readBoolParam(params, "ephemeral");
        inv.dumpContext = readBoolParam(params, "dump_context");
        return inv;
    }

    StepOutcome executeAgentStep(const WorkflowStep& step, const Json::Value& params,
                                 const WorkflowRuntime& rt,
                                 std::map<std::string, Json::Value>& symbols) {
        int attempts = 1 + step.maxRetries;
        StepOutcome out;
        symbols.erase(step.id);
        for (int attempt = 0; attempt < attempts; attempt++) {
            if (!rt.executeAgent) {
                out.error = "no agent executor configured";
                return out;
            }
            WorkflowAgentInvocation inv = makeAgentInvocation(step.agent, params);
            Json::Value result = rt.executeAgent(inv);
            bool ok = result.get("success", false).asBool();
            symbols[step.id] = result;

            if (ok) {
                out.success = true;
                return out;
            }

            out.error = result.get("error", "").asString();
            if (out.error.empty())
                out.error = step.agent + " failed";
        }
        return out;
    }

    // ── Execute steps in parallel ──
    std::map<std::string, Json::Value> executeParallelSteps(
        const std::vector<WorkflowStep>& steps, const WorkflowRuntime& rt,
        std::map<std::string, Json::Value>& symbols) {
        std::map<std::string, Json::Value> results;
        std::vector<std::future<std::pair<std::string, Json::Value>>> futures;

        // Symbols is captured by value (a const copy) so parallel tasks
        // can read it without contending on the parent's map. Writes to
        // symbols happen only after every future has completed and the
        // results have been collected into the local `results` map.
        for (auto& step : steps) {
            futures.push_back(std::async(std::launch::async, [&rt, step, symbols]() {
                Json::Value resolved = resolveParams(step.params, symbols);
                if (step.type == "tool" && rt.executeTool)
                    return std::make_pair(step.id, rt.executeTool(step.tool, resolved));
                if (step.type == "agent" && rt.executeAgent)
                    return std::make_pair(step.id, rt.executeAgent(makeAgentInvocation(step.agent, resolved)));
                if (step.type == "relic" && rt.executeRelic)
                    return std::make_pair(step.id, rt.executeRelic(step.relic, step.action, resolved));
                if (step.type == "feed" && rt.executeFeed)
                    return std::make_pair(step.id, rt.executeFeed(step.feed, resolved));
                Json::Value err;
                err["success"] = false;
                err["error"] = "parallel cannot run a step of type " + step.type;
                return std::make_pair(step.id, err);
            }));
        }

        for (auto& f : futures) {
            auto [id, result] = f.get();
            results[id] = result;
        }
        return results;
    }

    // ── Conditions ──
    // `a == b`, != < <= > >=, joined by && and ||, with ! in front of a single
    // term. A term is ${ref}, a bare step.field, 'text', a number or a bare
    // word. References are looked up here and never pasted into the expression,
    // so a value cannot change what the condition means.
    static bool evalCondition(const std::string& condition, const Symbols& symbols) {
        for (const auto& any : splitOutside(condition, "||")) {
            bool all = true;
            for (const auto& term : splitOutside(any, "&&"))
                all = all && evalTerm(term, symbols);
            if (all)
                return true;
        }
        return false;
    }

    static std::string trim(const std::string& s) {
        size_t a = s.find_first_not_of(" \t\n");
        return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\n") - a + 1);
    }

    static size_t findOutside(const std::string& s, const std::string& what, size_t from = 0) {
        char quote = 0;
        for (size_t i = from; i < s.size(); ++i) {
            if (quote)
                quote = s[i] == quote ? 0 : quote;
            else if (s[i] == '"' || s[i] == '\'')
                quote = s[i];
            else if (s.compare(i, what.size(), what) == 0)
                return i;
        }
        return std::string::npos;
    }

    static std::vector<std::string> splitOutside(const std::string& s, const std::string& by) {
        std::vector<std::string> out;
        size_t from = 0;
        for (size_t at; (at = findOutside(s, by, from)) != std::string::npos; from = at + by.size())
            out.push_back(s.substr(from, at - from));
        out.push_back(s.substr(from));
        return out;
    }

    static Json::Value operand(const std::string& raw, const Symbols& symbols, bool left) {
        const std::string t = trim(raw);
        std::smatch m;
        if (std::regex_match(t, m, refRe())) {
            const Json::Value* v = lookup(m[1], symbols);
            return v ? *v : Json::Value();
        }
        if (t.size() >= 2 && t.front() == t.back() && (t.front() == '"' || t.front() == '\''))
            return resolveString(t.substr(1, t.size() - 2), symbols);
        if (const Json::Value* v = left ? lookup(t, symbols) : nullptr)
            return *v;
        return yamlScalarToJson(resolveString(t, symbols));
    }

    static bool number(const Json::Value& v, double& out) {
        if (v.isNumeric() && !v.isBool()) {
            out = v.asDouble();
            return true;
        }
        const Json::Value read = v.isString() ? yamlScalarToJson(v.asString()) : Json::Value();
        if (read.isNumeric() && !read.isBool())
            out = read.asDouble();
        return read.isNumeric() && !read.isBool();
    }

    static bool evalTerm(const std::string& raw, const Symbols& symbols) {
        const std::string t = trim(raw);
        if (t.empty())
            return true;
        for (const char* op : {"==", "!=", "<=", ">=", "<", ">"}) {
            const size_t at = findOutside(t, op);
            if (at == std::string::npos)
                continue;
            const std::string o = op;
            const Json::Value a = operand(t.substr(0, at), symbols, true);
            const Json::Value b = operand(t.substr(at + o.size()), symbols, false);
            double x = 0, y = 0;
            const bool numeric = number(a, x) && number(b, y);
            const std::string as = a.isNull() ? "" : toText(a), bs = b.isNull() ? "" : toText(b);
            const int cmp = numeric ? (x < y ? -1 : x > y) : as.compare(bs);
            if (o == "==") return cmp == 0;
            if (o == "!=") return cmp != 0;
            if (a.isNull() || b.isNull()) return false;
            return o == "<=" ? cmp <= 0 : o == ">=" ? cmp >= 0 : o == "<" ? cmp < 0 : cmp > 0;
        }
        if (t.front() == '!')
            return !evalTerm(t.substr(1), symbols);
        const Json::Value v = operand(t, symbols, true);
        if (v.isString())
            return !v.asString().empty() && v.asString() != "false" && v.asString() != "0";
        return v.isNumeric() || v.isBool() ? v.asDouble() != 0 : !v.empty();
    }

    // ── Parse step from mini-YAML node ──
    WorkflowStep parseStep(const ManifestYaml::Node& node) {
        WorkflowStep s;
        auto getAttr = [&](const std::string& key, const std::string& def = "") {
            return ManifestYaml::field(node, key, def);
        };
        s.id = getAttr("id");
        s.type = getAttr("type");
        s.name = getAttr("name");
        s.tool = getAttr("tool");
        s.agent = getAttr("agent");
        s.condition = getAttr("condition");
        s.workflow = getAttr("workflow");
        s.onError = getAttr("on_error", "abort");
        try {
            s.maxRetries = std::stoi(getAttr("max_retries", "0"));
        } catch (...) {
            s.maxRetries = 0;
        }
        try {
            s.timeout = std::stoi(getAttr("timeout", "30"));
        } catch (...) {
            s.timeout = 30;
        }

        s.params = parseYamlValue(ManifestYaml::find(node, "params"));

        // Slices 2-6: per-step options
        s.prompt = getAttr("prompt");
        s.defaultValue = getAttr("default");
        s.responseVar = getAttr("response_var");
        try { s.humanTimeoutSec = std::stoi(getAttr("timeout_sec", "0")); } catch (...) {}
        s.relic = getAttr("relic");
        s.action = getAttr("action");
        s.feed = getAttr("feed");
        s.emitEvent = getAttr("event");
        if (ManifestYaml::find(node, "payload"))
            s.emitPayload = parseYamlValue(ManifestYaml::find(node, "payload"));
        s.over = parseYamlValue(ManifestYaml::find(node, "over"));
        try {
            s.maxIterations = std::stoi(getAttr("max_iterations", "100"));
        } catch (...) {
        }
        s.asVar = getAttr("as", "item");
        s.accVar = getAttr("acc_var", "acc");
        s.initial = getAttr("initial");
        s.switchOn = getAttr("on");
        s.checkpointState = parseYamlValue(ManifestYaml::find(node, "state"));
        s.checkpointMessage = getAttr("message");
        s.returnValue = parseYamlValue(ManifestYaml::find(node, "value"));

        // Slice 1: per-step params schema
        s.paramsSchema = parseYamlValue(ManifestYaml::find(node, "params_schema"));

        auto* thenNode = ManifestYaml::find(node, "then");
        if (thenNode)
            for (auto& st : thenNode->children)
                s.thenSteps.push_back(parseStep(st));
        auto* elseNode = ManifestYaml::find(node, "else");
        if (elseNode)
            for (auto& st : elseNode->children)
                s.elseSteps.push_back(parseStep(st));
        auto* bodyNode = ManifestYaml::find(node, "body");
        if (bodyNode) {
            for (auto& st : bodyNode->children) {
                // try_catch uses tryBody; loop/map-style steps use body.
                if (s.type == "try_catch")
                    s.tryBody.push_back(parseStep(st));
                else
                    s.body.push_back(parseStep(st));
            }
        }
        auto* catchNode = ManifestYaml::find(node, "catch");
        if (catchNode && s.type == "try_catch")
            for (auto& st : catchNode->children)
                s.catchBody.push_back(parseStep(st));
        auto* finallyNode = ManifestYaml::find(node, "finally");
        if (finallyNode && s.type == "try_catch")
            for (auto& st : finallyNode->children)
                s.finallyBody.push_back(parseStep(st));
        auto* stepsNode = ManifestYaml::find(node, "steps");
        if (!stepsNode) {
            // Singular "step:" is the WHOLE block as one step, not a list.
            auto* singleStep = ManifestYaml::find(node, "step");
            if (singleStep)
                s.steps.push_back(parseStep(*singleStep));
        } else {
            for (auto& st : stepsNode->children)
                s.steps.push_back(parseStep(st));
        }

        // Slice 5: try_catch
        auto* tryNode = ManifestYaml::find(node, "try_catch");
        if (tryNode) {
            auto* bodyN = ManifestYaml::find(*tryNode, "body");
            if (bodyN) for (auto& st : bodyN->children) s.tryBody.push_back(parseStep(st));
            auto* catchN = ManifestYaml::find(*tryNode, "catch");
            if (catchN) for (auto& st : catchN->children) s.catchBody.push_back(parseStep(st));
            auto* finallyN = ManifestYaml::find(*tryNode, "finally");
            if (finallyN) for (auto& st : finallyN->children) s.finallyBody.push_back(parseStep(st));
        }

        // Slice 3: switch cases — each list item has children: {value, steps}
        auto* casesNode = ManifestYaml::find(node, "cases");
        if (casesNode) {
            for (auto& c : casesNode->children) {
                const std::string val = ManifestYaml::field(c, "value");
                std::vector<WorkflowStep> caseSteps;
                for (auto& sub : c.children) {
                    if (sub.key == "steps") {
                        for (auto& st : sub.children)
                            caseSteps.push_back(parseStep(st));
                    }
                }
                s.switchCases.push_back({val, caseSteps});
            }
        }
        auto* defaultNode = ManifestYaml::find(node, "default");
        if (defaultNode)
            for (auto& st : defaultNode->children)
                s.switchDefault.push_back(parseStep(st));

        return s;
    }

    static Json::Value parseYamlValue(const ManifestYaml::Node* node) {
        return node ? yamlNodeToJsonValue(*node) : Json::Value();
    }

    // ── Cache ──
    mutable std::recursive_mutex cacheMu_;           // sessions load and run side by side
    std::map<std::string, Workflow> manifestCache_;  // path → Workflow
    std::vector<std::map<std::string, Workflow>::node_type> retired_;
    std::map<std::string, std::string> nameIndex_;   // workflow name → path
};

}  // namespace leviathan::workflows
