// Runs against synthetic data in a fresh working directory, never a user's diary.
#include "../src/crypto.h"
#include "../src/diary_store.h"
#include "../src/backup/save_coordinator.h"
#include "../src/backup/github_backup/github_backup_provider.h"
#include "../src/page_backup.cpp"

#include <fstream>
#include <stdexcept>
#include <iterator>

namespace {

std::string report;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void passed(const char* message) {
    report += std::string("PASS ") + message + "\n";
}

bool exists(const std::string& path) {
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

int directoryEntries(const std::string& path) {
    WIN32_FIND_DATAA item{};
    HANDLE handle = FindFirstFileA((path + "\\*").c_str(), &item);
    if (handle == INVALID_HANDLE_VALUE) return 0;
    int count = 0;
    do {
        std::string name = item.cFileName;
        if (name != "." && name != "..") ++count;
    } while (FindNextFileA(handle, &item));
    FindClose(handle);
    return count;
}

std::string readBytes(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

struct RecordingProvider : backup::BackupProvider {
    int uploads = 0;
    int failures = 0;
    bool failUpload = false;
    bool throwUpload = false;
    std::string path;
    std::string bytes;

    backup::BackupProviderKind kind() const override { return backup::BackupProviderKind::GitHub; }
    backup::BackupResult testConnection() override { return {true, "test", true}; }
    backup::BackupResult recordFailure(const std::string& message) override {
        ++failures;
        return {false, message, true};
    }
    backup::BackupResult uploadDiaryFile(const std::string& file, backup::SaveReason) override {
        ++uploads;
        path = file;
        bytes = readBytes(file);
        require(!bytes.empty(), "upload received no ciphertext");
        if (throwUpload) throw std::runtime_error("synthetic failure");
        return {!failUpload, "synthetic upload", true};
    }
};

nlohmann::json decrypt(const std::string& bytes, const std::string& password) {
    auto plain = crypto::decryptFile(reinterpret_cast<const unsigned char*>(bytes.data()),
                                     bytes.size(), password.c_str());
    require(plain.has_value(), "expected password did not decrypt backup");
    return nlohmann::json::parse(*plain);
}

void queueKey(WORD key, wchar_t character = 0, WORD repeats = 1) {
    INPUT_RECORD events[2]{};
    events[0].EventType = KEY_EVENT;
    events[0].Event.KeyEvent.bKeyDown = TRUE;
    events[0].Event.KeyEvent.wRepeatCount = repeats;
    events[0].Event.KeyEvent.wVirtualKeyCode = key;
    events[0].Event.KeyEvent.uChar.UnicodeChar = character;
    events[1] = events[0];
    events[1].Event.KeyEvent.bKeyDown = FALSE;
    events[1].Event.KeyEvent.wRepeatCount = 1;
    DWORD written;
    require(WriteConsoleInputW(g_hIn, events, 2, &written) && written == 2, "queue console input");
}

void queueText(const std::wstring& value) {
    for (wchar_t c : value) queueKey(0, c);
    queueKey(VK_RETURN, L'\r');
}

std::wstring screenText() {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    require(GetConsoleScreenBufferInfo(g_hOut, &info), "read console size");
    std::wstring text(info.dwSize.X * info.dwSize.Y, L' ');
    DWORD read;
    require(ReadConsoleOutputCharacterW(g_hOut, text.data(), static_cast<DWORD>(text.size()),
                                        {0, 0}, &read), "read console output");
    return text;
}

void testUi(backup::SaveCoordinator& saver, backup::BackupProfile& profile) {
    // The runner supplies a private hidden console; no user window is attached.
    g_hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    g_hOut = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CONSOLE_TEXTMODE_BUFFER, nullptr);
    require(g_hIn != INVALID_HANDLE_VALUE && g_hOut != INVALID_HANDLE_VALUE, "create test console");
    require(SetConsoleMode(g_hIn, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT), "console input mode");
    gh::GitHubBackupConfig config;
    gh::GitHubBackupState state;
    state.lastSuccessAt = "2026-09-20 12:34:56";
    state.lastCommitSha = std::string(40, 'a');
    state.lastRemoteFileSha = std::string(40, 'b');
    state.lastError = "SYNTHETIC_ERROR";
    require(gh::saveGitHubBackupState(state), "save synthetic UI status");
    for (COORD size : {COORD{118, 31}, COORD{100, 31}, COORD{140, 40}}) {
        SMALL_RECT small = {0, 0, 79, 23};
        require(SetConsoleWindowInfo(g_hOut, TRUE, &small), "shrink console viewport");
        require(SetConsoleScreenBufferSize(g_hOut, size), "resize console buffer");
        SMALL_RECT window = {0, 0, static_cast<SHORT>(size.X - 1), static_cast<SHORT>(size.Y - 1)};
        require(SetConsoleWindowInfo(g_hOut, TRUE, &window), "resize console viewport");
        FlushConsoleInputBuffer(g_hIn);
        queueKey(VK_ESCAPE);
        require(renderBackupHomePage(profile, config, true) == MENU_ESC, "home Esc navigation");
        auto text = screenText();
        require(text.find(L"[ RECENT_STATUS_SCOPE ]") != std::wstring::npos, "status panel title missing");
        require(text.find(L"[ CONFIG_SCOPE ]") == std::wstring::npos, "old config panel remains");
        require(text.find(L"Commit") != std::wstring::npos && text.find(L"Remote") != std::wstring::npos,
                "backup hashes missing after resize");
        require(text.find(L"SYNTHETIC_ERROR") != std::wstring::npos, "recent error hidden by hashes");
    }
    passed("backup home renders recent status at 118x31, 100x31 and 140x40");

    FlushConsoleInputBuffer(g_hIn);
    queueKey(0, L'x', 250);
    queueKey(VK_RETURN, L'\r');
    auto input = readCloudBackupPassword(false);
    if (input.value != std::string(250, 'x')) {
        throw std::runtime_error("250-character input truncated to " + std::to_string(input.value.size()));
    }
    require(screenText().find(std::wstring(8, L'x')) == std::wstring::npos, "password visibly echoed");
    FlushConsoleInputBuffer(g_hIn);
    queueText(L"short-key!");
    require(readCloudBackupPassword(true).value == "short-key!", "10-character password input");
    FlushConsoleInputBuffer(g_hIn);
    queueKey(0, L'a');
    INPUT_RECORD resize{};
    resize.EventType = WINDOW_BUFFER_SIZE_EVENT;
    resize.Event.WindowBufferSizeEvent.dwSize = {140, 40};
    DWORD written;
    WriteConsoleInputW(g_hIn, &resize, 1, &written);
    queueText(L"bc");
    require(readCloudBackupPassword(false).value == "abc", "resize discarded password draft");
    FlushConsoleInputBuffer(g_hIn);
    queueKey(0, L'x');
    queueKey(VK_ESCAPE);
    input = readCloudBackupPassword(false);
    require(input.cancelled && input.value.empty(), "Esc did not cancel secret input");
    passed("hidden 10/250-character password input, resize preservation and Esc cancellation");

    auto before = readBytes(saver.diaryPath());
    FlushConsoleInputBuffer(g_hIn);
    queueKey('1', L'1');
    queueKey(VK_ESCAPE);
    queueKey(VK_ESCAPE);
    cloudBackupPasswordPage(saver);
    require(before == readBytes(saver.diaryPath()), "cancelled settings changed diary");
    passed("cancelling cloud-key settings leaves local file unchanged");
    CloseHandle(g_hOut);
    CloseHandle(g_hIn);
}

void runTests() {
    require(crypto::init(), "initialize libsodium");
    require(CreateDirectoryA("data", nullptr), "create fixture data directory");
    backup::BackupProfile profile;
    profile.trigger = backup::BackupTrigger::Manual;
    require(backup::saveBackupProfile(profile), "save test profile");
    DiaryStore store;
    store.initEmpty();
    store.addEntry({{"year", 2026}, {"month", 9}, {"day", 20}, {"text", "synthetic diary"}});
    store.setCounter(7);
    store.pushCounterHistory("synthetic timestamp");
    std::string localPassword = "123456";
    RecordingProvider provider;
    backup::BackupCoordinator coordinator({&provider});
    backup::SaveCoordinator saver(store, localPassword, "data\\diary.enc", coordinator);
    require(saver.save(backup::SaveReason::TodayEdit).localOk, "initial local save");
    require(!saver.hasCloudBackupPassword(), "old diary should not require a cloud password");
    require(saver.backupNow().ok && provider.path == saver.diaryPath(), "legacy backup path changed");
    passed("legacy diary and unchanged direct-upload path");

    const std::string cloudPassword(250, 'K');
    require(saver.saveCloudBackupPassword(cloudPassword).localOk, "save cloud password");
    require(localPassword == "123456", "cloud setting changed login password");
    std::string before = readBytes(saver.diaryPath());
    DiaryStore reopened;
    require(reopened.load(saver.diaryPath(), localPassword), "local password no longer opens diary");
    require(reopened.cloudBackupPassword() == cloudPassword, "cloud password did not migrate with diary");
    require(saver.backupNow().ok, "cloud-password backup failed");
    require(provider.path != saver.diaryPath() && provider.path.substr(provider.path.size() - 4) == ".enc",
            "strong backup did not use a separate enc file");
    require(!exists(provider.path), "temporary backup remains after success");
    require(before == readBytes(saver.diaryPath()), "backup altered local ciphertext");
    auto cloudData = decrypt(provider.bytes, cloudPassword);
    require(cloudData == decrypt(before, localPassword), "cloud backup omitted or changed data fields");
    require(cloudData["cloud_backup_password"] == cloudPassword, "cloud backup excluded password field");
    require(!crypto::decryptFile(reinterpret_cast<const unsigned char*>(provider.bytes.data()),
                                 provider.bytes.size(), localPassword.c_str()), "local password opens cloud backup");
    passed("250-character key travels with diary; full cloud payload uses strong password; local bytes unchanged");

    provider.failUpload = true;
    require(!saver.backupNow().ok, "failed upload reported success");
    require(!exists(provider.path), "temporary backup remains after upload failure");
    provider.failUpload = false;
    provider.throwUpload = true;
    require(!saver.backupNow().ok && provider.failures > 0, "upload exception not recorded");
    require(!exists(provider.path), "temporary backup remains after exception");
    provider.throwUpload = false;
    require(before == readBytes(saver.diaryPath()), "upload failure changed local diary");
    passed("upload failure/exception cleanup and local-file preservation");

    char currentDirectory[MAX_PATH + 1];
    require(GetCurrentDirectoryA(sizeof currentDirectory, currentDirectory), "fixture directory");
    const std::string goodTemp = std::string(currentDirectory) + "\\temp";
    require(CreateDirectoryA(goodTemp.c_str(), nullptr), "create fixture temp directory");
    SetEnvironmentVariableA("TMP", (goodTemp + "\\missing").c_str());
    SetEnvironmentVariableA("TEMP", (goodTemp + "\\missing").c_str());
    int uploads = provider.uploads;
    require(!saver.backupNow().ok && provider.uploads == uploads, "temp failure fell back to weak upload");
    SetEnvironmentVariableA("TMP", goodTemp.c_str());
    SetEnvironmentVariableA("TEMP", goodTemp.c_str());
    DiaryStore unloaded;
    unloaded.setCloudBackupPassword(cloudPassword);
    require(!coordinator.backupNow(unloaded, saver.diaryPath()).ok && provider.uploads == uploads,
            "encryption failure fell back to weak upload");
    require(directoryEntries(goodTemp) == 0, "failed preparation left temporary ciphertext");
    passed("temp-file and encryption failures stop upload without fallback");

    for (auto trigger : {backup::BackupTrigger::Manual, backup::BackupTrigger::AfterTodayEdit,
                         backup::BackupTrigger::OnExit, backup::BackupTrigger::AfterEveryLocalSave}) {
        profile.trigger = trigger;
        require(backup::saveBackupProfile(profile), "save trigger");
        for (auto reason : {backup::SaveReason::TodayEdit, backup::SaveReason::DateEdit, backup::SaveReason::Import,
                            backup::SaveReason::AgentMerge, backup::SaveReason::AgentWithdraw, backup::SaveReason::AgentSettings,
                            backup::SaveReason::CounterChange, backup::SaveReason::PasswordChange, backup::SaveReason::Exit}) {
            bool expected = trigger == backup::BackupTrigger::AfterEveryLocalSave ||
                (trigger == backup::BackupTrigger::AfterTodayEdit &&
                 (reason == backup::SaveReason::TodayEdit || reason == backup::SaveReason::AgentMerge ||
                  reason == backup::SaveReason::AgentWithdraw)) ||
                (trigger == backup::BackupTrigger::OnExit && reason == backup::SaveReason::Exit);
            uploads = provider.uploads;
            auto result = saver.save(reason);
            require(result.localOk && result.backup.attempted == expected, "automatic trigger behavior changed");
            require(provider.uploads == uploads + (expected ? 1 : 0), "wrong automatic upload count");
            if (expected) {
                require(decrypt(provider.bytes, cloudPassword)["counter"] == 7, "automatic backup used wrong key");
                require(!exists(provider.path), "automatic backup temp file not cleaned");
            }
        }
    }
    profile.enabled = false;
    require(backup::saveBackupProfile(profile), "disable backup");
    require(!saver.backupNow().attempted, "disabled backup uploaded");
    profile.enabled = true;
    profile.trigger = backup::BackupTrigger::Manual;
    require(backup::saveBackupProfile(profile), "restore manual policy");
    passed("all four policies across personal, agent, settings, password and exit saves, plus disabled backup");

    before = readBytes(saver.diaryPath());
    HANDLE locked = CreateFileA(saver.diaryPath().c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, 0, nullptr);
    require(locked != INVALID_HANDLE_VALUE, "lock synthetic diary");
    uploads = provider.uploads;
    auto failed = saver.saveCloudBackupPassword("new-key");
    auto failedClear = saver.saveCloudBackupPassword("");
    auto failedLocal = saver.saveWithNewPassword("changed-local");
    CloseHandle(locked);
    require(!failed.localOk && !failedClear.localOk && !failedLocal.localOk, "locked diary save succeeded");
    require(store.cloudBackupPassword() == cloudPassword && localPassword == "123456", "failed save changed key");
    require(before == readBytes(saver.diaryPath()) && provider.uploads == uploads, "failed save modified/uploaded diary");
    require(directoryEntries("data") == 2,
            "failed local saves left pending files");
    passed("failed setting/clearing/local-password changes preserve old file and keys");

    require(saver.saveWithNewPassword("new-local").localOk, "change local password");
    require(localPassword == "new-local" && store.cloudBackupPassword() == cloudPassword, "local/cloud key coupling");
    require(saver.saveCloudBackupPassword("short-key!").localOk, "set 10-character cloud password");
    require(saver.backupNow().ok && decrypt(provider.bytes, "short-key!")["cloud_backup_password"] == "short-key!",
            "rotated cloud key not applied");
    require(saver.saveCloudBackupPassword("").localOk && !saver.hasCloudBackupPassword(), "clear cloud password");
    require(saver.backupNow().ok && provider.path == saver.diaryPath(), "clearing did not restore direct upload");
    require(!decrypt(provider.bytes, localPassword).contains("cloud_backup_password"), "clearing left old key in upload");
    passed("independent local/cloud rotation, 10-character key, and clearing removes key before direct upload");

    gh::GitHubBackupProvider github;
    github.recordFailure("synthetic preparation failure");
    require(gh::loadGitHubBackupState().lastError == "synthetic preparation failure", "preparation failure not persisted");
    passed("pre-upload errors use existing GitHub recent-status storage without network access");
    testUi(saver, profile);
}

}

extern "C" __declspec(dllexport) const char* runBackupRegressionTests() {
    report.clear();
    try {
        runTests();
        report += "ALL TESTS PASSED\n";
    } catch (const std::exception& error) {
        report += std::string("FAIL ") + error.what() + "\n";
    }
    return report.c_str();
}
