#include "page_backup.h"

#include "backup/backup_coordinator.h"
#include "backup/backup_profile_store.h"
#include "backup/save_coordinator.h"
#include "backup/github_backup/github_backup_config.h"
#include "backup/github_backup/github_backup_secret.h"
#include "backup/github_backup/github_backup_state.h"
#include "page_auth.h"
#include "page_status.h"
#include "ui_render.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {

namespace gh = github_backup;

int displayColumns(const std::wstring& text) {
    int columns = 0;
    for (wchar_t ch : text) columns += wcharWidth(ch);
    return columns;
}

std::wstring valueOrUnset(const std::string& value) {
    return value.empty() ? L"未设置" : utf8_to_wstring(value);
}

std::wstring providerLabel(backup::BackupProviderKind kind) {
    switch (kind) {
        case backup::BackupProviderKind::GitHub:
            return L"GitHub";
        case backup::BackupProviderKind::None:
        default:
            return L"未选择";
    }
}

std::wstring triggerLabel(backup::BackupTrigger trigger) {
    switch (trigger) {
        case backup::BackupTrigger::AfterTodayEdit:
            return L"写入 / 编辑今日后";
        case backup::BackupTrigger::OnExit:
            return L"保存并退出时";
        case backup::BackupTrigger::AfterEveryLocalSave:
            return L"每次本地保存后";
        case backup::BackupTrigger::Manual:
        default:
            return L"手动备份";
    }
}

std::wstring proxyLabel(const gh::GitHubBackupConfig& config) {
    if (config.proxyMode == gh::GitHubBackupProxyMode::ManualHttp) {
        if (config.proxyUrl.empty()) return L"手动 HTTP 代理";
        return L"手动 HTTP 代理: " + utf8_to_wstring(config.proxyUrl);
    }
    return L"不使用";
}

std::wstring tokenLabel() {
    return gh::hasGitHubBackupToken() ? L"已设置" : L"未设置";
}

bool isGitHubConfigured(const gh::GitHubBackupConfig& config) {
    return !config.owner.empty() &&
           !config.repo.empty() &&
           !config.branch.empty() &&
           !config.remotePath.empty();
}

std::wstring githubProviderStatus(const backup::BackupProfile& profile,
                                  const gh::GitHubBackupConfig& config) {
    std::vector<std::wstring> parts;
    if (profile.enabled && profile.activeProvider == backup::BackupProviderKind::GitHub) {
        parts.push_back(L"已启用");
    }
    parts.push_back(isGitHubConfigured(config) ? L"已配置" : L"未配置");

    std::wstring result;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) result += L" / ";
        result += parts[i];
    }
    return result;
}

std::wstring menuLine(const std::wstring& text, int width) {
    return fitTextToWidth(text, std::max(1, width - 2));
}

void showBackupMessage(const std::wstring& title,
                       const std::vector<std::wstring>& lines) {
    showFullScreenMessage(title, lines, L"按任意键继续...");
    pauseScreen();
    resetFooterHintRegion();
}

void showBackupResult(const std::wstring& title, const backup::BackupResult& result) {
    std::wstring line = result.message.empty()
        ? (result.ok ? L"操作完成。" : L"操作失败。")
        : utf8_to_wstring(result.message);
    showBackupMessage(title, {line});
}

struct ConfigInputLayout {
    CenteredRect shell;
    int inputX;
    int inputY;
    int inputW;
};

void paintConfigInputLine(const ConfigInputLayout& layout, const std::wstring& draft) {
    std::wstring shown = fitTextToWidth(draft, layout.inputW);
    writeAtColor(layout.inputX, layout.inputY, padOrTrimText(shown, layout.inputW), AMBER);

    int cursorOffset = std::min(layout.inputW - 1, displayColumns(shown));
    COORD cursorPos = {
        static_cast<SHORT>(layout.inputX + cursorOffset),
        static_cast<SHORT>(layout.inputY)
    };
    SetConsoleCursorPosition(g_hOut, cursorPos);
}

