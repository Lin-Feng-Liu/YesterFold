#pragma once

#include <string>

namespace github_backup {

const wchar_t* githubBackupTokenTarget();

bool saveGitHubBackupToken(const std::string& token, std::string& error);
bool readGitHubBackupToken(std::string& token, std::string& error);
bool hasGitHubBackupToken();
bool deleteGitHubBackupToken(std::string& error);
void clearSensitiveString(std::string& value);

}
