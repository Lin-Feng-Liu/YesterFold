#include "github_backup_config.h"

#include <windows.h>

#include <fstream>
#include <nlohmann/json.hpp>

namespace github_backup {

namespace {

void ensureGitHubBackupDirectory() {
    CreateDirectoryA("data", nullptr);
    CreateDirectoryA("data\\backup", nullptr);
    CreateDirectoryA("data\\backup\\github_backup", nullptr);
}

}

const char* githubBackupConfigPath() {
    return "data\\backup\\github_backup\\github_backup_config.json";
}

std::string githubBackupProxyModeToString(GitHubBackupProxyMode mode) {
    switch (mode) {
        case GitHubBackupProxyMode::ManualHttp:
            return "manual";
        case GitHubBackupProxyMode::None:
        default:
            return "none";
    }
}

GitHubBackupProxyMode githubBackupProxyModeFromString(const std::string& value) {
    if (value == "manual" || value == "manual_http") return GitHubBackupProxyMode::ManualHttp;
    return GitHubBackupProxyMode::None;
}

GitHubBackupConfig loadGitHubBackupConfig() {
    GitHubBackupConfig config;

    std::ifstream file(githubBackupConfigPath());
    if (!file.is_open()) return config;

    try {
        nlohmann::json j;
        file >> j;
        config.version = j.value("version", 1);
        config.owner = j.value("owner", "");
        config.repo = j.value("repo", "");
        config.branch = j.value("branch", "main");
        config.remotePath = j.value("remote_path", "diary.enc");
        config.proxyMode = githubBackupProxyModeFromString(j.value("proxy_mode", "none"));
        config.proxyUrl = j.value("proxy_url", "");
    } catch (...) {
        return GitHubBackupConfig{};
    }

    if (config.branch.empty()) config.branch = "main";
    if (config.remotePath.empty()) config.remotePath = "diary.enc";
    return config;
}

bool saveGitHubBackupConfig(const GitHubBackupConfig& config) {
    ensureGitHubBackupDirectory();

    nlohmann::json j;
    j["version"] = 1;
    j["owner"] = config.owner;
    j["repo"] = config.repo;
    j["branch"] = config.branch.empty() ? "main" : config.branch;
    j["remote_path"] = config.remotePath.empty() ? "diary.enc" : config.remotePath;
    j["proxy_mode"] = githubBackupProxyModeToString(config.proxyMode);
    j["proxy_url"] = config.proxyUrl;

    std::ofstream file(githubBackupConfigPath(), std::ios::trunc);
    if (!file.is_open()) return false;
    file << j.dump(2);
    file << "\n";
    return file.good();
}

}