ConfigInputLayout renderConfigInputPage(const std::wstring& title,
                                        const std::wstring& label,
                                        const std::wstring& draft,
                                        const std::wstring& footer) {
    CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
    int boxX = shell.x + 10;
    int boxY = shell.y + 8;
    int boxW = shell.w - 20;
    int boxH = 10;
    if (boxW < 60) boxW = shell.w - 12;
    if (boxX + boxW >= shell.x + shell.w) boxX = shell.x + 6;

    drawSingleBox(boxX, boxY, boxW, boxH);
    writeAtColor(boxX + 2, boxY - 1, L"[ " + title + L" ]", AMBER_DIM);
    writeAtColor(boxX + 3, boxY + 2, label, AMBER_DIM);

    int inputX = boxX + 4;
    int inputY = boxY + 5;
    int inputW = boxW - 8;
    drawSingleBox(inputX - 1, inputY - 1, inputW + 2, 3);

    setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
    writeAtColor(shell.x + 2, shell.y + shell.h - 3, L"输入配置值，Enter 保存。", AMBER_DIM);
    writeFooterHint(footer, AMBER);

    ConfigInputLayout layout{shell, inputX, inputY, inputW};
    paintConfigInputLine(layout, draft);
    return layout;
}

InputResult readConfigValue(const std::wstring& title,
                            const std::wstring& label,
                            const std::string& currentValue,
                            bool allowEmpty) {
    DWORD oldMode = 0;
    GetConsoleMode(g_hIn, &oldMode);
    SetConsoleMode(g_hIn, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT);

    CONSOLE_CURSOR_INFO oldCursorInfo{};
    GetConsoleCursorInfo(g_hOut, &oldCursorInfo);
    CONSOLE_CURSOR_INFO visibleCursor = oldCursorInfo;
    visibleCursor.bVisible = TRUE;
    SetConsoleCursorInfo(g_hOut, &visibleCursor);

    std::wstring draft = utf8_to_wstring(currentValue);
    std::wstring footer = L"Enter保存  Esc取消";
    ConfigInputLayout layout = renderConfigInputPage(title, label, draft, footer);

    auto finish = [&](InputResult result) {
        SetConsoleMode(g_hIn, oldMode);
        SetConsoleCursorInfo(g_hOut, &oldCursorInfo);
        resetFooterHintRegion();
        return result;
    };

    while (true) {
        INPUT_RECORD ir{};
        DWORD read = 0;
        if (!ReadConsoleInputW(g_hIn, &ir, 1, &read) || read == 0) continue;
        if (ir.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            layout = renderConfigInputPage(title, label, draft, footer);
            continue;
        }
        if (ir.EventType != KEY_EVENT || !ir.Event.KeyEvent.bKeyDown) continue;

        WORD vk = ir.Event.KeyEvent.wVirtualKeyCode;
        WCHAR ch = ir.Event.KeyEvent.uChar.UnicodeChar;

        if (vk == VK_ESCAPE) {
            return finish({true, "", false});
        }
        if (vk == VK_RETURN) {
            if (!allowEmpty && draft.empty()) {
                footer = L"输入不能为空，Enter保存  Esc取消";
                writeFooterHint(footer, AMBER);
                paintConfigInputLine(layout, draft);
                continue;
            }
            return finish({false, wstring_to_utf8(draft), false});
        }
        if (vk == VK_BACK) {
            if (!draft.empty()) draft.pop_back();
            footer = L"Enter保存  Esc取消";
            writeFooterHint(footer, AMBER);
            paintConfigInputLine(layout, draft);
            continue;
        }
        if (ch >= L' ' && draft.size() < 512) {
            draft.push_back(ch);
            footer = L"Enter保存  Esc取消";
            writeFooterHint(footer, AMBER);
            paintConfigInputLine(layout, draft);
        }
    }
}

bool saveProfileWithMessage(const backup::BackupProfile& profile) {
    if (backup::saveBackupProfile(profile)) return true;
    showBackupMessage(L"BACKUP PROFILE", {L"无法写入备份配置。"});
    return false;
}

