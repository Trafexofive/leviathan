// Background exec builtins: exec_output / exec_kill / exec_sessions.
#include "exec_bg.hpp"
#include "common.hpp"

namespace leviathan::tools::builtins {

std::string execOutput(const Json::Value& p) {
    std::string id = p.get("session_id", "").asString();
    if (id.empty()) id = p.get("id", "").asString();
    if (id.empty()) return jsonErr("session_id is required");
    int tail = p.get("tail_lines", p.get("tail", 0).asInt()).asInt();
    std::string pattern = p.get("pattern", "").asString();
    return jsonStr(BackgroundExec::instance().output(id, tail, pattern));
}

std::string execKill(const Json::Value& p) {
    std::string id = p.get("session_id", "").asString();
    if (id.empty()) id = p.get("id", "").asString();
    if (id.empty()) return jsonErr("session_id is required");
    bool removeAfter = p.get("remove", false).asBool();
    return jsonStr(BackgroundExec::instance().kill(id, removeAfter));
}

std::string execSessions(const Json::Value&) {
    Json::Value r(Json::objectValue);
    r["success"] = true;
    r["sessions"] = BackgroundExec::instance().list();
    return jsonStr(r);
}

}  // namespace leviathan::tools::builtins
