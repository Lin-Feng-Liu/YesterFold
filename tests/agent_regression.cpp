// Exercise production storage, inbox and console pages in a disposable test directory.
#include "../src/agent_entry.h"
#include "../src/agent_inbox.h"
#include "../src/crypto.h"
#include "../src/diary_format.h"
#include "../src/metrics.h"
#include "../src/page_agent.h"
#include "../src/page_main.h"
#include "../src/time_utils.h"
#include "../src/ui_render.h"

#include <stdexcept>

namespace {
using Json = nlohmann::json;
std::string report;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void pass(const char* message) { report += std::string("PASS ") + message + "\n"; }

struct Fixture {
    DiaryStore store;
    std::string password = "test-only";
    backup::BackupCoordinator coordinator{std::vector<backup::BackupProvider*>{}};
    backup::SaveCoordinator saver{store, password, "data\\synthetic.enc", coordinator};
};

void key(WORD code) {
    INPUT_RECORD event{};
    event.EventType = KEY_EVENT;
    event.Event.KeyEvent.bKeyDown = TRUE;
    event.Event.KeyEvent.wRepeatCount = 1;
    event.Event.KeyEvent.wVirtualKeyCode = code;
    event.Event.KeyEvent.uChar.UnicodeChar = code;
    DWORD written;
    require(WriteConsoleInputW(g_hIn, &event, 1, &written) && written == 1, "input");
}

void console(int w, int h) {
    SMALL_RECT small{0, 0, 79, 23};
    require(SetConsoleWindowInfo(g_hOut, TRUE, &small), "shrink viewport");
    require(SetConsoleScreenBufferSize(g_hOut, {160, 80}), "resize buffer");
    SMALL_RECT viewport{0, 0, static_cast<SHORT>(w - 1), static_cast<SHORT>(h - 1)};
    require(SetConsoleWindowInfo(g_hOut, TRUE, &viewport), "resize viewport");
    FlushConsoleInputBuffer(g_hIn);
}

void setup(Fixture& f) {
    require(CreateDirectoryA("data", nullptr), "must run in a new test directory");
    f.store.initEmpty();
    f.store.setCounter(13);
    require(f.store.save(f.saver.diaryPath(), f.password), "initial save");
    require(f.store.load(f.saver.diaryPath(), f.password) && f.store.inboxSecret().empty(), "default off");
    require(agent::toggle(f.store, f.saver).saved, "enable");
    require(f.saver.saveWithNewPassword("test-changed").localOk, "change password");
    pass("old schema defaults off, activation and password change");
}

void run(Fixture& f) {
    f.password = "test-changed";
    auto& store = f.store;
    require(store.load(f.saver.diaryPath(), f.password), "open");
    auto lock = CreateFileA(f.saver.diaryPath().c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, 0, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "lock");
    auto failed = agent::collect(store, f.saver, true);
    CloseHandle(lock);
    require(!failed.saved && !failed.error.empty() && store.entryCount() == 0, "rollback on merge failure");
    require(failed.rejected == 1, "isolate corrupt packet");
    auto result = agent::collect(store, f.saver);
    require(result.saved && result.merged == 4 && store.entryCount() == 1, "dedup + merge after retry");
    require(agent::unread(store) == 4 && store.getCounter() == 13, "unread / counter");
    auto metrics = computeMetrics(store);
    require(!metrics.totalEntries && !metrics.avgChars && !metrics.weekCount && !metrics.streak,
            "agent-only day counted as personal activity");
    pass("corruption isolation, failed save rollback, retry, dedup and activity exclusion");

    auto& entry = store.entries()[0];
    auto& rows = entry["segments"];
    require(rows.size() == 4, "row count");
    std::set<std::string> ids;
    bool multiline = false;
    for (const auto& row : rows) {
        const auto& meta = row.at("agent");
        require(meta.at("posted").get<std::string>().size() == 19 &&
                row["time"] == meta.at("posted").get<std::string>().substr(11, 5), "real time stamp");
        if (row["content"] == "今天见面。\n\n第二段") {
            require(meta["name"] == "六月" && meta["source"] == "Codex", "unicode metadata");
            multiline = true;
        }
        ids.insert(meta.at("id").get<std::string>());
    }
    require(multiline && ids.size() == 4, "paragraphs and identities");
    int day = agent::calendarDay("2028/02/29 23:59:59");
    Json boundary{{"merged","2028/02/29 23:59:59"}, {"id", *ids.begin()}};
    require(day > 0 && !agent::eligible(boundary, day - 1) && agent::eligible(boundary, day) &&
            agent::eligible(boundary, agent::calendarDay("2028/03/02 23:59:59")) &&
            !agent::eligible(boundary, agent::calendarDay("2028/03/03 00:00:00")), "calendar cutoff");
    require(agent::calendarDay("2027/02/29 01:00:00") == -1, "invalid day");
    pass("unicode author/source, timestamps, leap day and three calendar days");

    agent::edit(rows[0], "我亲手修订的段落");
    auto protectedRow = rows[0];
    protectedRow["agent"].erase("unread");
    Json handwritten{{"time", "12:34"}, {"content", "六月代写"}};
    rows.push_back(handwritten);
    metrics = computeMetrics(store);
    require(metrics.totalEntries == 1 && metrics.avgChars == 4 && metrics.streak == 1,
            "mixed-day statistics");
    auto exported = formatDiaryPlain(entry);
    auto parsed = parseDiaryPlain(exported);
    require(parsed.size() == 1 && parsed[0]["segments"].size() == 5, "roundtrip");
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& imported = parsed[0]["segments"][i];
        require(imported.at("content") == rows[i]["content"] &&
                agent::byline(imported) == agent::byline(rows[i]), "export byline / content");
        if (agent::attributed(imported)) require(!imported["agent"].contains("id"), "imported withdrawal id");
    }
    auto legacy = parseDiaryPlain("——\n2026/1/2\n\n10：00；\n原文——保留\n\n10:00;\n第二条\n");
    require(legacy.size() == 1 && legacy[0]["segments"].size() == 2 &&
            legacy[0]["segments"][0]["content"] == "原文——保留", "legacy import");
    Json escaped = entry;
    escaped["segments"][0]["content"] = "09:01;\n——\n\\quoted\n\n";
    require(parseDiaryPlain(formatDiaryPlain(escaped)).at(0)["segments"][0]["content"] ==
            escaped["segments"][0]["content"], "escaped structural lines");
    pass("plain text roundtrip, full-width times, protected imports, mixed-day statistics");

