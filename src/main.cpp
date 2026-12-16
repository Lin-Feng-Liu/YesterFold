#include <iostream>
#include <string>
#include <vector>
#include <windows.h>
#include <sodium.h>
#include <shellapi.h>
#include "agent_inbox.h"
#include "page_agent.h"
#include "crypto.h"
#include "diary_store.h"
#include "ui_render.h"
#include "metrics.h"
#include "page_main.h"
#include "page_status.h"
#include "page_auth.h"
#include "page_counter.h"
#include "page_archive.h"
#include "page_transfer.h"
#include "page_today.h"
#include "page_date.h"
#include "page_backup.h"
#include "backup/save_coordinator.h"
#include "backup/github_backup/github_backup_provider.h"

static const char* DIARY_PATH       = "data\\diary.enc";
static const char* EXPORT_TXT_PATH  = "data\\export_diary.txt";
static const char* IMPORT_TXT_PATH  = "data\\import_diary.txt";

static const int MODE_EXIT   = 0;
static const int MODE_SWITCH = 1;

// ─── 主循环 ───

static void mainLoop(DiaryStore& store, std::string& password) {
    github_backup::GitHubBackupProvider githubProvider;
    backup::BackupCoordinator backupCoordinator({&githubProvider});
    backupCoordinator.setBackupStartingCallback([](backup::BackupProviderKind provider,
                                                   backup::SaveReason) {
        if (provider != backup::BackupProviderKind::GitHub) return;
        showFullScreenMessage(L"BACKUP SYNC", {
            L"正在保存至 GitHub...",
            L"请稍候，不要关闭窗口。",
        }, L">> BACKUP SYNC");
    });
    backup::SaveCoordinator saver(store, password, DIARY_PATH, backupCoordinator);

    bool first = true;
    std::wstring notice;
    auto checkInbox = [&]() {
        auto result = agent::collect(store, saver, first);
        first = false;
        auto previous = notice;
        if (!result.error.empty()) notice = utf8_to_wstring(result.error);
        else if (result.rejected) notice = L"异常投递已隔离";
        else if (result.merged) notice.clear();
        return result.saved || notice != previous;
    };
    while (true) {
        checkInbox();
        int choice = selectMainPage(store, DIARY_PATH, checkInbox, notice);
        if (choice == MENU_ESC) {
            continue;
        }

        switch (choice) {
            case 0:  // 写入/编辑今日
                writeOrEditToday(store, saver);
                break;
            case 1:  // 查看全部
                viewAllDiaries(store);
                break;
            case 2:  // 按日期编辑
                editByDate(store, saver);
                break;
            case 3:  // 导出/导入
                exportImportMenu(store, saver, EXPORT_TXT_PATH, IMPORT_TXT_PATH);
                break;
            case 4:  // 修改密码
                changePasswordInteractive(password, saver);
                break;
            case 5:  // 神秘计数器
                counterPage(store, saver);
                break;
            case 6:  // 云端备份
                backupPage(saver, backupCoordinator);
                break;
            case 7:  // 代写管理
                agentPage(store, saver);
                notice.clear();
                break;
            case 8:  // 保存并退出
            {
                backup::SaveResult result = saver.save(backup::SaveReason::Exit);
                if (!result.localOk) {
                    showFullScreenMessage(L"SAVE FAILED", {utf8_to_wstring(result.message)});
                    pauseScreen();
                    break;
                }
                if (result.backup.attempted && !result.backup.ok) {
                    showFullScreenMessage(L"SAVE COMPLETE", {utf8_to_wstring(result.message)});
                    pauseScreen();
                }
                return;
            }
        }
    }
}

// ─── 首次设置 ───

static void firstTimeSetup() {
    std::string pass = readPassword("设置日记密码 (不回显): ");
    std::string passConfirm = readPassword("确认密码: ");
    if (pass != passConfirm) {
        wprintln(L"两次密码不一致，设置失败。");
        exit(1);
    }

    DiaryStore store;
    store.initEmpty();
    if (!store.save(DIARY_PATH, pass)) {
        wprintln(L"保存失败!");
        exit(1);
    }

    sodium_memzero(pass.data(), pass.size());
    sodium_memzero(passConfirm.data(), passConfirm.size());
    showFullScreenMessage(L"SETUP COMPLETE", {L"设置完成! 请重新运行程序登录。"});
}

// ─── 文件工具 ───

static bool fileExists(const char* path) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(path, &fd);
    if (h != INVALID_HANDLE_VALUE) { FindClose(h); return true; }
    return false;
}

// ─── 登录 ───

static int loginLoop() {
    bool diaryExists = fileExists(DIARY_PATH);
    if (!diaryExists) { firstTimeSetup(); pauseScreen(); return MODE_EXIT; }

    const int MAX_ATTEMPTS = 3;
    for (int attempt = 0; attempt < MAX_ATTEMPTS; ++attempt) {
        std::string password = readLoginPassword(attempt, MAX_ATTEMPTS);

        DiaryStore store;
        if (store.load(DIARY_PATH, password)) {
            mainLoop(store, password);
            sodium_memzero(password.data(), password.size());
            return MODE_EXIT;
        }

        showFullScreenMessage(L"ACCESS WARNING", {L"密码错误!"}, L"按任意键继续...");
        sodium_memzero(password.data(), password.size());
        if (attempt < MAX_ATTEMPTS - 1) pauseScreen();
    }
    showFullScreenMessage(L"ACCESS DENIED", {L"尝试次数过多，程序退出。"}, L"按任意键继续...");
    pauseScreen();
    return MODE_EXIT;
}

// ─── 入口 ───

static int postingCommand() {
    // A posting command can be launched from any agent workspace. Never enter
    // login, create a diary, or read any user settings in this process.
    wchar_t path[32768];
    DWORD length = GetModuleFileNameW(nullptr, path, 32768);
    int count = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!length || length >= 32768 || !argv || !crypto::init()) return 1;
    std::wstring directory(path, length);
    directory.resize(directory.find_last_of(L"\\/") + 1);
    std::vector<std::wstring> args(argv + 1, argv + count);
    LocalFree(argv);
    if (!SetCurrentDirectoryW(directory.c_str())) return 1;
    return agent::command(args);
}

int main(int argc, char**) {
    if (argc > 1) return postingCommand();
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    g_hIn  = GetStdHandle(STD_INPUT_HANDLE);
    g_startTick = static_cast<ULONGLONG>(GetTickCount());

    if (!crypto::init()) {
        std::cerr << "加密库初始化失败!" << std::endl;
        pauseScreen();
        return 1;
    }
    CreateDirectoryA("data", nullptr);

    // Two independently unlocked snapshots could overwrite one another on exit.
    HANDLE session = CreateFileW(L"data\\session.lock", GENERIC_WRITE, 0, nullptr,
                                 OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (session == INVALID_HANDLE_VALUE) {
        wprintln(L"日记已在其他窗口打开，或数据目录不可写。");
        return 1;
    }
    loginLoop();
    CloseHandle(session);
    return 0;
}
