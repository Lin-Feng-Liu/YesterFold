#pragma once

#include "backup_coordinator.h"
#include "backup_types.h"

#include <string>

class DiaryStore;

namespace backup {

struct SaveResult {
    bool localOk = false;
    std::string localMessage;
    BackupResult backup;
    std::string message;
};

class SaveCoordinator {
public:
    SaveCoordinator(DiaryStore& store,
                    std::string& password,
                    std::string diaryPath,
                    BackupCoordinator& backupCoordinator);

    SaveResult save(SaveReason reason);
    SaveResult saveWithNewPassword(const std::string& newPassword);
    SaveResult saveCloudBackupPassword(const std::string& newPassword);
    bool hasCloudBackupPassword() const;
    bool verifyPassword(const std::string& password) const;
    BackupResult backupNow(SaveReason reason = SaveReason::ManualBackup);

    const std::string& diaryPath() const { return diaryPath_; }

private:
    SaveResult saveUsingPassword(SaveReason reason, const std::string& passwordForSave);

    DiaryStore& store_;
    std::string& password_;
    std::string diaryPath_;
    BackupCoordinator& backupCoordinator_;
};

}
