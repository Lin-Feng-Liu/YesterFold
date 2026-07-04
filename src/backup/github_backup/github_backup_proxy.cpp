#include "github_backup_proxy.h"

#include <windows.h>

#include <algorithm>
#include <cctype>

namespace github_backup {

namespace {

std::string trim(const std::string& value) {
    size_t begin = 0;
    while (begin < value.size() && static_cast<unsigned char>(value[begin]) <= ' ') begin++;

    size_t end = value.size();
    while (end > begin && static_cast<unsigned char>(value[end - 1]) <= ' ') end--;

    return value.substr(begin, end - begin);
}

std::string toLower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::wstring utf8ToWide(const std::string& value) {
    if (value.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (size <= 0) return L"";

    std::wstring result(static_cast<size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, &result[0], size);
    return result;
}

}

GitHubBackupProxyOptions buildGitHubBackupProxyOptions(const GitHubBackupConfig& config) {
    GitHubBackupProxyOptions options;
    if (config.proxyMode == GitHubBackupProxyMode::None) return options;

    std::string proxy = trim(config.proxyUrl);
    if (proxy.empty()) {
        options.error = "代理已设置为手动，但代理地址为空。";
        return options;
    }

    std::string lowered = toLower(proxy);
    if (lowered.rfind("http://", 0) == 0) {
        proxy = proxy.substr(7);
    } else if (lowered.rfind("https://", 0) == 0 || lowered.rfind("socks://", 0) == 0 ||
               lowered.rfind("socks5://", 0) == 0) {
        options.error = "代理不可用：当前只支持 HTTP 代理，例如 http://127.0.0.1:7890。";
        return options;
    }

    size_t slash = proxy.find('/');
    if (slash != std::string::npos) proxy = proxy.substr(0, slash);
    if (proxy.empty() || proxy.find(':') == std::string::npos) {
        options.error = "代理不可用：请使用 http://host:port 格式。";
        return options;
    }

    options.useProxy = true;
    options.winHttpProxy = utf8ToWide(proxy);
    if (options.winHttpProxy.empty()) {
        options.error = "代理不可用：代理地址编码失败。";
    }
    return options;
}

}
