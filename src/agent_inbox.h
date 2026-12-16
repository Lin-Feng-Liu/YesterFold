#pragma once

#include "backup/save_coordinator.h"
#include "diary_store.h"

#include <set>
#include <string>
#include <vector>

namespace agent {

// The posting process never receives a DiaryStore or a password.
struct Reply {
    std::string status;
    std::string time;
};

Reply append(const std::string& name, const std::string& source, std::string text,
             const std::string& requestId);
int command(const std::vector<std::wstring>& args);
bool validName(const std::string& name);
bool validSource(const std::string& source);

struct Result {
    int merged = 0;
    int rejected = 0;
    std::string error;
    bool saved = false;
};

// Only the interactive, unlocked process calls the functions below.
Result collect(DiaryStore& store, backup::SaveCoordinator& saver, bool repair = false);
Result toggle(DiaryStore& store, backup::SaveCoordinator& saver);
int calendarDay(const std::string& stamp);
bool recent(const nlohmann::json& meta, int today);
bool eligible(const nlohmann::json& meta, int today);
Result withdraw(DiaryStore& store, backup::SaveCoordinator& saver, const std::set<std::string>& ids);
int unread(const DiaryStore& store);

} // namespace agent
