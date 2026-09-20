#include "github_backup_provider.h"

#include "github_backup_config.h"
#include "github_backup_http.h"
#include "github_backup_proxy.h"
#include "github_backup_secret.h"
#include "github_backup_state.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <ctime>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <vector>

namespace github_backup {

namespace {

struct RemoteFileInfo {
    bool exists = false;
    std::string sha;
};

std::string trimRemotePath(std::string path) {
    while (!path.empty() && (path.front() == '/' || path.front() == '\\')) {
        path.erase(path.begin());
    }
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

bool isUnreserved(unsigned char ch) {
    return (ch >= 'A' && ch <= 'Z') ||
           (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9') ||
           ch == '-' || ch == '_' || ch == '.' || ch == '~';
}

std::string urlEncode(const std::string& value) {
    std::ostringstream out;
    out << std::uppercase << std::hex;
    for (unsigned char ch : value) {
        if (isUnreserved(ch)) {
            out << static_cast<char>(ch);
        } else {
            out << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(ch);
        }
    }
    return out.str();
}

std::string encodeRemotePath(const std::string& path) {
    std::string normalized = trimRemotePath(path);
    std::string encoded;
    size_t begin = 0;
    while (begin <= normalized.size()) {
        size_t slash = normalized.find('/', begin);
        std::string segment = slash == std::string::npos
            ? normalized.substr(begin)
            : normalized.substr(begin, slash - begin);
        if (!encoded.empty()) encoded += "/";
        encoded += urlEncode(segment);
        if (slash == std::string::npos) break;
        begin = slash + 1;
    }
    return encoded;
}

std::string contentsBasePath(const GitHubBackupConfig& config) {
    return "/repos/" + urlEncode(config.owner) + "/" + urlEncode(config.repo) +
           "/contents/" + encodeRemotePath(config.remotePath);
}

std::string contentsGetPath(const GitHubBackupConfig& config) {
    return contentsBasePath(config) + "?ref=" + urlEncode(config.branch);
}

std::string contentsPutPath(const GitHubBackupConfig& config) {
    return contentsBasePath(config);
}

std::string repoPath(const GitHubBackupConfig& config) {
    return "/repos/" + urlEncode(config.owner) + "/" + urlEncode(config.repo);
}

std::string branchPath(const GitHubBackupConfig& config) {
    return repoPath(config) + "/branches/" + urlEncode(config.branch);
}

std::string currentTimestamp() {
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);

    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local);
    return buffer;
}

std::string base64Encode(const std::vector<unsigned char>& data) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve(((data.size() + 2) / 3) * 4);

    for (size_t i = 0; i < data.size(); i += 3) {
        unsigned int value = static_cast<unsigned int>(data[i]) << 16;
        if (i + 1 < data.size()) value |= static_cast<unsigned int>(data[i + 1]) << 8;
        if (i + 2 < data.size()) value |= static_cast<unsigned int>(data[i + 2]);

        output.push_back(table[(value >> 18) & 0x3F]);
        output.push_back(table[(value >> 12) & 0x3F]);
        output.push_back(i + 1 < data.size() ? table[(value >> 6) & 0x3F] : '=');
        output.push_back(i + 2 < data.size() ? table[value & 0x3F] : '=');
    }

    return output;
}

bool readBinaryFile(const std::string& path, std::vector<unsigned char>& data, std::string& error) {
    data.clear();
    error.clear();

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        error = "找不到本地密文文件：" + path;
        return false;
    }

    std::streamsize size = file.tellg();
    if (size < 0) {
        error = "读取本地密文文件大小失败。";
        return false;
    }
    file.seekg(0, std::ios::beg);

    data.resize(static_cast<size_t>(size));
    if (size > 0 && !file.read(reinterpret_cast<char*>(data.data()), size)) {
        error = "读取本地密文文件失败。";
        data.clear();
        return false;
    }

    return true;
}

std::string githubResponseMessage(const std::string& body) {
    try {
        nlohmann::json j = nlohmann::json::parse(body);
        return j.value("message", "");
    } catch (...) {
        return "";
    }
}

std::string describeHttpStatus(unsigned long statusCode,
                               const std::string& body,
                               const std::string& context,
                               bool usingProxy) {
    std::string detail = githubResponseMessage(body);
    std::string suffix = detail.empty() ? "" : "（" + detail + "）";

    if (statusCode == 401) return "token 未设置、已失效，或格式不正确。";
    if (statusCode == 403) return "token 权限不足，或 GitHub API 拒绝访问。" + suffix;
    if (statusCode == 404) {
        if (context == "repo") return "仓库不存在，或 token 无权限访问该仓库。";
        if (context == "branch") return "branch 不存在，或 token 无权限访问该仓库。";
        return "远端文件不存在。";
    }
    if (statusCode == 409) return "GitHub conflict：远端文件已变化。";
    if (statusCode == 422) return "GitHub 拒绝请求，请检查 branch、remote path 和 token 权限。" + suffix;

    std::string prefix = usingProxy ? "GitHub 或代理返回 HTTP " : "GitHub 返回 HTTP ";
    return prefix + std::to_string(statusCode) + suffix;
}

