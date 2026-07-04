#pragma once

#include "github_backup_proxy.h"

#include <string>
#include <utility>
#include <vector>

namespace github_backup {

struct GitHubBackupHttpRequest {
    std::string method;
    std::string path;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct GitHubBackupHttpResponse {
    bool ok = false;
    unsigned long statusCode = 0;
    std::string body;
    std::string error;
};

GitHubBackupHttpResponse sendGitHubBackupHttpRequest(const GitHubBackupHttpRequest& request,
                                                     const GitHubBackupProxyOptions& proxyOptions);

}
