#pragma once

#include "github_backup_config.h"

#include <string>

namespace github_backup {

struct GitHubBackupProxyOptions {
    bool useProxy = false;
    std::wstring winHttpProxy;
    std::string error;
};

GitHubBackupProxyOptions buildGitHubBackupProxyOptions(const GitHubBackupConfig& config);

}