std::vector<std::pair<std::string, std::string>> commonHeaders(const std::string& token) {
    return {
        {"User-Agent", "YesterFold"},
        {"Accept", "application/vnd.github+json"},
        {"Authorization", "Bearer " + token},
        {"X-GitHub-Api-Version", "2022-11-28"},
    };
}

GitHubBackupHttpResponse sendGitHubRequest(const std::string& method,
                                           const std::string& path,
                                           const std::string& token,
                                           const GitHubBackupProxyOptions& proxyOptions,
                                           const std::string& body = "") {
    GitHubBackupHttpRequest request;
    request.method = method;
    request.path = path;
    request.body = body;
    request.headers = commonHeaders(token);
    if (!body.empty()) request.headers.push_back({"Content-Type", "application/json"});
    return sendGitHubBackupHttpRequest(request, proxyOptions);
}

void recordError(const std::string& error) {
    GitHubBackupState state = loadGitHubBackupState();
    state.lastError = error;
    saveGitHubBackupState(state);
}

void recordSuccess(const std::string& commitSha, const std::string& remoteFileSha) {
    GitHubBackupState state;
    state.lastSuccessAt = currentTimestamp();
    state.lastCommitSha = commitSha;
    state.lastRemoteFileSha = remoteFileSha;
    state.lastError.clear();
    saveGitHubBackupState(state);
}

backup::BackupResult failResult(const std::string& error) {
    recordError(error);
    return {false, error, true};
}

bool validateConfig(const GitHubBackupConfig& config, std::string& error) {
    if (config.owner.empty()) {
        error = "GitHub owner 未设置。";
        return false;
    }
    if (config.repo.empty()) {
        error = "GitHub repo 未设置。";
        return false;
    }
    if (config.branch.empty()) {
        error = "GitHub branch 未设置。";
        return false;
    }
    if (trimRemotePath(config.remotePath).empty()) {
        error = "GitHub remote path 未设置。";
        return false;
    }
    return true;
}

bool ensureRepositoryAvailable(const GitHubBackupConfig& config,
                               const std::string& token,
                               const GitHubBackupProxyOptions& proxyOptions,
                               std::string& error) {
    GitHubBackupHttpResponse response = sendGitHubRequest("GET", repoPath(config), token, proxyOptions);
    if (!response.ok) {
        error = (config.proxyMode == GitHubBackupProxyMode::ManualHttp)
            ? "代理或网络连接失败：" + response.error
            : "网络连接失败：" + response.error;
        return false;
    }
    if (response.statusCode != 200) {
        error = describeHttpStatus(response.statusCode, response.body, "repo", proxyOptions.useProxy);
        return false;
    }
    return true;
}

bool ensureBranchAvailable(const GitHubBackupConfig& config,
                           const std::string& token,
                           const GitHubBackupProxyOptions& proxyOptions,
                           std::string& error) {
    GitHubBackupHttpResponse response = sendGitHubRequest("GET", branchPath(config), token, proxyOptions);
    if (!response.ok) {
        error = (config.proxyMode == GitHubBackupProxyMode::ManualHttp)
            ? "代理或网络连接失败：" + response.error
            : "网络连接失败：" + response.error;
        return false;
    }
    if (response.statusCode != 200) {
        error = describeHttpStatus(response.statusCode, response.body, "branch", proxyOptions.useProxy);
        return false;
    }
    return true;
}

bool fetchRemoteFileSha(const GitHubBackupConfig& config,
                        const std::string& token,
                        const GitHubBackupProxyOptions& proxyOptions,
                        RemoteFileInfo& fileInfo,
                        std::string& error) {
    GitHubBackupHttpResponse response = sendGitHubRequest("GET", contentsGetPath(config), token, proxyOptions);
    if (!response.ok) {
        error = (config.proxyMode == GitHubBackupProxyMode::ManualHttp)
            ? "代理或网络连接失败：" + response.error
            : "网络连接失败：" + response.error;
        return false;
    }

    if (response.statusCode == 404) {
        fileInfo.exists = false;
        fileInfo.sha.clear();
        return true;
    }
    if (response.statusCode != 200) {
        error = describeHttpStatus(response.statusCode, response.body, "contents", proxyOptions.useProxy);
        return false;
    }

    try {
        nlohmann::json j = nlohmann::json::parse(response.body);
        fileInfo.exists = true;
        fileInfo.sha = j.value("sha", "");
        if (fileInfo.sha.empty()) {
            error = "GitHub 响应中没有远端文件 sha。";
            return false;
        }
        return true;
    } catch (...) {
        error = "无法解析 GitHub 文件信息响应。";
        return false;
    }
}

GitHubBackupHttpResponse putRemoteFile(const GitHubBackupConfig& config,
                                       const std::string& token,
                                       const GitHubBackupProxyOptions& proxyOptions,
                                       const std::string& contentBase64,
                                       const RemoteFileInfo& fileInfo) {
    nlohmann::json body;
    body["message"] = "YesterFold backup: " + currentTimestamp();
    body["content"] = contentBase64;
    body["branch"] = config.branch;
    if (fileInfo.exists && !fileInfo.sha.empty()) body["sha"] = fileInfo.sha;

    return sendGitHubRequest("PUT", contentsPutPath(config), token, proxyOptions, body.dump());
}

