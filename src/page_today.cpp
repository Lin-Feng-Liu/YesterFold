#include "page_today.h"

#include "backup/save_coordinator.h"
#include "diary_editor.h"
#include "diary_store.h"
#include "agent_entry.h"
#include "page_status.h"
#include "time_utils.h"
#include "ui_render.h"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace {

bool hasNewContent(const std::wstring& content) {
    return content.find_first_not_of(L"\r\n ") != std::wstring::npos;
}

std::vector<std::wstring> buildTodayHistory(const DiaryStore& store, int entryIdx,
                                           int excludedSegment = -1) {
    std::vector<std::wstring> lines;
    if (entryIdx < 0) return lines;
    const auto& segments = store.entries()[entryIdx]["segments"];
    for (size_t i = 0; i < segments.size(); ++i) {
        if (static_cast<int>(i) == excludedSegment) continue;
        const auto& segment = segments[i];
        lines.push_back(L"[" + utf8_to_wstring(segment.value("time", "")) + L"]" +
                        utf8_to_wstring(agent::byline(segment)));
        auto contentLines = splitDisplayLines(utf8_to_wstring(segment.value("content", "")), L"  ");
        if (contentLines.empty()) contentLines.push_back(L"  ");
        lines.insert(lines.end(), contentLines.begin(), contentLines.end());
        lines.push_back(L"");
    }
    return lines;
}

// The candidate is visible to the existing save/backup flow, but a failed local
// save restores the committed model. Unsaved append text never enters the store.
backup::SaveResult saveTodayContent(DiaryStore& store, backup::SaveCoordinator& saver,
                                   int year, int month, int day, const std::string& time,
                                   const std::wstring& content, int segmentIdx = -1) {
    int entryIdx = store.findEntry(year, month, day);
    bool isNew = entryIdx < 0;
    nlohmann::json original;
    if (isNew) {
        store.addEntry({{"year", year}, {"month", month}, {"day", day},
                        {"segments", nlohmann::json::array()}});
        entryIdx = static_cast<int>(store.entryCount()) - 1;
    } else {
        original = store.entries()[entryIdx];
    }

    auto& segments = store.entries()[entryIdx]["segments"];
    if (segmentIdx < 0) {
        segments.push_back({{"time", time}, {"content", wstring_to_utf8(content)}});
    } else {
        agent::edit(segments[segmentIdx], wstring_to_utf8(content));
    }
    backup::SaveResult result = saver.save(backup::SaveReason::TodayEdit);
    if (!result.localOk) {
        if (isNew) store.removeEntry(entryIdx);
        else store.updateEntry(entryIdx, original);
    }
    return result;
}

void showSaveProblem(const backup::SaveResult& result) {
    if (!result.localOk || (result.backup.attempted && !result.backup.ok)) {
        showFullScreenMessage(result.localOk ? L"SAVE COMPLETE" : L"SAVE FAILED",
                              {utf8_to_wstring(result.message)});
        pauseScreen();
    }
}

int selectTodaySegment(const nlohmann::json& entry, const std::function<void()>& redrawParent) {
    const auto& segments = entry["segments"];
    std::vector<MenuItem> items;
    for (size_t i = 0; i < segments.size(); ++i) {
        std::wstring summary = utf8_to_wstring(segments[i].value("content", ""));
        std::replace(summary.begin(), summary.end(), L'\r', L' ');
        std::replace(summary.begin(), summary.end(), L'\n', L' ');
        std::replace(summary.begin(), summary.end(), L'\t', L' ');
        size_t first = summary.find_first_not_of(L' ');
        summary = first == std::wstring::npos ? L"(空内容)" : summary.substr(first);
        items.push_back({std::to_wstring(i + 1) + L"  [" +
                         utf8_to_wstring(segments[i].value("time", "")) + L"]" +
                         utf8_to_wstring(agent::byline(segments[i])) + L"  " + summary, true});
    }
    items.push_back({L"0. 返回", true});

    while (true) {
        ConsoleViewport view = getConsoleViewport();
        int w = std::min(86, view.w - 4);
        int h = std::min(view.h - 4, std::max(9, static_cast<int>(items.size()) + 5));
        int x = view.x + (view.w - w) / 2;
        int y = view.y + (view.h - h) / 2;
        fillRegion(x, y, w, h, L' ', ATTR_NORMAL);
        drawSingleBox(x, y, w, h);
        writeAtColor(x + 2, y + 1, L"选择要编辑的记录", AMBER);
        writeAtColor(x + 2, y + h - 2,
                     fitTextToWidth(L"↑↓选择  Enter编辑  Esc返回  PgUp/PgDn翻页", w - 4), AMBER_DIM);
        int choice = menuSelectScrollableInRegion(x + 2, y + 3, w - 4, h - 5, items, 0);
        if (choice == MENU_RESIZE) {
            redrawParent();
            continue;
        }
        if (choice == MENU_ESC || choice == static_cast<int>(segments.size())) return -1;
        return choice;
    }
}

} // namespace

