#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

std::vector<nlohmann::json> parseDiaryPlain(const std::string& text);

void displaySegments(const nlohmann::json& entry);
std::string formatDiaryPlain(const nlohmann::json& entry);
void printDiary(const nlohmann::json& entry);