bool saveGitHubConfigWithMessage(const gh::GitHubBackupConfig& config) {
    if (gh::saveGitHubBackupConfig(config)) return true;
    showBackupMessage(L"GITHUB CONFIG", {L"无法写入 GitHub 备份配置。"});
    return false;
}

int renderBackupHomePage(const backup::BackupProfile& profile,
                         const gh::GitHubBackupConfig& config,
                         bool hasCloudPassword) {
    CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
    int leftX = shell.x + 6;
    int topY = shell.y + 5;
    int leftW = 42;
    int rightX = leftX + leftW + 4;
    int rightW = shell.x + shell.w - rightX - 6;
    int panelH = 12;
    int menuY = topY + panelH + 1;
    int menuH = shell.y + shell.h - menuY - 4;
    if (menuH < 8) menuH = 8;
    int menuW = shell.w - 16;

    drawSingleBox(leftX, topY, leftW, panelH);
    drawSingleBox(rightX, topY, rightW, panelH);
    drawSingleBox(leftX, menuY, shell.w - 12, menuH);

    writeAtColor(leftX + 2, topY - 1, L"[ CLOUD_BACKUP ]", AMBER_DIM);
    writeAtColor(rightX + 2, topY - 1, L"[ RECENT_STATUS_SCOPE ]", AMBER_DIM);
    writeAtColor(leftX + 2, menuY - 1, L"[ OPERATIONS ]", AMBER_DIM);

    std::vector<std::wstring> statusLines = {
        L"备份方式 : " + providerLabel(profile.activeProvider),
        L"启用状态 : " + std::wstring(profile.enabled ? L"已启用" : L"未启用"),
        L"备份策略 : " + triggerLabel(profile.trigger),
        L"",
        L"Owner    : " + valueOrUnset(config.owner),
        L"Repo     : " + valueOrUnset(config.repo),
        L"Branch   : " + valueOrUnset(config.branch),
        L"Remote   : " + valueOrUnset(config.remotePath),
    };
    writeWrappedPanelLines(leftX + 2, topY + 1, leftW - 4, panelH - 2, statusLines, AMBER);

    gh::GitHubBackupState state = gh::loadGitHubBackupState();
    std::vector<std::wstring> recentLines = {
        L"最近成功 : " + (state.lastSuccessAt.empty() ? L"暂无成功备份" : utf8_to_wstring(state.lastSuccessAt)),
        fitTextToWidth(L"Commit : " + valueOrUnset(state.lastCommitSha), rightW - 4),
        fitTextToWidth(L"Remote : " + valueOrUnset(state.lastRemoteFileSha), rightW - 4),
    };
    // Give errors their own rows so long hashes cannot push them out of the panel.
    writeWrappedPanelLines(rightX + 2, topY + 1, rightW - 4, 6, recentLines, AMBER);
    writeWrappedPanelLines(rightX + 2, topY + 7, rightW - 4, panelH - 8,
                           {L"最近错误 : " + (state.lastError.empty() ? L"无" : utf8_to_wstring(state.lastError))}, AMBER);

    setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
    fillLine(shell.x + 1, shell.y + shell.h - 3, shell.w - 2, L' ', ATTR_NORMAL);
    writeAtColor(shell.x + 2, shell.y + shell.h - 3, L"Enter执行  Esc返回", AMBER_DIM);
    writeFooterHint(L">> CLOUD BACKUP READY", AMBER);

    std::vector<MenuItem> items = {
        {menuLine(L"1. 选择备份方式        GitHub", menuW), true},
        {L"2. 云端配置", true},
        {menuLine(L"3. 备份策略            " + triggerLabel(profile.trigger), menuW), true},
        {menuLine(L"4. 立即备份            " + std::wstring(hasCloudPassword ? L"使用云端密钥" : L"上传当前密文"), menuW), true},
        {menuLine(L"5. 云端备份密钥        " + std::wstring(hasCloudPassword ? L"已设置" : L"未设置"), menuW), true},
        {L"0. 返回", true},
    };

    return menuSelectInRegion(leftX + 2, menuY + 1, menuW, menuH - 2, items, 0);
}

