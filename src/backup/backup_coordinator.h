#pragma once

#include "backup_provider.h"
#include "backup_types.h"

#include <functional>
#include <string>
#include <vector>

class DiaryStore;

namespace backup {

using BackupStartingCallback = std::function<void(BackupProviderKind, SaveReason)>;

class BackupCoordinator {
public:
    explicit BackupCoordinator(std::vector<BackupProvider*> providers = {});

    void setProviders(std::vector<BackupProvider*> providers);
    void setBackupStartingCallback(BackupStartingCallback callback);

    BackupResult afterLocalSave(const DiaryStore& store, const std::string& diaryPath, SaveReason reason);
    BackupResult backupNow(const DiaryStore& store, const std::string& diaryPath,
                           SaveReason reason = SaveReason::ManualBackup);
    BackupResult testConnection();

private:
    BackupProvider* findProvider(BackupProviderKind kind) const;
    bool shouldBackupAfterLocalSave(BackupTrigger trigger, SaveReason reason) const;
    BackupResult runActiveProviderUpload(const DiaryStore& store, const std::string& diaryPath,
                                         SaveReason reason);

    std::vector<BackupProvider*> providers_;
    BackupStartingCallback onBackupStarting_;
};

}
