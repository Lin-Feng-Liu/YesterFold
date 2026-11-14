// Real today/editor/save flows with synthetic data and an isolated console.
#include "../src/ui_render.h"
#include "../src/crypto.h"
#include "../src/diary_store.h"
#include "../src/backup/backup_profile_store.h"
#include <stdexcept>
#include <fstream>
#include <iterator>

namespace {
HANDLE lockedDiary = INVALID_HANDLE_VALUE;
int acknowledgements = 0;
void acknowledgeTestMessage() {
    ++acknowledgements;
    if (lockedDiary != INVALID_HANDLE_VALUE) {
        CloseHandle(lockedDiary);
        lockedDiary = INVALID_HANDLE_VALUE;
    }
}
}

// Acknowledge status pages without flushing the scripted keys. All editing,
// selection, encryption, model rollback and backup decisions use production code.
#define pauseScreen acknowledgeTestMessage
#include "../src/page_today.cpp"
#undef pauseScreen

namespace {
std::string report;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void passed(const char* message) { report += std::string("PASS ") + message + "\n"; }

void key(WORD vk, wchar_t ch = 0, DWORD modifiers = 0) {
    INPUT_RECORD events[2]{};
    events[0].EventType = KEY_EVENT;
    events[0].Event.KeyEvent.bKeyDown = TRUE;
    events[0].Event.KeyEvent.wRepeatCount = 1;
    events[0].Event.KeyEvent.wVirtualKeyCode = vk;
    events[0].Event.KeyEvent.uChar.UnicodeChar = ch;
    events[0].Event.KeyEvent.dwControlKeyState = modifiers;
    events[1] = events[0];
    events[1].Event.KeyEvent.bKeyDown = FALSE;
    DWORD written;
    require(WriteConsoleInputW(g_hIn, events, 2, &written) && written == 2, "queue input");
}

void text(const std::wstring& value) { for (wchar_t c : value) key(0, c); }
void save() { key(L'S', 0x13, LEFT_CTRL_PRESSED); }
void enter() { key(VK_RETURN, L'\r'); }
void escape() { key(VK_ESCAPE); }

void notifyResize() {
    INPUT_RECORD event{};
    event.EventType = WINDOW_BUFFER_SIZE_EVENT;
    ConsoleViewport view = getConsoleViewport();
    event.Event.WindowBufferSizeEvent.dwSize = {static_cast<SHORT>(view.w), static_cast<SHORT>(view.h)};
    DWORD written;
    require(WriteConsoleInputW(g_hIn, &event, 1, &written) && written == 1, "queue resize notification");
}

std::string bytes(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

struct RecordingProvider : backup::BackupProvider {
    int uploads = 0;
    bool fail = false;
    nlohmann::json uploadedEntries;
    backup::BackupProviderKind kind() const override { return backup::BackupProviderKind::GitHub; }
    backup::BackupResult testConnection() override { return {true, "synthetic", true}; }
    backup::BackupResult recordFailure(const std::string& message) override { return {false, message, true}; }
    backup::BackupResult uploadDiaryFile(const std::string& path, backup::SaveReason reason) override {
        require(reason == backup::SaveReason::TodayEdit, "wrong today backup reason");
        DiaryStore uploaded;
        require(uploaded.load(path, "synthetic-password"), "load synthetic backup");
        uploadedEntries = uploaded.entries();
        ++uploads;
        return {!fail, "synthetic backup", true};
    }
};

struct Fixture {
    DiaryStore store;
    RecordingProvider provider;
    backup::BackupCoordinator coordinator{std::vector<backup::BackupProvider*>{&provider}};
    std::string password = "synthetic-password";
    backup::SaveCoordinator saver{store, password, "data\\synthetic.enc", coordinator};
    int year, month, day;

    Fixture(bool withEntries = true) {
        getCurrentDate(year, month, day);
        store.initEmpty();
        if (withEntries) {
            store.addEntry({{"year", year}, {"month", month}, {"day", day}, {"segments", {
                {{"time", "10:00"}, {"content", "morning"}},
                {{"time", "10:00"}, {"content", "second\n\nline"}},
            }}});
        }
        require(store.save(saver.diaryPath(), password), "save fixture");
        FlushConsoleInputBuffer(g_hIn);
        acknowledgements = 0;
    }

    void run() {
        key(VK_F24);
        writeOrEditToday(store, saver);
        INPUT_RECORD pending[2]{};
        DWORD count;
        do {
            require(ReadConsoleInputW(g_hIn, pending, 1, &count) && count == 1, "read fallback marker");
        } while (pending[0].EventType != KEY_EVENT || !pending[0].Event.KeyEvent.bKeyDown);
        require(pending[0].Event.KeyEvent.wVirtualKeyCode == VK_F24, "page consumed fallback marker");
        DiaryStore reopened;
        require(reopened.load(saver.diaryPath(), password), "reload saved fixture");
        require(reopened.entries() == store.entries(), "disk and model differ");
        FlushConsoleInputBuffer(g_hIn);
    }
};

void configureConsole(int w, int h) {
    SMALL_RECT small{0, 0, 79, 23};
    require(SetConsoleWindowInfo(g_hOut, TRUE, &small), "shrink viewport");
    require(SetConsoleScreenBufferSize(g_hOut, {160, 80}), "resize buffer");
    SMALL_RECT viewport{0, 0, static_cast<SHORT>(w - 1), static_cast<SHORT>(h - 1)};
    require(SetConsoleWindowInfo(g_hOut, TRUE, &viewport), "resize viewport");
}

void runTests() {
    require(crypto::init(), "initialize crypto");
    require(CreateDirectoryA("data", nullptr), "create isolated data directory");
    backup::BackupProfile profile;
    profile.trigger = backup::BackupTrigger::AfterTodayEdit;
    require(backup::saveBackupProfile(profile), "save synthetic backup profile");
    g_hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, 0, nullptr);
    g_hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_EXISTING, 0, nullptr);
    require(g_hIn != INVALID_HANDLE_VALUE && g_hOut != INVALID_HANDLE_VALUE, "attach hidden console");
    require(SetConsoleMode(g_hIn, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT), "input mode");
    configureConsole(118, 31);

