// The editor's view of a manifest: what it changes, and that it changes nothing
// else. Over every manifest in the repo, not only over samples.

#include <iostream>

#include "src/manifest/yaml_json.hpp"
#include "src/ui/model/manifest_doc.hpp"
#include "src/ui/model/manifest_links.hpp"

using namespace leviathan;
using Doc = ui::model::ManifestDoc;
namespace fs = std::filesystem;

static int passed = 0, failed = 0;
static void check(bool ok, const std::string& what, const std::string& more = "") {
    ok ? ++passed : ++failed;
    if (!ok) std::cout << "FAIL " << what << (more.empty() ? "" : "  [" + more + "]") << "\n";
}
static void write(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static int lineOf(const Doc& d, const std::string& path) {
    for (int i = 0; i < d.size(); ++i)
        if (!d.at(i).text && d.at(i).path == path) return i;
    return -1;
}
// path=value of every scalar.
static void flat(const Json::Value& v, const std::string& at, std::vector<std::string>& out) {
    if (v.isObject())
        for (const auto& k : v.getMemberNames()) flat(v[k], at + "/" + k, out);
    else if (v.isArray())
        for (Json::ArrayIndex i = 0; i < v.size(); ++i) flat(v[i], at + "/" + std::to_string(i), out);
    else
        out.push_back(at + "=" + v.asString());
}
static std::vector<std::string> flat(const std::string& yaml) {
    std::vector<std::string> out;
    flat(yamlNodeToJsonValue(ManifestYaml::parse(yaml)), "", out);
    return out;
}

static const char* kAgent = R"(# who it is
kind: Agent
version: "1.0"
name: demo          # shown in the footer
cognitive_engine:
  primary:
    provider: llamacpp
    model: play   # the small one
    parameters:
      temperature: 0.2
runtime:
  # steps
  max_iterations: 12
  mode: normal
import:
  tools:
    - exec
    - grep   # fast
  env:
  - A=1
  - B=2
)";

