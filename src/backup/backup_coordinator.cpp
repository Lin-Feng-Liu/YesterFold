#include "backup_coordinator.h"

#include "backup_profile_store.h"

#include <utility>

namespace backup {

BackupCoordinator::BackupCoordinator(std::vector<BackupProvider*> providers)
    : providers_(std::move(providers)) {}

void BackupCoordinator::setProviders(std::vector<BackupProvider*> providers) {
    providers_ = std::move(providers);
}

void BackupCoordinator::setBackupStartingCallback(BackupStartingCallback callback) {
    onBackupStarting_ = std::move(callback);
}

BackupProvider* BackupCoordinator::findProvider(BackupProviderKind kind) const {
    for (BackupProvider* provider : providers_) {
        if (provider && provider->kind() == kind) return provider;
    }
    return nullptr;
}

bool BackupCoordinator::shouldBackupAfterLocalSave(BackupTrigger trigger, SaveReason reason) const {
    if (reason == SaveReason::ManualBackup) return false;

    switch (trigger) {
        case BackupTrigger::AfterTodayEdit:
            return reason == SaveReason::TodayEdit;
        case BackupTrigger::OnExit:
            return reason == SaveReason::Exit;
        case BackupTrigger::AfterEveryLocalSave:
            return true;
        case BackupTrigger::Manual:
        default:
            return false;
    }
}

BackupResult BackupCoordinator::runActiveProviderUpload(const std::string& diaryPath,
                                                        SaveReason reason,
                                                        bool requireEnabled) {
    BackupProfile profile = loadBackupProfile();
    if (requireEnabled && !profile.enabled) {
        return {true, "云备份未启用。", false};
    }

    BackupProvider* provider = findProvider(profile.activeProvider);
    if (!provider) {
        return {false, "当前备份方式尚未接入。", true};
    }

    if (onBackupStarting_) {
        onBackupStarting_(profile.activeProvider, reason);
    }

    BackupResult result = provider->uploadDiaryFile(diaryPath, reason);
    result.attempted = true;
    return result;
}

BackupResult BackupCoordinator::afterLocalSave(const std::string& diaryPath, SaveReason reason) {
    BackupProfile profile = loadBackupProfile();
    if (!profile.enabled) {
        return {true, "云备份未启用。", false};
    }
    if (!shouldBackupAfterLocalSave(profile.trigger, reason)) {
        return {true, "", false};
    }

    return runActiveProviderUpload(diaryPath, reason, true);
}

BackupResult BackupCoordinator::backupNow(const std::string& diaryPath, SaveReason reason) {
    return runActiveProviderUpload(diaryPath, reason, true);
}

BackupResult BackupCoordinator::testConnection() {
    BackupProfile profile = loadBackupProfile();
    BackupProvider* provider = findProvider(profile.activeProvider);
    if (!provider) {
        return {false, "当前备份方式尚未接入。", true};
    }

    BackupResult result = provider->testConnection();
    result.attempted = true;
    return result;
}

}