int renderProviderListPage(const backup::BackupProfile& profile,
                           const gh::GitHubBackupConfig& config) {
    CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
    int leftX = shell.x + 6;
    int topY = shell.y + 5;
    int leftW = 42;
    int rightX = leftX + leftW + 4;
    int rightW = shell.x + shell.w - rightX - 6;
    int panelH = 12;
    int menuY = topY + panelH + 1;
    int menuH = shell.y + shell.h - menuY - 4;
    if (menuH < 8) menuH = 8;
    int menuW = shell.w - 16;

    drawSingleBox(leftX, topY, leftW, panelH);
    drawSingleBox(rightX, topY, rightW, panelH);
    drawSingleBox(leftX, menuY, shell.w - 12, menuH);

    writeAtColor(leftX + 2, topY - 1, L"[ BACKUP_PROVIDERS ]", AMBER_DIM);
    writeAtColor(rightX + 2, topY - 1, L"[ PROVIDER_SCOPE ]", AMBER_DIM);
    writeAtColor(leftX + 2, menuY - 1, L"[ CONFIG_TARGETS ]", AMBER_DIM);

    std::vector<std::wstring> providerLines = {
        L"当前启用 : " + providerLabel(profile.activeProvider),
        L"",
        L"这里配置各 Provider 自己的参数。",
        L"选择 active provider 请回到一级菜单。",
        L"",
        L"GitHub : " + githubProviderStatus(profile, config),
        L"OneDrive / 百度网盘 / WebDAV : 未接入",
    };
    writeWrappedPanelLines(leftX + 2, topY + 1, leftW - 4, panelH - 2, providerLines, AMBER);

    std::vector<std::wstring> scopeLines = {
        L"Common Profile : " + utf8_to_wstring(backup::backupProfilePath()),
        L"",
        L"GitHub Config : " + utf8_to_wstring(gh::githubBackupConfigPath()),
        L"GitHub State  : " + utf8_to_wstring(gh::githubBackupStatePath()),
        L"",
        L"OneDrive      : 未接入",
        L"百度网盘      : 未接入",
        L"WebDAV        : 未接入",
    };
    writeWrappedPanelLines(rightX + 2, topY + 1, rightW - 4, panelH - 2, scopeLines, AMBER);

    setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
    fillLine(shell.x + 1, shell.y + shell.h - 3, shell.w - 2, L' ', ATTR_NORMAL);
    writeAtColor(shell.x + 2, shell.y + shell.h - 3, L"Enter配置  Esc返回", AMBER_DIM);
    writeFooterHint(L">> BACKUP PROVIDERS READY", AMBER);

    std::vector<MenuItem> items = {
        {menuLine(L"1. GitHub          " + githubProviderStatus(profile, config), menuW), true},
        {L"2. OneDrive        未接入", true},
        {L"3. 百度网盘        未接入", true},
        {L"4. WebDAV          未接入", true},
        {L"0. 返回", true},
    };

    return menuSelectInRegion(leftX + 2, menuY + 1, menuW, menuH - 2, items, 0);
}

