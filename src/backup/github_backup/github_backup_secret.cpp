#include "github_backup_secret.h"

#include <windows.h>
#include <wincred.h>

namespace github_backup {

namespace {

const wchar_t* TOKEN_TARGET = L"YesterFold.github_backup.token";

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

}

const wchar_t* githubBackupTokenTarget() {
    return TOKEN_TARGET;
}

void clearSensitiveString(std::string& value) {
    if (!value.empty()) {
        SecureZeroMemory(&value[0], value.size());
    }
}

bool saveGitHubBackupToken(const std::string& token, std::string& error) {
    error.clear();
    if (token.empty()) {
        error = "token 不能为空。";
        return false;
    }
    if (token.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        error = "token 过长，无法保存到 Windows Credential Manager。";
        return false;
    }

    std::wstring userName = L"YesterFold";

    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(TOKEN_TARGET);
    credential.CredentialBlobSize = static_cast<DWORD>(token.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(token.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<LPWSTR>(userName.c_str());

    if (!CredWriteW(&credential, 0)) {
        error = "无法保存 token：" + formatWindowsError(GetLastError());
        return false;
    }
    return true;
}

bool readGitHubBackupToken(std::string& token, std::string& error) {
    token.clear();
    error.clear();

    PCREDENTIALW credential = nullptr;
    if (!CredReadW(TOKEN_TARGET, CRED_TYPE_GENERIC, 0, &credential)) {
        DWORD code = GetLastError();
        if (code == ERROR_NOT_FOUND) {
            error = "token 未设置。";
        } else {
            error = "无法读取 token：" + formatWindowsError(code);
        }
        return false;
    }

    if (!credential || !credential->CredentialBlob || credential->CredentialBlobSize == 0) {
        if (credential) CredFree(credential);
        error = "token 未设置。";
        return false;
    }

    token.assign(reinterpret_cast<const char*>(credential->CredentialBlob),
                 static_cast<size_t>(credential->CredentialBlobSize));
    CredFree(credential);
    return true;
}

bool hasGitHubBackupToken() {
    std::string token;
    std::string error;
    bool ok = readGitHubBackupToken(token, error);
    clearSensitiveString(token);
    return ok;
}

bool deleteGitHubBackupToken(std::string& error) {
    error.clear();
    if (!CredDeleteW(TOKEN_TARGET, CRED_TYPE_GENERIC, 0)) {
        DWORD code = GetLastError();
        if (code == ERROR_NOT_FOUND) return true;
        error = "无法删除 token：" + formatWindowsError(code);
        return false;
    }
    return true;
}

}