    auto before = store.entries();
    require(!agent::withdraw(store, f.saver, ids).saved && store.entries() == before,
            "refuse stale or protected selection as a unit");
    ids.erase(protectedRow["agent"]["id"].get<std::string>());
    lock = CreateFileA(f.saver.diaryPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "withdraw lock");
    auto blocked = agent::withdraw(store, f.saver, ids);
    CloseHandle(lock);
    require(!blocked.saved && store.entries() == before, "rollback failed withdrawal");
    pass("failed withdrawal restores all entries");

    g_hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, 0, nullptr);
    g_hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_EXISTING, 0, nullptr);
    require(SetConsoleMode(g_hIn, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT), "hidden console");
    for (auto size : { COORD{88,24}, COORD{118,31}, COORD{140,45} }) {
        console(size.X, size.Y);
        key('8');
        require(selectMainPage(store, f.saver.diaryPath().c_str(), []{ return false; }, L"") == 7, "shortcut 8");
        key(VK_UP); key(VK_RETURN);
        require(selectMainPage(store, f.saver.diaryPath().c_str(), []{ return false; }, L"") == 8, "last menu item");
        key('9');
        require(selectMainPage(store, f.saver.diaryPath().c_str(), []{ return false; }, L"") == 8, "shortcut 9");
        key(VK_RETURN); key(VK_ESCAPE); key(VK_TAB); key('F'); key(VK_ESCAPE);
        key('R'); key(VK_END); key('R'); key('D'); key(VK_RETURN); key(VK_ESCAPE);
        agentPage(store, f.saver);
        require(store.entries()[0]["segments"].size() == 5 && agent::unread(store) == 0,
                "preview, filter and default cancel");
    }
    key('A'); key('D'); key(VK_UP); key(VK_RETURN); key(VK_ESCAPE);
    agentPage(store, f.saver);
    require(store.entries()[0]["segments"].size() == 2, "batch withdrawal count");
    require(store.entries()[0]["segments"][0] == protectedRow, "protected edited row");
    require(store.entries()[0]["segments"][1] == handwritten, "protected handwriting");
    pass("three console sizes, shortcuts 8/9 and last menu item, preview, filter, range, cancel and protected batch withdrawal");

    require(store.load(f.saver.diaryPath(), f.password), "reload");
    require(agent::append("六月", "Codex", "今天见面。\n\n第二段", "").status == "queued", "retry append");
    require(agent::collect(store, f.saver).merged == 0 && store.entries()[0]["segments"].size() == 2,
            "withdrawn replay");
    require(agent::append("肆月", "", "停用前最后一条", "").status == "queued", "last letter");
    require(agent::toggle(store, f.saver).saved && store.inboxSecret().empty() &&
            store.entries()[0]["segments"].size() == 3, "drain and disable");
    require(agent::append("六月", "", "无法写入", "").status == "disabled", "disabled");
    require(agent::toggle(store, f.saver).saved, "new key");
    require(agent::collect(store, f.saver).merged == 0, "empty after re-enable");
    pass("persistent receipts, drain before off, no hidden delivery after re-enable");
}
}

extern "C" __declspec(dllexport) const char* agentTests(int initialize) {
    report.clear();
    try {
        require(crypto::init(), "init");
        Fixture f;
        if (initialize) setup(f); else run(f);
    } catch (const std::exception& error) {
        report += std::string("FAIL ") + error.what() + "\n";
    }
    return report.c_str();
}