int renderGitHubSettingsPage(const gh::GitHubBackupConfig& config) {
    CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
    int leftX = shell.x + 6;
    int topY = shell.y + 5;
    int leftW = 42;
    int rightX = leftX + leftW + 4;
    int rightW = shell.x + shell.w - rightX - 6;
    int panelH = 12;
    int menuY = topY + panelH + 1;
    int menuBottomLimit = shell.y + shell.h - 4;
    int menuH = menuBottomLimit - menuY + 1;
    if (menuH < 3) menuH = 3;
    int menuW = shell.w - 16;

    drawSingleBox(leftX, topY, leftW, panelH);
    drawSingleBox(rightX, topY, rightW, panelH);
    drawSingleBox(leftX, menuY, shell.w - 12, menuH);

    writeAtColor(leftX + 2, topY - 1, L"[ GITHUB_BACKUP ]", AMBER_DIM);
    writeAtColor(rightX + 2, topY - 1, L"[ TOKEN_POLICY ]", AMBER_DIM);
    writeAtColor(leftX + 2, menuY - 1, L"[ SETTINGS ]", AMBER_DIM);

    std::vector<std::wstring> configLines = {
        L"Owner       : " + valueOrUnset(config.owner),
        L"Repo        : " + valueOrUnset(config.repo),
        L"Branch      : " + valueOrUnset(config.branch),
        L"Remote Path : " + valueOrUnset(config.remotePath),
        L"Proxy       : " + proxyLabel(config),
    };
    writeWrappedPanelLines(leftX + 2, topY + 1, leftW - 4, panelH - 2, configLines, AMBER);

    std::vector<std::wstring> tokenLines = {
        L"Token : " + tokenLabel(),
        L"",
        L"Token 保存到 Windows Credential Manager。",
        L"配置 JSON 不保存 token 明文。",
        L"测试连接会验证 token、仓库和 branch。",
    };
    writeWrappedPanelLines(rightX + 2, topY + 1, rightW - 4, panelH - 2, tokenLines, AMBER);

    setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
    fillLine(shell.x + 1, shell.y + shell.h - 3, shell.w - 2, L' ', ATTR_NORMAL);
    writeAtColor(shell.x + 2, shell.y + shell.h - 3, L"Enter编辑  Esc返回", AMBER_DIM);
    writeFooterHint(L">> GITHUB BACKUP SETTINGS", AMBER);

    std::vector<MenuItem> items = {
        {menuLine(L"1. GitHub Owner        " + valueOrUnset(config.owner), menuW), true},
        {menuLine(L"2. GitHub Repo         " + valueOrUnset(config.repo), menuW), true},
        {menuLine(L"3. Branch              " + valueOrUnset(config.branch), menuW), true},
        {menuLine(L"4. Remote Path         " + valueOrUnset(config.remotePath), menuW), true},
        {menuLine(L"5. Token               " + tokenLabel(), menuW), true},
        {menuLine(L"6. Proxy               " + proxyLabel(config), menuW), true},
        {L"7. 测试连接            真实验证", true},
        {L"0. 返回", true},
    };

    return menuSelectScrollableInRegion(leftX + 2, menuY + 1, menuW, menuH - 2, items, 0);
}

int renderProxyPage(const gh::GitHubBackupConfig& config) {
    CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
    int boxX = shell.x + 8;
    int boxY = shell.y + 6;
    int boxW = shell.w - 16;
    int boxH = shell.h - 11;
    int menuW = boxW - 4;

    drawSingleBox(boxX, boxY, boxW, boxH);
    writeAtColor(boxX + 2, boxY - 1, L"[ GITHUB_PROXY ]", AMBER_DIM);

    std::vector<std::wstring> lines = {
        L"当前代理 : " + proxyLabel(config),
        L"",
        L"代理设置只用于 GitHub HTTPS 请求。",
        L"不会修改系统代理、环境变量或 git config。",
    };
    writeWrappedPanelLines(boxX + 2, boxY + 1, boxW - 4, 6, lines, AMBER);

    setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
    fillLine(shell.x + 1, shell.y + shell.h - 3, shell.w - 2, L' ', ATTR_NORMAL);
    writeAtColor(shell.x + 2, shell.y + shell.h - 3, L"Enter选择  Esc返回", AMBER_DIM);
    writeFooterHint(L">> GITHUB PROXY SETTINGS", AMBER);

    std::vector<MenuItem> items = {
        {L"1. 不使用代理", true},
        {menuLine(L"2. 手动 HTTP 代理      " + valueOrUnset(config.proxyUrl), menuW), true},
        {L"0. 返回", true},
    };

    return menuSelectInRegion(boxX + 2, boxY + 8, menuW, boxH - 10, items, 0);
}

