#pragma once

#include <string>

namespace github_backup {

struct GitHubBackupState {
    std::string lastSuccessAt;
    std::string lastCommitSha;
    std::string lastRemoteFileSha;
    std::string lastError;
};

const char* githubBackupStatePath();

GitHubBackupState loadGitHubBackupState();
bool saveGitHubBackupState(const GitHubBackupState& state);

}
