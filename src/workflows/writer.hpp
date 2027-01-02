#pragma once
// A definition as text in the current form: `workflow migrate`, and the
// fingerprint a step is recognised by when a run is taken on.
#include <string>

#include "definition.hpp"

namespace leviathan::workflows {

std::string writeWorkflow(const Definition& d);
std::string writeStep(const Step& s);
std::string writeYaml(const std::string& key, const Json::Value& v);

}  // namespace leviathan::workflows