int renderTriggerPage(const backup::BackupProfile& profile) {
    CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
    int boxX = shell.x + 8;
    int boxY = shell.y + 6;
    int boxW = shell.w - 16;
    int boxH = shell.h - 11;

    drawSingleBox(boxX, boxY, boxW, boxH);
    writeAtColor(boxX + 2, boxY - 1, L"[ BACKUP_TRIGGER ]", AMBER_DIM);

    std::vector<std::wstring> lines = {
        L"当前策略 : " + triggerLabel(profile.trigger),
        L"",
        L"自动触发由 SaveCoordinator 完成本地保存后调度。",
        L"本地保存失败时不会触发云备份。",
    };
    writeWrappedPanelLines(boxX + 2, boxY + 1, boxW - 4, 6, lines, AMBER);

    setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
    fillLine(shell.x + 1, shell.y + shell.h - 3, shell.w - 2, L' ', ATTR_NORMAL);
    writeAtColor(shell.x + 2, shell.y + shell.h - 3, L"Enter保存策略  Esc返回", AMBER_DIM);
    writeFooterHint(L">> BACKUP TRIGGER SETTINGS", AMBER);

    std::vector<MenuItem> items = {
        {L"1. 手动备份", true},
        {L"2. 写入 / 编辑今日后备份", true},
        {L"3. 保存并退出时备份", true},
        {L"4. 每次本地保存后备份", true},
        {L"0. 返回", true},
    };

    int startIdx = 0;
    switch (profile.trigger) {
        case backup::BackupTrigger::AfterTodayEdit:
            startIdx = 1;
            break;
        case backup::BackupTrigger::OnExit:
            startIdx = 2;
            break;
        case backup::BackupTrigger::AfterEveryLocalSave:
            startIdx = 3;
            break;
        case backup::BackupTrigger::Manual:
        default:
            startIdx = 0;
            break;
    }

    return menuSelectInRegion(boxX + 2, boxY + 8, boxW - 4, boxH - 10, items, startIdx);
}

void cloudBackupPasswordPage(backup::SaveCoordinator& saver) {
    while (true) {
        bool hasPassword = saver.hasCloudBackupPassword();
        CenteredRect shell = drawTerminalShell(L"CLOUD.BACKUP // LOCAL_DIARY_ENV", true);
        int boxX = shell.x + 8;
        int boxY = shell.y + 6;
        int boxW = shell.w - 16;
        int boxH = shell.h - 11;
        drawSingleBox(boxX, boxY, boxW, boxH);
        writeAtColor(boxX + 2, boxY - 1, L"[ CLOUD_BACKUP_KEY ]", AMBER_DIM);
        writeWrappedPanelLines(boxX + 2, boxY + 1, boxW - 4, 6, {
            L"云端备份密钥 : " + std::wstring(hasPassword ? L"已设置" : L"未设置"),
            L"密钥随日记加密保存，迁移日记时一同迁移。",
            L"设置后，完整备份使用云端密钥加密，本地登录密码不变。",
            L"清除后，后续备份将使用本地密码加密。",
        }, AMBER);
        setFooterHintRegion(shell.x + 1, shell.y + shell.h - 2, shell.w - 2);
        writeFooterHint(L"Enter执行  Esc返回", AMBER);
        std::vector<MenuItem> items = {
            {hasPassword ? L"1. 更换云端备份密钥" : L"1. 设置云端备份密钥", true},
            {L"2. 清除云端备份密钥", hasPassword},
            {L"0. 返回", true},
        };
        int choice = menuSelectInRegion(boxX + 2, boxY + 8, boxW - 4, boxH - 10, items, 0);
        if (choice == MENU_RESIZE) continue;
        if (choice == MENU_ESC || choice == 2) break;
        if (choice != 0 && choice != 1) continue;

        InputResult verification = readPasswordCancelable(choice == 1
            ? "清除后将使用本地密码备份；输入本地密码确认 (Esc 取消):"
            : "输入本地密码确认身份 (Esc 取消):");
        bool verified = saver.verifyPassword(verification.value);
        gh::clearSensitiveString(verification.value);
        if (verification.cancelled || verification.resized) continue;
        if (!verified) {
            showBackupMessage(L"VERIFY FAILED", {L"本地密码错误，未修改云端密钥。"});
            continue;
        }

        InputResult keyInput{};
        if (choice == 0) {
            keyInput = readCloudBackupPassword(false);
            if (keyInput.cancelled || keyInput.resized) continue;
            if (keyInput.value.empty()) {
                showBackupMessage(L"CLOUD BACKUP KEY", {L"密钥不能为空；停用请使用“清除云端备份密钥”。"});
                continue;
            }
            InputResult confirmation = readCloudBackupPassword(true);
            bool matches = keyInput.value == confirmation.value;
            gh::clearSensitiveString(confirmation.value);
            if (confirmation.cancelled || confirmation.resized || !matches) {
                gh::clearSensitiveString(keyInput.value);
                if (!confirmation.cancelled && !confirmation.resized) {
                    showBackupMessage(L"MISMATCH", {L"两次密钥不一致，未保存。"});
                }
                continue;
            }
        }
        backup::SaveResult result = saver.saveCloudBackupPassword(keyInput.value);
        gh::clearSensitiveString(keyInput.value);
        showBackupMessage(L"CLOUD BACKUP KEY", {
            result.localOk
                ? (choice == 0 ? L"云端备份密钥已保存，本地登录密码不变。" : L"云端密钥已清除，后续备份使用本地密码。")
                : L"保存失败，原云端密钥保持不变。",
            utf8_to_wstring(result.message),
        });
    }
    resetFooterHintRegion();
}

