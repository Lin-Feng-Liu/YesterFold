#include "github_backup_http.h"

#include <windows.h>
#include <winhttp.h>

namespace github_backup {

namespace {

std::wstring utf8ToWide(const std::string& value) {
    if (value.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (size <= 0) return L"";

    std::wstring result(static_cast<size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, &result[0], size);
    return result;
}

std::string formatWindowsError(DWORD code) {
    LPSTR buffer = nullptr;
    DWORD size = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer),
        0,
        nullptr);

    std::string message = "Windows error " + std::to_string(code);
    if (size > 0 && buffer) {
        message = buffer;
        while (!message.empty() && (message.back() == '\r' || message.back() == '\n')) {
            message.pop_back();
        }
    }
    if (buffer) LocalFree(buffer);
    return message;
}

std::wstring buildHeaders(const std::vector<std::pair<std::string, std::string>>& headers) {
    std::string raw;
    for (const auto& header : headers) {
        raw += header.first;
        raw += ": ";
        raw += header.second;
        raw += "\r\n";
    }
    return utf8ToWide(raw);
}

void closeHandle(HINTERNET handle) {
    if (handle) WinHttpCloseHandle(handle);
}

}

GitHubBackupHttpResponse sendGitHubBackupHttpRequest(const GitHubBackupHttpRequest& request,
                                                     const GitHubBackupProxyOptions& proxyOptions) {
    GitHubBackupHttpResponse response;

    if (!proxyOptions.error.empty()) {
        response.error = proxyOptions.error;
        return response;
    }

    std::wstring method = utf8ToWide(request.method);
    std::wstring path = utf8ToWide(request.path);
    std::wstring headers = buildHeaders(request.headers);

    HINTERNET session = WinHttpOpen(
        L"YesterFold/1.0",
        proxyOptions.useProxy ? WINHTTP_ACCESS_TYPE_NAMED_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
        proxyOptions.useProxy ? proxyOptions.winHttpProxy.c_str() : WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!session) {
        response.error = "网络初始化失败：" + formatWindowsError(GetLastError());
        return response;
    }

    WinHttpSetTimeouts(session, 15000, 15000, 30000, 30000);

    HINTERNET connect = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect) {
        response.error = "连接 GitHub 失败：" + formatWindowsError(GetLastError());
        closeHandle(session);
        return response;
    }

    HINTERNET httpRequest = WinHttpOpenRequest(
        connect,
        method.c_str(),
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!httpRequest) {
        response.error = "创建 HTTPS 请求失败：" + formatWindowsError(GetLastError());
        closeHandle(connect);
        closeHandle(session);
        return response;
    }

    LPVOID bodyPtr = request.body.empty()
        ? WINHTTP_NO_REQUEST_DATA
        : static_cast<LPVOID>(const_cast<char*>(request.body.data()));
    DWORD bodySize = static_cast<DWORD>(request.body.size());

    BOOL sent = WinHttpSendRequest(
        httpRequest,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        headers.empty() ? 0 : static_cast<DWORD>(-1L),
        bodyPtr,
        bodySize,
        bodySize,
        0);
    if (!sent) {
        response.error = "发送 HTTPS 请求失败：" + formatWindowsError(GetLastError());
        closeHandle(httpRequest);
        closeHandle(connect);
        closeHandle(session);
        return response;
    }

    if (!WinHttpReceiveResponse(httpRequest, nullptr)) {
        response.error = "接收 GitHub 响应失败：" + formatWindowsError(GetLastError());
        closeHandle(httpRequest);
        closeHandle(connect);
        closeHandle(session);
        return response;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (WinHttpQueryHeaders(httpRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &status,
                            &statusSize,
                            WINHTTP_NO_HEADER_INDEX)) {
        response.statusCode = status;
    }

    while (true) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(httpRequest, &available)) {
            response.error = "读取响应失败：" + formatWindowsError(GetLastError());
            break;
        }
        if (available == 0) break;

        std::string chunk;
        chunk.resize(available);
        DWORD read = 0;
        if (!WinHttpReadData(httpRequest, &chunk[0], available, &read)) {
            response.error = "读取响应失败：" + formatWindowsError(GetLastError());
            break;
        }
        chunk.resize(read);
        response.body += chunk;
    }

    response.ok = response.error.empty();

    closeHandle(httpRequest);
    closeHandle(connect);
    closeHandle(session);
    return response;
}

}
