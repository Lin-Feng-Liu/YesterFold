#pragma once

#include "backup_provider.h"
#include "backup_types.h"

#include <functional>
#include <string>
#include <vector>

namespace backup {

using BackupStartingCallback = std::function<void(BackupProviderKind, SaveReason)>;

class BackupCoordinator {
public:
    explicit BackupCoordinator(std::vector<BackupProvider*> providers = {});

    void setProviders(std::vector<BackupProvider*> providers);
    void setBackupStartingCallback(BackupStartingCallback callback);

    BackupResult afterLocalSave(const std::string& diaryPath, SaveReason reason);
    BackupResult backupNow(const std::string& diaryPath, SaveReason reason = SaveReason::ManualBackup);
    BackupResult testConnection();

private:
    BackupProvider* findProvider(BackupProviderKind kind) const;
    bool shouldBackupAfterLocalSave(BackupTrigger trigger, SaveReason reason) const;
    BackupResult runActiveProviderUpload(const std::string& diaryPath,
                                         SaveReason reason,
                                         bool requireEnabled);

    std::vector<BackupProvider*> providers_;
    BackupStartingCallback onBackupStarting_;
};

}