int main() {
    const auto dir = fs::temp_directory_path() / ("manifest-doc-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    ::setenv("HOME", (dir / "home").c_str(), 1);
    const auto file = (dir / "agent.yml").string();
    write(file, kAgent);

    Doc d;
    check(d.open(file), "opens");
    check(d.kind() == "agent" && d.name() == "demo", "knows what it is", d.kind() + " " + d.name());
    check(!d.broken() && !d.held(), "starts clean", d.issues().empty() ? "" : d.issues()[0].str());

    const int temp = lineOf(d, "cognitive_engine.primary.parameters.temperature");
    check(temp == 9 && d.value(temp) == "0.2", "finds a nested value", std::to_string(temp));
    check(lineOf(d, "import.tools[]") == 16, "finds a list item", std::to_string(lineOf(d, "import.tools[]")));
    check(lineOf(d, "import.env[]") == 19, "finds a list at the column of its key");

    check(d.setValue(temp, "0.7") == Doc::Saved::Yes, "a good value is saved", d.error());
    check(ManifestCheck::slurp(file).find("      temperature: 0.7\n") != std::string::npos, "it is in the file");
    const int model = lineOf(d, "cognitive_engine.primary.model");
    d.setValue(model, "big");
    check(d.text(model) == "    model: big   # the small one", "the comment beside it stays", d.text(model));
    d.setValue(model, "a: b #1");
    check(d.text(model) == "    model: \"a: b #1\"   # the small one", "quoted when it has to be", d.text(model));

    const std::string before = ManifestCheck::slurp(file);
    check(d.setValue(temp, "warm") == Doc::Saved::Held, "a bad value is held");
    check(d.held() && d.broken() && d.issues()[0].line == 10, "and its line named", d.issues().empty() ? "none" : d.issues()[0].str());
    check(ManifestCheck::slurp(file) == before, "the file is as it was");
    check(d.undo() && !d.broken() && !d.held(), "undo takes it back");
    check(d.undo() && d.undo() && d.undo() && ManifestCheck::slurp(file) == kAgent, "undo back to the start");
    check(!d.undo() && ManifestCheck::slurp(file) == kAgent, "and not beyond it");
    check(d.redo() && d.value(temp) == "0.7" && ManifestCheck::slurp(file) != kAgent, "redo");
    check(d.undo(), "undo again");

    check((d.choices(lineOf(d, "runtime.mode")) == std::vector<std::string>{"normal", "autonomous", "auto"}), "knows the words a setting takes");
    const int grep = lineOf(d, "import.tools[]") + 1;
    int now = grep;
    d.move(grep, -1, &now);
    check(now == grep - 1 && d.value(now) == "grep" && d.text(now) == "    - grep   # fast", "an item moves up", d.text(now));
    d.undo();
    const int tools = lineOf(d, "import.tools");
    check(d.blockEnd(tools) == tools + 3, "a block ends where the next starts", std::to_string(d.blockEnd(tools)));
    check(d.blockEnd(lineOf(d, "import.env")) == d.size(), "a list at the column of its key belongs to it");
    d.remove(tools);
    check(ManifestCheck::slurp(file).find("grep") == std::string::npos && lineOf(d, "import.env[]") > 0, "removing takes the block");
    d.undo();
    check(ManifestCheck::slurp(file) == kAgent, "and undo brings it back");

    // Settings that are not there yet.
    int line = -1;
    check(d.add("runtime.history_cap", "40", &line) == Doc::Saved::Yes && d.text(line) == "  history_cap: 40" && d.text(line + 1) == "import:",
          "a setting goes to the end of its block", d.text(line));
    d.add("runtime.compaction.trigger.context_tokens", "60k", &line);
    check(d.text(line) == "      context_tokens: 60k" && d.text(line - 2) == "  compaction:", "with the blocks above it", d.text(line));
    d.add("sandbox.readonly", "true", &line);
    check(d.text(line) == "  readonly: true" && d.text(line - 1) == "sandbox:", "or at the end of the file", d.text(line));
    d.addItem(lineOf(d, "import.tools"), "json", &line);
    check(d.text(line) == "    - json" && d.text(line + 1) == "  env:", "a list gets an item", d.text(line));
    d.addItem(lineOf(d, "import.env"), "C=3", &line);
    check(d.text(line) == "  - C=3", "in the column of the others", d.text(line));
    d.setLine(lineOf(d, "cognitive_engine.primary.parameters"), "    parameters: { temperature: 0.2 }");
    d.remove(lineOf(d, "cognitive_engine.primary.parameters") + 1);
    d.add("cognitive_engine.primary.parameters.top_p", "0.9", &line);
    check(d.text(line) == "    parameters: { temperature: 0.2, top_p: 0.9 }" && !d.held(), "inside braces too", d.text(line));
    while (d.undo() && ManifestCheck::slurp(file) != kAgent) {}
    check(ManifestCheck::slurp(file) == kAgent, "all of it undone");

    // What could go in.
    const auto offers = ui::model::offersAt(d, lineOf(d, "import.tools[]"), "manifests");
    auto offered = [&](const std::string& label) {
        return std::find_if(offers.begin(), offers.end(), [&](const auto& o) { return o.label == label; });
    };
    check(!offers.empty() && offers[0].kind == "tool", "in the tools, tools come first");
    check(offered("exec") == offers.end() && offered("lsp") != offers.end(), "those that are not there yet");
    check(offered("toolchain") != offers.end() && offered("toolchain")->kind == "feed", "and everything else after them");
    check(offered("runtime.history_cap") != offers.end() && offered("runtime.mode") == offers.end(), "settings that are not set");

    // Versions from before the page was opened.
    d.setValue(temp, "0.9");
    Doc later;
    later.open(file);
    check(later.undo() && later.value(temp) == "0.2", "undo reaches back to the last time", later.value(temp));
    write(file, std::string(kAgent) + "# by hand\n");
    check(later.setValue(temp, "0.4") == Doc::Saved::Failed && ManifestCheck::slurp(file).find("by hand") != std::string::npos,
          "never writes over a change made elsewhere");
    fs::create_symlink(file, dir / "link.yml");
    Doc link;
    link.open((dir / "link.yml").string());
    link.setValue(temp, "0.3");
    check(fs::is_symlink(dir / "link.yml") && ManifestCheck::slurp(file).find("temperature: 0.3") != std::string::npos,
          "a link stays a link");

    // Every value of every manifest: changing it changes that one and no other.
    int files = 0, values = 0;
    for (const char* root : {"manifests", "manifests-lab", "examples"})
        for (const auto& e : fs::recursive_directory_iterator(root)) {
            if (!e.is_regular_file() || e.path().extension() != ".yml") continue;
            const auto yaml = ManifestCheck::slurp(e.path().string());
            Doc doc;
            doc.open(e.path().string());
            ++files;
            check(!doc.held(), "opens unchanged", e.path().string());
            const auto was = flat(yaml);
            for (int i = 0; i < doc.size(); ++i) {
                const auto& l = doc.at(i);
                const auto v = doc.value(i);
                if (l.blank || l.comment || l.text || v.empty() || v[0] == '|' || v[0] == '>' || v[0] == '[' || v[0] == '{' ||
                    l.key == "$ref")
                    continue;
                if (i + 1 < doc.size() && doc.at(i + 1).text) continue;  // goes on below
                std::string all;
                for (int j = 0; j < doc.size(); ++j)
                    all += (j == i ? doc.text(j).substr(0, l.at) + "zz9" + doc.text(j).substr(l.end) : doc.text(j)) + "\n";
                const auto is = flat(all);
                int differ = is.size() == was.size() ? 0 : 99;
                for (size_t k = 0; k < is.size() && differ < 99; ++k) differ += is[k] != was[k];
                ++values;
                if (differ != 1) check(false, "one value, one change", e.path().string() + ":" + std::to_string(i + 1) + " " + std::to_string(differ));
                // And it is known by the path the reader gives it.
                if (l.key.empty() == false && differ == 1) {
                    std::string want = l.path, got;
                    for (size_t k = 0; k < is.size(); ++k)
                        if (is[k] != was[k]) got = is[k].substr(1, is[k].find("=zz9") - 1);
                    std::string g;
                    for (size_t a = 0; a <= got.size();) {
                        auto b = got.find('/', a);
                        if (b == std::string::npos) b = got.size();
                        const auto part = got.substr(a, b - a);
                        if (!part.empty() && part.find_first_not_of("0123456789") == std::string::npos) g += "[]";
                        else g += (g.empty() ? "" : ".") + part;
                        a = b + 1;
                    }
                    if (g != want) check(false, "path", e.path().string() + ":" + std::to_string(i + 1) + " " + want + " / " + g);
                }
            }
        }
    check(files > 100 && values > 1000, "went over the repo", std::to_string(files) + " files, " + std::to_string(values) + " values");
    std::cout << files << " manifests, " << values << " values\n";

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
