#include "backup_coordinator.h"

#include "backup_profile_store.h"
#include "../diary_store.h"

#include <windows.h>
#include <utility>

namespace backup {

namespace {

struct TemporaryBackup {
    std::string path;

    ~TemporaryBackup() {
        if (!path.empty()) DeleteFileA(path.c_str());
    }

    bool create() {
        char directory[MAX_PATH + 1];
        DWORD length = GetTempPathA(sizeof directory, directory);
        if (!length || length >= sizeof directory) return false;
        char file[MAX_PATH + 1];
        if (!GetTempFileNameA(directory, "yfb", 0, file)) return false;
        path = file;
        std::string encryptedPath = path + ".enc";
        if (!MoveFileA(path.c_str(), encryptedPath.c_str())) return false;
        path = std::move(encryptedPath);
        return true;
    }
};

}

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
            return reason == SaveReason::TodayEdit || reason == SaveReason::AgentMerge ||
                   reason == SaveReason::AgentWithdraw;
        case BackupTrigger::OnExit:
            return reason == SaveReason::Exit;
        case BackupTrigger::AfterEveryLocalSave:
            return true;
        case BackupTrigger::Manual:
        default:
            return false;
    }
}

BackupResult BackupCoordinator::runActiveProviderUpload(const DiaryStore& store,
                                                        const std::string& diaryPath,
                                                        SaveReason reason) {
    BackupProfile profile = loadBackupProfile();
    if (!profile.enabled) {
        return {true, "云备份未启用。", false};
    }

    BackupProvider* provider = findProvider(profile.activeProvider);
    if (!provider) {
        return {false, "当前备份方式尚未接入。", true};
    }

    if (onBackupStarting_) {
        onBackupStarting_(profile.activeProvider, reason);
    }

    TemporaryBackup temporary;
    try {
        const std::string& cloudPassword = store.cloudBackupPassword();
        const std::string* uploadPath = &diaryPath;
        if (!cloudPassword.empty()) {
            if (!temporary.create() || !store.save(temporary.path, cloudPassword)) {
                return provider->recordFailure("无法生成云端加密副本，未上传。本地密码保持不变。");
            }
            uploadPath = &temporary.path;
        }
        BackupResult result = provider->uploadDiaryFile(*uploadPath, reason);
        result.attempted = true;
        return result;
    } catch (...) {
        // Do not expose exception text that might contain serialized diary data.
        return provider->recordFailure("云端备份失败，请重试。本地密码保持不变。");
    }
}

BackupResult BackupCoordinator::afterLocalSave(const DiaryStore& store,
                                               const std::string& diaryPath, SaveReason reason) {
    BackupProfile profile = loadBackupProfile();
    if (!profile.enabled) {
        return {true, "云备份未启用。", false};
    }
    if (!shouldBackupAfterLocalSave(profile.trigger, reason)) {
        return {true, "", false};
    }

    return runActiveProviderUpload(store, diaryPath, reason);
}

BackupResult BackupCoordinator::backupNow(const DiaryStore& store,
                                          const std::string& diaryPath, SaveReason reason) {
    return runActiveProviderUpload(store, diaryPath, reason);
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
