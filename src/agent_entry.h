#pragma once

#include <nlohmann/json.hpp>
#include <string>

namespace agent {

inline bool attributed(const nlohmann::json& segment) {
    return segment.contains("agent") && segment["agent"].is_object();
}

inline bool hasHandwriting(const nlohmann::json& entry) {
    if (!entry.contains("segments")) return false;
    for (const auto& segment : entry["segments"]) {
        if (!attributed(segment)) return true;
    }
    return false;
}

inline std::string byline(const nlohmann::json& segment) {
    if (!attributed(segment)) return "";
    const auto& meta = segment["agent"];
    return "  「" + meta.value("name", "") + "代写" +
           (meta.value("edited", false) ? " · 已修订" : "") + "」";
}

inline void edit(nlohmann::json& segment, const std::string& text) {
    if (segment.value("content", "") == text) return;
    if (attributed(segment)) segment["agent"]["edited"] = true;
    segment["content"] = text;
}

} // namespace agent