void chooseBackupProvider() {
    backup::BackupProfile profile = backup::loadBackupProfile();
    profile.enabled = true;
    profile.activeProvider = backup::BackupProviderKind::GitHub;
    if (!saveProfileWithMessage(profile)) return;
    showBackupMessage(L"BACKUP PROVIDER", {L"已选择备份方式：GitHub。"});
}

void showProviderUnavailable(const std::wstring& providerName) {
    showBackupMessage(L"PROVIDER NOT READY", {
        providerName + L" 还未接入。",
        L"当前阶段只有 GitHub 可配置。",
    });
}

void triggerPage() {
    while (true) {
        backup::BackupProfile profile = backup::loadBackupProfile();
        int choice = renderTriggerPage(profile);
        if (choice == MENU_RESIZE) continue;
        if (choice == MENU_ESC || choice == 4) break;

        switch (choice) {
            case 0:
                profile.trigger = backup::BackupTrigger::Manual;
                break;
            case 1:
                profile.trigger = backup::BackupTrigger::AfterTodayEdit;
                break;
            case 2:
                profile.trigger = backup::BackupTrigger::OnExit;
                break;
            case 3:
                profile.trigger = backup::BackupTrigger::AfterEveryLocalSave;
                break;
            default:
                continue;
        }

        profile.enabled = true;
        profile.activeProvider = backup::BackupProviderKind::GitHub;
        if (saveProfileWithMessage(profile)) {
            showBackupMessage(L"BACKUP TRIGGER", {L"备份策略已保存：" + triggerLabel(profile.trigger)});
        }
        break;
    }
}

void proxyPage() {
    while (true) {
        gh::GitHubBackupConfig config = gh::loadGitHubBackupConfig();
        int choice = renderProxyPage(config);
        if (choice == MENU_RESIZE) continue;
        if (choice == MENU_ESC || choice == 2) break;

        if (choice == 0) {
            config.proxyMode = gh::GitHubBackupProxyMode::None;
            if (saveGitHubConfigWithMessage(config)) {
                showBackupMessage(L"GITHUB PROXY", {L"已设置为不使用代理。"});
            }
            break;
        }

        if (choice == 1) {
            InputResult res = readConfigValue(L"GITHUB_PROXY",
                                              L"手动 HTTP 代理，例如 http://127.0.0.1:7890",
                                              config.proxyUrl,
                                              false);
            if (res.cancelled || res.resized) continue;
            config.proxyMode = gh::GitHubBackupProxyMode::ManualHttp;
            config.proxyUrl = res.value;
            if (saveGitHubConfigWithMessage(config)) {
                showBackupMessage(L"GITHUB PROXY", {L"手动 HTTP 代理已保存。"});
            }
            break;
        }
    }
}