void writeOrEditToday(DiaryStore& store, backup::SaveCoordinator& saver) {
    int year, month, day;
    getCurrentDate(year, month, day);
    const std::string currentTime = getCurrentTimeStr();
    const std::wstring date = utf8_to_wstring(std::to_string(year) + "/" +
                                            std::to_string(month) + "/" + std::to_string(day));
    int entryIdx = store.findEntry(year, month, day);
    bool isNew = entryIdx < 0;
    backup::SaveResult appendSave;

    EditorScreenConfig cfg;
    cfg.panelTitle = isNew ? L"WRITE TODAY" : L"APPEND TODAY";
    cfg.dateLine = L"DATE : " + date;
    cfg.timeLine = L"SLOT : " + utf8_to_wstring(currentTime) + L";";
    cfg.modeLine = isNew ? L"MODE : CREATE NEW ENTRY" : L"MODE : APPEND NEW SEGMENT";
    cfg.historyLines = buildTodayHistory(store, entryIdx);
    cfg.adaptiveHistory = true;
    cfg.emptyHistoryText = L"TODAY LOG EMPTY. START WRITING.";
    cfg.projectBufferToHistory = true;
    cfg.livePreviewTime = utf8_to_wstring(currentTime);
    cfg.minEditInnerH = 5;
    cfg.confirmExitWhenBufferNotEmpty = true;
    cfg.trySave = [&](const std::wstring& content) {
        if (!hasNewContent(content)) return true;
        appendSave = saveTodayContent(store, saver, year, month, day, currentTime, content);
        if (!appendSave.localOk) showSaveProblem(appendSave);
        return appendSave.localOk;
    };
    cfg.onEditRequested = [&](const std::function<void()>& redrawParent) {
        int idx = store.findEntry(year, month, day);
        if (idx >= 0 && !store.entries()[idx]["segments"].empty()) {
            int segmentIdx = selectTodaySegment(store.entries()[idx], redrawParent);
            if (segmentIdx >= 0) {
                const auto& segment = store.entries()[idx]["segments"][segmentIdx];
                const std::string originalTime = segment.value("time", "");
                const std::wstring originalContent = utf8_to_wstring(segment.value("content", ""));
                EditorScreenConfig editCfg;
                editCfg.panelTitle = L"编辑已有记录 #" + std::to_wstring(segmentIdx + 1);
                editCfg.dateLine = L"DATE : " + date;
                editCfg.timeLine = L"原记录时间 : " + utf8_to_wstring(originalTime + agent::byline(segment));
                editCfg.modeLine = L"MODE : UPDATE EXISTING SEGMENT";
                editCfg.historyLines = buildTodayHistory(store, idx, segmentIdx);
                editCfg.adaptiveHistory = true;
                editCfg.emptyHistoryText = L"NO OTHER SEGMENTS FOR THIS DAY.";
                editCfg.minEditInnerH = 5;
                editCfg.confirmDiscardChanges = true;
                editCfg.trySave = [&](const std::wstring& content) {
                    if (content == originalContent) return true;
                    auto result = saveTodayContent(store, saver, year, month, day,
                                                   originalTime, content, segmentIdx);
                    showSaveProblem(result);
                    return result.localOk;
                };
                openDiaryEditor(originalContent, editCfg);
            }
        }
        return buildTodayHistory(store, store.findEntry(year, month, day));
    };

    EditorResult result = openDiaryEditor(L"", cfg);
    if (!result.confirmed) {
        showFullScreenMessage(L"WRITE CANCELLED", {L"[已取消]"});
    } else if (!hasNewContent(result.content)) {
        bool hasEntry = store.findEntry(year, month, day) >= 0;
        showFullScreenMessage(hasEntry ? L"WRITE SKIPPED" : L"WRITE CANCELLED",
                              {hasEntry ? L"[未输入新内容，保留已有记录]" : L"[未输入内容，已取消]"});
    } else {
        showFullScreenMessage(L"WRITE COMPLETE", {utf8_to_wstring(appendSave.message)});
    }
    pauseScreen();
}
