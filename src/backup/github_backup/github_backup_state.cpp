#include "github_backup_state.h"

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

const char* githubBackupStatePath() {
    return "data\\backup\\github_backup\\github_backup_state.json";
}

GitHubBackupState loadGitHubBackupState() {
    GitHubBackupState state;

    std::ifstream file(githubBackupStatePath());
    if (!file.is_open()) return state;

    try {
        nlohmann::json j;
        file >> j;
        state.lastSuccessAt = j.value("last_success_at", "");
        state.lastCommitSha = j.value("last_commit_sha", "");
        state.lastRemoteFileSha = j.value("last_remote_file_sha", "");
        state.lastError = j.value("last_error", "");
    } catch (...) {
        return GitHubBackupState{};
    }

    return state;
}

bool saveGitHubBackupState(const GitHubBackupState& state) {
    ensureGitHubBackupDirectory();

    nlohmann::json j;
    j["last_success_at"] = state.lastSuccessAt;
    j["last_commit_sha"] = state.lastCommitSha;
    j["last_remote_file_sha"] = state.lastRemoteFileSha;
    j["last_error"] = state.lastError;

    std::ofstream file(githubBackupStatePath(), std::ios::trunc);
    if (!file.is_open()) return false;
    file << j.dump(2);
    file << "\n";
    return file.good();
}

}
