#pragma once
// Values inside a run: JSON, plus the record a finished step leaves behind.
//
// A step's record is an object marked with kRecord. It holds `ok`, `error`,
// `ms`, the step's own fields, and `value`, the one thing the step stands for
// when it is named on its own (`${tests}`). plain() turns records back into
// values; everything that leaves an expression goes through it.
#include <json/json.h>

#include <string>
#include <vector>

namespace leviathan::workflows {

inline constexpr const char* kRecord = "_step";

inline bool isRecord(const Json::Value& v) { return v.isObject() && v.isMember(kRecord); }

// A record's main value, or v itself.
const Json::Value& mainValue(const Json::Value& v);

// Records, at any depth, replaced by their main values.
Json::Value plain(const Json::Value& v);

// Text as it goes into a prompt or a file: strings as they are, null as
// nothing, the rest as compact JSON.
std::string toText(const Json::Value& v);
std::string toJson(const Json::Value& v, bool pretty = false);

// yes/no, true/false, on/off and numbers, however they were written.
bool truthy(const Json::Value& v);
bool looseEqual(const Json::Value& a, const Json::Value& b);
bool asNumber(const Json::Value& v, double& out);
// -1, 0, 1. Numbers as numbers, everything else as text.
int compare(const Json::Value& a, const Json::Value& b);

// One step into a value: a field, an index, or `*` for every item. A record of
// a repeated step answers indexes and `*` from its items.
Json::Value child(const Json::Value& v, const std::string& key);
Json::Value descend(const Json::Value& v, const std::string& dottedPath);

// JSON out of whatever a model or script wrapped it in: a fence, prose around
// it, <think> blocks, trailing commas, single quotes. Null when there is none.
bool readJson(const std::string& text, Json::Value& out);
bool extractJson(const std::string& text, Json::Value& out);

std::string hashText(const std::string& s);  // 16 hex digits, stable across runs
std::string trimmed(const std::string& s);

// "90", "1.5s", "5m", "2h", "7d" in milliseconds; -1 when it is none of these.
long long parseDuration(const std::string& s);
std::string formatDuration(double ms);       // for reading: 4m10s
std::string exactDuration(long long ms);     // as a file writes it: 250s
// "400k", "1.5M", "1200"; -1 when it is no count.
long long parseCount(const std::string& s);

// The candidate nearest to `name`, or empty when none is close.
std::string nearest(const std::string& name, const std::vector<std::string>& candidates);

}  // namespace leviathan::workflows
