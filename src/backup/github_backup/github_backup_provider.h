#pragma once

#include "../backup_provider.h"

namespace github_backup {

class GitHubBackupProvider : public backup::BackupProvider {
public:
    backup::BackupProviderKind kind() const override;
    backup::BackupResult testConnection() override;
    backup::BackupResult recordFailure(const std::string& message) override;
    backup::BackupResult uploadDiaryFile(const std::string& diaryPath,
                                         backup::SaveReason reason) override;
};

}