bool parsePutSuccess(const std::string& body, std::string& commitSha, std::string& remoteFileSha) {
    try {
        nlohmann::json j = nlohmann::json::parse(body);
        if (j.contains("commit") && j["commit"].is_object()) {
            commitSha = j["commit"].value("sha", "");
        }
        if (j.contains("content") && j["content"].is_object()) {
            remoteFileSha = j["content"].value("sha", "");
        }
        return !commitSha.empty() || !remoteFileSha.empty();
    } catch (...) {
        return false;
    }
}

backup::BackupResult withToken(const GitHubBackupConfig& config,
                               const GitHubBackupProxyOptions& proxyOptions,
                               const std::function<backup::BackupResult(const std::string&)>& action) {
    std::string token;
    std::string error;
    if (!readGitHubBackupToken(token, error)) {
        return failResult(error);
    }

    backup::BackupResult result = action(token);
    clearSensitiveString(token);
    return result;
}

}

backup::BackupProviderKind GitHubBackupProvider::kind() const {
    return backup::BackupProviderKind::GitHub;
}

backup::BackupResult GitHubBackupProvider::recordFailure(const std::string& message) {
    return failResult(message);
}

backup::BackupResult GitHubBackupProvider::testConnection() {
    GitHubBackupConfig config = loadGitHubBackupConfig();

    std::string error;
    if (!validateConfig(config, error)) return failResult(error);

    GitHubBackupProxyOptions proxyOptions = buildGitHubBackupProxyOptions(config);
    if (!proxyOptions.error.empty()) return failResult(proxyOptions.error);

    return withToken(config, proxyOptions, [&](const std::string& token) {
        if (!ensureRepositoryAvailable(config, token, proxyOptions, error)) return failResult(error);
        if (!ensureBranchAvailable(config, token, proxyOptions, error)) return failResult(error);

        GitHubBackupState state = loadGitHubBackupState();
        state.lastError.clear();
        saveGitHubBackupState(state);
        return backup::BackupResult{true, "连接成功，token、仓库和 branch 可用。", true};
    });
}

backup::BackupResult GitHubBackupProvider::uploadDiaryFile(const std::string& diaryPath,
                                                           backup::SaveReason) {
    GitHubBackupConfig config = loadGitHubBackupConfig();

    std::string error;
    if (!validateConfig(config, error)) return failResult(error);

    GitHubBackupProxyOptions proxyOptions = buildGitHubBackupProxyOptions(config);
    if (!proxyOptions.error.empty()) return failResult(proxyOptions.error);

    return withToken(config, proxyOptions, [&](const std::string& token) {
        if (!ensureRepositoryAvailable(config, token, proxyOptions, error)) return failResult(error);
        if (!ensureBranchAvailable(config, token, proxyOptions, error)) return failResult(error);

        RemoteFileInfo fileInfo;
        if (!fetchRemoteFileSha(config, token, proxyOptions, fileInfo, error)) return failResult(error);

        std::vector<unsigned char> localBytes;
        if (!readBinaryFile(diaryPath, localBytes, error)) return failResult(error);
        std::string contentBase64 = base64Encode(localBytes);
        std::fill(localBytes.begin(), localBytes.end(), 0);

        GitHubBackupHttpResponse putResponse = putRemoteFile(config, token, proxyOptions, contentBase64, fileInfo);
        if (!putResponse.ok) {
            error = (config.proxyMode == GitHubBackupProxyMode::ManualHttp)
                ? "代理或网络连接失败：" + putResponse.error
                : "网络连接失败：" + putResponse.error;
            return failResult(error);
        }

        if (putResponse.statusCode == 409) {
            RemoteFileInfo refreshedInfo;
            if (!fetchRemoteFileSha(config, token, proxyOptions, refreshedInfo, error)) return failResult(error);
            putResponse = putRemoteFile(config, token, proxyOptions, contentBase64, refreshedInfo);
            if (!putResponse.ok) {
                error = (config.proxyMode == GitHubBackupProxyMode::ManualHttp)
                    ? "代理或网络连接失败：" + putResponse.error
                    : "网络连接失败：" + putResponse.error;
                return failResult(error);
            }
        }

        if (putResponse.statusCode != 200 && putResponse.statusCode != 201) {
            error = describeHttpStatus(putResponse.statusCode, putResponse.body, "put", proxyOptions.useProxy);
            return failResult(error);
        }

        std::string commitSha;
        std::string remoteFileSha;
        if (!parsePutSuccess(putResponse.body, commitSha, remoteFileSha)) {
            error = "上传成功，但无法解析 GitHub 返回的 commit sha。";
            return failResult(error);
        }

        recordSuccess(commitSha, remoteFileSha);
        return backup::BackupResult{true, "已上传到 GitHub。", true};
    });
}

}
