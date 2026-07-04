#include "backup_profile_store.h"

#include <windows.h>

#include <fstream>
#include <nlohmann/json.hpp>

namespace backup {

namespace {

void ensureBackupDirectory() {
    CreateDirectoryA("data", nullptr);
    CreateDirectoryA("data\\backup", nullptr);
}

}

const char* backupProfilePath() {
    return "data\\backup\\backup_profile.json";
}

std::string backupProviderKindToString(BackupProviderKind kind) {
    switch (kind) {
        case BackupProviderKind::GitHub:
            return "github";
        case BackupProviderKind::None:
        default:
            return "none";
    }
}

BackupProviderKind backupProviderKindFromString(const std::string& value) {
    if (value == "github") return BackupProviderKind::GitHub;
    return BackupProviderKind::None;
}

std::string backupTriggerToString(BackupTrigger trigger) {
    switch (trigger) {
        case BackupTrigger::AfterTodayEdit:
            return "after_today_edit";
        case BackupTrigger::OnExit:
            return "on_exit";
        case BackupTrigger::AfterEveryLocalSave:
            return "after_every_local_save";
        case BackupTrigger::Manual:
        default:
            return "manual";
    }
}

BackupTrigger backupTriggerFromString(const std::string& value) {
    if (value == "after_today_edit") return BackupTrigger::AfterTodayEdit;
    if (value == "on_exit") return BackupTrigger::OnExit;
    if (value == "after_every_local_save") return BackupTrigger::AfterEveryLocalSave;
    return BackupTrigger::Manual;
}

BackupProfile loadBackupProfile() {
    BackupProfile profile;

    std::ifstream file(backupProfilePath());
    if (!file.is_open()) return profile;

    try {
        nlohmann::json j;
        file >> j;
        profile.version = j.value("version", 1);
        profile.enabled = j.value("enabled", true);
        profile.activeProvider = backupProviderKindFromString(j.value("active_provider", "github"));
        profile.trigger = backupTriggerFromString(j.value("trigger", "on_exit"));
    } catch (...) {
        return BackupProfile{};
    }

    return profile;
}

bool saveBackupProfile(const BackupProfile& profile) {
    ensureBackupDirectory();

    nlohmann::json j;
    j["version"] = 1;
    j["enabled"] = profile.enabled;
    j["active_provider"] = backupProviderKindToString(profile.activeProvider);
    j["trigger"] = backupTriggerToString(profile.trigger);

    std::ofstream file(backupProfilePath(), std::ios::trunc);
    if (!file.is_open()) return false;
    file << j.dump(2);
    file << "\n";
    return file.good();
}

}
