#pragma once

#include "backup_types.h"

#include <string>

namespace backup {

class BackupProvider {
public:
    virtual ~BackupProvider() = default;

    virtual BackupProviderKind kind() const = 0;
    virtual BackupResult testConnection() = 0;
    virtual BackupResult recordFailure(const std::string& message) = 0;
    virtual BackupResult uploadDiaryFile(const std::string& diaryPath, SaveReason reason) = 0;
};

}