    {
        Fixture f;
        auto before = f.store.entries();
        text(L"draft"); key(VK_F2); enter(); text(L" fixed"); save();
        for (int i = 0; i < 5; ++i) key(VK_BACK);
        escape(); f.run();
        require(f.store.entries()[0]["segments"].size() == 2, "edit created a new segment");
        require(f.store.entries()[0]["segments"][0]["content"] == "morning fixed", "old edit missing");
        require(f.store.entries()[0]["segments"][0]["time"] == "10:00", "edit changed time");
        require(f.store.entries()[0]["segments"][1] == before[0]["segments"][1], "other segment changed");
        require(f.provider.uploads == 1 && f.provider.uploadedEntries == f.store.entries(),
                "backup included draft or did not trigger");
        passed("saved edit survives cancelling append; backup excludes draft and empty placeholders");
    }
    {
        Fixture f;
        text(L"甲乙"); key(VK_LEFT); key(VK_F2); enter(); text(L"!"); save(); text(L"一"); save(); f.run();
        require(f.store.entries()[0]["segments"].back()["content"] == wstring_to_utf8(L"甲一乙"),
                "draft/cursor lost during F2 edit");
        require(f.provider.uploads == 2, "append/edit backup count");
        passed("F2 restores append draft and cursor, then saves append normally");
    }
    {
        Fixture f;
        key(VK_F2); key(VK_DOWN); enter(); text(L"!"); save(); save(); f.run();
        require(f.store.entries()[0]["segments"][0]["content"] == "morning", "wrong duplicate-time target");
        require(f.store.entries()[0]["segments"][1]["content"] == "second\n\nline!", "multiline edit lost");
        require(f.provider.uploads == 1, "empty append triggered backup");
        passed("duplicate times target by index; multiline content and blank lines preserved");
    }
    {
        Fixture f;
        auto before = bytes(f.saver.diaryPath());
        key(VK_F2); enter(); save(); key(VK_F2); escape(); save(); f.run();
        require(before == bytes(f.saver.diaryPath()) && f.provider.uploads == 0, "unchanged actions saved");
        passed("unchanged edit, cancelled picker and empty append do not save or back up");
    }
    {
        Fixture f;
        auto before = bytes(f.saver.diaryPath());
        key(VK_F2); enter(); text(L"discard"); escape(); key(VK_UP); enter(); save(); f.run();
        require(before == bytes(f.saver.diaryPath()) && f.provider.uploads == 0, "discard saved edit");
        passed("dirty edit is discarded only after explicit choice");
    }
    {
        Fixture f;
        key(VK_F2); enter(); text(L"!"); escape(); enter(); text(L"?"); escape();
        key(VK_UP); key(VK_UP); enter(); save(); f.run();
        require(f.store.entries()[0]["segments"][0]["content"] == "morning!?", "continue/save prompt failed");
        passed("dirty prompt defaults to continue and can save the same edit");
    }
    {
        Fixture f;
        key(VK_F2); enter(); for (int i = 0; i < 7; ++i) key(VK_BACK); save(); save(); f.run();
        require(f.store.entries()[0]["segments"].size() == 2 &&
                f.store.entries()[0]["segments"][0]["content"] == "", "empty edit deleted record");
        passed("clearing old content preserves its segment and timestamp");
    }
    for (bool editExisting : {false, true}) {
        Fixture f(editExisting);
        lockedDiary = CreateFileA(f.saver.diaryPath().c_str(), GENERIC_READ, FILE_SHARE_READ,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
        require(lockedDiary != INVALID_HANDLE_VALUE, "lock synthetic diary");
        if (editExisting) { key(VK_F2); enter(); }
        text(L"retry"); save(); text(L"!"); save();
        if (editExisting) save();
        f.run();
        require(f.store.entries()[0]["segments"].size() == (editExisting ? 2 : 1), "failed save leaked candidate");
        require(f.store.entries()[0]["segments"][0]["content"] == (editExisting ? "morningretry!" : "retry!"),
                "failed save lost draft");
        require(f.provider.uploads == 1 && acknowledgements == 2, "failed save triggered backup or lost retry");
        passed(editExisting ? "locked edit rolls back model and retries retained draft" :
                              "locked first append removes candidate and retries retained draft");
    }
    {
        Fixture f;
        f.provider.fail = true;
        key(VK_F2); enter(); text(L"!"); save(); save(); f.run();
        require(f.store.entries()[0]["segments"][0]["content"] == "morning!" &&
                f.provider.uploads == 1 && acknowledgements == 2, "cloud failure rolled back local edit");
        passed("cloud failure reports warning and preserves local edit");
    }
    {
        Fixture f(false);
        auto before = bytes(f.saver.diaryPath());
        key(VK_F2); escape(); f.run();
        require(f.store.entryCount() == 0 && before == bytes(f.saver.diaryPath()), "empty F2 mutated store");
        passed("F2 with no saved records keeps the empty store unchanged");
    }
    for (COORD size : {COORD{88, 28}, COORD{140, 45}}) {
        configureConsole(size.X, size.Y);
        Fixture f;
        for (int i = 0; i < 30; ++i) f.store.entries()[0]["segments"].push_back({{"time", "11:00"}, {"content", "list"}});
        require(f.store.save(f.saver.diaryPath(), f.password), "save long-list fixture");
        key(VK_F2); notifyResize(); key(VK_NEXT); key(VK_HOME); enter(); text(L"!");
        escape(); notifyResize(); enter(); save(); save(); f.run();
        require(f.store.entries()[0]["segments"][0]["content"] == "morning!", "modal resize lost edit");
        passed(size.X == 88 ? "88x28 picker and dirty prompt redraw on resize without losing edit" :
                             "140x45 picker and dirty prompt redraw on resize without losing edit");
    }
}
}

extern "C" __declspec(dllexport) const char* runTodayRegressionTests() {
    report.clear();
    try {
        runTests();
        report += "ALL TESTS PASSED\n";
    } catch (const std::exception& error) {
        report += std::string("FAIL ") + error.what() + "\n";
    }
    if (lockedDiary != INVALID_HANDLE_VALUE) {
        CloseHandle(lockedDiary);
        lockedDiary = INVALID_HANDLE_VALUE;
    }
    return report.c_str();
}
