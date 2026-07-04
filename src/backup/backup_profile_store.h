#pragma once

#include "backup_types.h"

#include <string>

namespace backup {

struct BackupProfile {
    int version = 1;
    bool enabled = true;
    BackupProviderKind activeProvider = BackupProviderKind::GitHub;
    BackupTrigger trigger = BackupTrigger::OnExit;
};

const char* backupProfilePath();

std::string backupProviderKindToString(BackupProviderKind kind);
BackupProviderKind backupProviderKindFromString(const std::string& value);

std::string backupTriggerToString(BackupTrigger trigger);
BackupTrigger backupTriggerFromString(const std::string& value);

BackupProfile loadBackupProfile();
bool saveBackupProfile(const BackupProfile& profile);

}