void saveGitHubTokenPage() {
    InputResult tokenInput = readPasswordCancelable("输入 GitHub token (Esc 取消): ");
    if (tokenInput.cancelled || tokenInput.resized) return;

    if (tokenInput.value.empty()) {
        showBackupMessage(L"GITHUB TOKEN", {L"token 不能为空。"});
        return;
    }

    std::string error;
    bool ok = gh::saveGitHubBackupToken(tokenInput.value, error);
    gh::clearSensitiveString(tokenInput.value);

    if (!ok) {
        showBackupMessage(L"GITHUB TOKEN", {utf8_to_wstring(error)});
        return;
    }

    showBackupMessage(L"GITHUB TOKEN", {L"Token 已保存到 Windows Credential Manager。"});
}

void githubSettingsPage(backup::BackupCoordinator& backupCoordinator) {
    while (true) {
        gh::GitHubBackupConfig config = gh::loadGitHubBackupConfig();
        int choice = renderGitHubSettingsPage(config);
        if (choice == MENU_RESIZE) continue;
        if (choice == MENU_ESC || choice == 7) break;

        if (choice == 0) {
            InputResult res = readConfigValue(L"GITHUB_OWNER", L"GitHub Owner", config.owner, true);
            if (res.cancelled || res.resized) continue;
            config.owner = res.value;
            saveGitHubConfigWithMessage(config);
        } else if (choice == 1) {
            InputResult res = readConfigValue(L"GITHUB_REPO", L"GitHub Repo", config.repo, true);
            if (res.cancelled || res.resized) continue;
            config.repo = res.value;
            saveGitHubConfigWithMessage(config);
        } else if (choice == 2) {
            InputResult res = readConfigValue(L"GITHUB_BRANCH", L"Branch", config.branch, false);
            if (res.cancelled || res.resized) continue;
            config.branch = res.value;
            saveGitHubConfigWithMessage(config);
        } else if (choice == 3) {
            InputResult res = readConfigValue(L"GITHUB_REMOTE_PATH", L"Remote Path", config.remotePath, false);
            if (res.cancelled || res.resized) continue;
            config.remotePath = res.value;
            saveGitHubConfigWithMessage(config);
        } else if (choice == 4) {
            saveGitHubTokenPage();
        } else if (choice == 5) {
            proxyPage();
        } else if (choice == 6) {
            backup::BackupResult result = backupCoordinator.testConnection();
            showBackupResult(L"GITHUB TEST", result);
        }
    }
}

void backupProvidersPage(backup::BackupCoordinator& backupCoordinator) {
    while (true) {
        backup::BackupProfile profile = backup::loadBackupProfile();
        gh::GitHubBackupConfig config = gh::loadGitHubBackupConfig();
        int choice = renderProviderListPage(profile, config);
        if (choice == MENU_RESIZE) continue;
        if (choice == MENU_ESC || choice == 4) break;

        if (choice == 0) {
            githubSettingsPage(backupCoordinator);
        } else if (choice == 1) {
            showProviderUnavailable(L"OneDrive");
        } else if (choice == 2) {
            showProviderUnavailable(L"百度网盘");
        } else if (choice == 3) {
            showProviderUnavailable(L"WebDAV");
        }
    }
}

}

void backupPage(backup::SaveCoordinator& saver, backup::BackupCoordinator& backupCoordinator) {
    while (true) {
        backup::BackupProfile profile = backup::loadBackupProfile();
        gh::GitHubBackupConfig config = gh::loadGitHubBackupConfig();

        int choice = renderBackupHomePage(profile, config, saver.hasCloudBackupPassword());
        if (choice == MENU_RESIZE) continue;
        if (choice == MENU_ESC || choice == 5) break;

        if (choice == 0) {
            chooseBackupProvider();
        } else if (choice == 1) {
            backupProvidersPage(backupCoordinator);
        } else if (choice == 2) {
            triggerPage();
        } else if (choice == 3) {
            backup::BackupResult result = saver.backupNow(backup::SaveReason::ManualBackup);
            showBackupResult(L"BACKUP NOW", result);
        } else if (choice == 4) {
            cloudBackupPasswordPage(saver);
        }
    }

    resetFooterHintRegion();
}
