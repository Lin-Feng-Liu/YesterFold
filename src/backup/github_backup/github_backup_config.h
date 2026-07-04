#pragma once

#include <string>

namespace github_backup {

enum class GitHubBackupProxyMode {
    None,
    ManualHttp,
};

struct GitHubBackupConfig {
    int version = 1;
    std::string owner;
    std::string repo;
    std::string branch = "main";
    std::string remotePath = "diary.enc";
    GitHubBackupProxyMode proxyMode = GitHubBackupProxyMode::None;
    std::string proxyUrl;
};

const char* githubBackupConfigPath();

std::string githubBackupProxyModeToString(GitHubBackupProxyMode mode);
GitHubBackupProxyMode githubBackupProxyModeFromString(const std::string& value);

GitHubBackupConfig loadGitHubBackupConfig();
bool saveGitHubBackupConfig(const GitHubBackupConfig& config);

}
