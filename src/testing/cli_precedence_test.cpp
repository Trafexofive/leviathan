// CLI precedence gate (P9): provider/model resolution order must stay
//   CLI flag > session > agent.yml > config > default
// across manifest and builtin surfaces. See src/cli/engine_resolve.hpp.
#include <cstdio>
#include <string>

#include "src/cli/engine_resolve.hpp"

using namespace cortex::mk3::cli;

static int failures = 0;
static void check(bool ok, const char* name, const std::string& got = "") {
    std::printf("%s  %-52s %s\n", ok ? "ok  " : "FAIL", name, got.c_str());
    if (!ok) ++failures;
}

static CliConfig base() {
    CliConfig c;
    c.provider = "openai-codex";  // hardcoded default tier
    return c;
}

int main() {
    const std::string ymlP = "opencode-go", ymlM = "muse-ember-1.1-free";

    // Manifest: agent.yml beats config/defaults (historical -c 403 bug).
    {
        auto c = base();
        c.provider = "opencode-go";  // config-file value, not flag-set
        auto r = resolveEngine(c, true, true, ymlP, ymlM);
        check(r.provider == ymlP && r.providerSource == EngineSource::AgentYml,
              "manifest: config provider does not beat agent.yml", r.provider);
        check(r.model == ymlM, "manifest: agent.yml model kept");
    }
    // Manifest: session beats agent.yml.
    {
        auto c = base();
        c.providerFromSession = true; c.provider = "groq";
        c.modelFromSession = true; c.model = "llama-3.3-70b-versatile";
        auto r = resolveEngine(c, true, true, ymlP, ymlM);
        check(r.provider == "groq" && r.providerSource == EngineSource::Session,
              "manifest: session provider beats yml");
        check(r.model == "llama-3.3-70b-versatile", "manifest: session model beats yml");
    }
    // Manifest: CLI flag beats session.
    {
        auto c = base();
        c.providerSet = true; c.provider = "deepseek";
        c.providerFromSession = true;
        c.modelSet = true; c.model = "deepseek-chat";
        c.modelFromSession = true;
        auto r = resolveEngine(c, true, true, ymlP, ymlM);
        check(r.provider == "deepseek" && r.providerSource == EngineSource::CliFlag,
              "manifest: CLI provider beats session");
        check(r.model == "deepseek-chat", "manifest: CLI model beats session");
    }
    // Builtin cold: config tier applies.
    {
        auto c = base();
        c.provider = "opencode-go"; c.model = "deepseek-v4.1-flash";
        auto r = resolveEngine(c, false, false, "", "");
        check(r.provider == "opencode-go" &&
                  r.providerSource == EngineSource::ConfigOrDefault,
              "builtin cold: config provider applies");
        check(r.model == "deepseek-v4.1-flash", "builtin cold: config model applies");
    }
    // Builtin resume without session model: config model must NOT apply
    // (provider default wins — preserves historical resume semantics).
    {
        auto c = base();
        c.model = "deepseek-v4.1-flash";
        auto r = resolveEngine(c, false, true, "", "");
        check(r.model.empty(), "builtin resume: no session model -> empty (provider default)",
              "[" + r.model + "]");
    }
    // Builtin resume with session model: session applies.
    {
        auto c = base();
        c.modelFromSession = true; c.model = "sess-model";
        auto r = resolveEngine(c, false, true, "", "");
        check(r.model == "sess-model" && r.modelSource == EngineSource::Session,
              "builtin resume: session model applies");
    }
    // Independence: provider tier does not drag model tier along.
    {
        auto c = base();
        c.providerSet = true; c.provider = "groq";
        auto r = resolveEngine(c, true, false, ymlP, ymlM);
        check(r.provider == "groq" && r.model == ymlM &&
                  r.modelSource == EngineSource::AgentYml,
              "manifest: CLI provider + yml model coexist");
    }

    std::printf("\n%s\n", failures == 0 ? "cli precedence: PASS" : "cli precedence: FAIL");
    return failures == 0 ? 0 : 1;
}
