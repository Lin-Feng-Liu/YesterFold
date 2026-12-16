#include "page_agent.h"

#include "agent_entry.h"
#include "agent_inbox.h"
#include "time_utils.h"
#include "ui_render.h"

#include <algorithm>
#include <set>
#include <vector>

namespace {
struct Row {
    std::string id, posted, merged;
    std::wstring author, content;
    bool recent, eligible, edited, fresh;
};

std::vector<Row> records(DiaryStore& store, int today) {
    std::vector<Row> rows;
    for (auto& entry : store.entries()) {
        for (auto& segment : entry["segments"]) {
            if (!agent::attributed(segment)) continue;
            auto& m = segment["agent"];
            std::string author = m.value("name", "") + "代写";
            std::string source = m.value("source", "");
            if (!source.empty()) author += " · " + source;
            rows.push_back({m.value("id", ""), m.value("posted", ""), m.value("merged", ""),
                            utf8_to_wstring(author), utf8_to_wstring(segment.value("content", "")),
                            agent::recent(m, today), agent::eligible(m, today),
                            m.value("edited", false), m.value("unread", false)});
            m.erase("unread"); // Persisted with the next regular save, including save-and-exit.
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.posted > b.posted;
    });
    return rows;
}

int readKey() {
    INPUT_RECORD event{};
    DWORD read;
    while (ReadConsoleInputW(g_hIn, &event, 1, &read) && read) {
        if (event.EventType == WINDOW_BUFFER_SIZE_EVENT) return MENU_RESIZE;
        if (event.EventType == KEY_EVENT && event.Event.KeyEvent.bKeyDown) {
            wchar_t c = event.Event.KeyEvent.uChar.UnicodeChar;
            if (c >= L'a' && c <= L'z') return c - L'a' + L'A';
            if (c >= L'A' && c <= L'Z') return c;
            return event.Event.KeyEvent.wVirtualKeyCode;
        }
    }
    return VK_ESCAPE;
}

void line(const CenteredRect& box, int row, const std::wstring& text, WORD color = AMBER) {
    writeAtColor(box.x + 3, box.y + row, padOrTrimText(text, box.w - 6), color);
}

int choose(const std::wstring& title, const std::wstring& detail,
           const std::vector<MenuItem>& items, int initial) {
    while (true) {
        auto box = drawTerminalShell(L"AGENT.LOG // LOCAL_DIARY_ENV", true);
        if (box.h < 14 || box.w < 48) return MENU_ESC;
        line(box, 4, title);
        line(box, 6, detail, AMBER_DIM);
        line(box, box.h - 2, L"↑↓ 选择    Enter 确认    Esc 取消", AMBER_DIM);
        int choice = menuSelectScrollableInRegion(box.x + 3, box.y + 8, box.w - 6, box.h - 11, items, initial);
        if (choice != MENU_RESIZE) return choice;
    }
}

bool confirm(const std::wstring& title, const std::wstring& detail, const std::wstring& action) {
    return choose(title, detail, {{action, true}, {L"取消", true}}, 1) == 0;
}

void preview(const Row& row) {
    int top = 0;
    while (true) {
        auto box = drawTerminalShell(L"AGENT.LOG // PREVIEW", true);
        if (box.w < 48 || box.h < 14) return;
        line(box, 4, utf8_to_wstring(row.posted) + L"    " + row.author);
        line(box, 5, row.merged.empty() ? L"文本导入 · 禁止批量撤回" :
             L"首次合并  " + utf8_to_wstring(row.merged) + (row.edited ? L"    已修订 · 受保护" : L""), AMBER_DIM);
        fillLine(box.x + 3, box.y + 6, box.w - 6, L'─', AMBER_DIM);
        std::vector<std::wstring> lines;
        for (const auto& raw : splitDisplayLines(row.content)) {
            if (raw.empty()) lines.emplace_back();
            else {
                auto wrapped = wrapDisplayText(raw, box.w - 8);
                lines.insert(lines.end(), wrapped.begin(), wrapped.end());
            }
        }
        int height = box.h - 11;
        int last = std::max(0, static_cast<int>(lines.size()) - height);
        top = std::clamp(top, 0, last);
        for (int i = 0; i < height && top + i < static_cast<int>(lines.size()); ++i)
            line(box, 8 + i, lines[top + i]);
        line(box, box.h - 2, L"↑↓ 滚动   PgUp/PgDn 翻页   Enter / Esc 返回     " +
             std::to_wstring(top + 1) + L" / " + std::to_wstring(last + 1), AMBER_DIM);
        int key = readKey();
        if (key == VK_ESCAPE || key == VK_RETURN) return;
        if (key == VK_UP) --top;
        if (key == VK_DOWN) ++top;
        if (key == VK_PRIOR) top -= height;
        if (key == VK_NEXT) top += height;
        if (key == VK_HOME) top = 0;
        if (key == VK_END) top = last;
    }
}

std::wstring feedback(const agent::Result& result, const std::wstring& success) {
    if (!result.error.empty()) return utf8_to_wstring(result.error);
    if (result.rejected) return success + L"  ·  异常投递已隔离";
    return success;
}
} // namespace

void agentPage(DiaryStore& store, backup::SaveCoordinator& saver) {
    CONSOLE_CURSOR_INFO cursor{};
    GetConsoleCursorInfo(g_hOut, &cursor);
    auto hidden = cursor;
    hidden.bVisible = FALSE;
    SetConsoleCursorInfo(g_hOut, &hidden);
    bool history = false;
    int index = 0, top = 0, anchor = -1;
    int today = agent::calendarDay(getCurrentTimestampStr());
    auto all = records(store, today);
    std::wstring author, status;
    std::set<std::string> selected;
    auto reset = [&]() {
        selected.clear();
        index = top = 0;
        anchor = -1;
    };
    bool redraw = true;
    CenteredRect box{};
    while (true) {
        int now = agent::calendarDay(getCurrentTimestampStr());
        if (now != today) {
            today = now;
            all = records(store, today);
            reset();
        }
        if (redraw) {
            box = drawTerminalShell(L"AGENT.LOG // LOCAL_DIARY_ENV", true);
            redraw = false;
        }
        if (box.h < 16 || box.w < 58) {
            if (box.h >= 6 && box.w > 8) line(box, 4, L"请放大窗口，Esc 返回");
            if (readKey() == VK_ESCAPE) break;
            redraw = true;
            continue;
        }

        std::vector<const Row*> list;
        for (const auto& row : all) {
            if (!author.empty() && row.author != author) continue;
            if (!history && !row.recent) continue;
            list.push_back(&row);
        }
        int n = static_cast<int>(list.size()), height = box.h - 13;
        index = std::clamp(index, 0, std::max(0, n - 1));
        top = std::clamp(top, std::max(0, index - height + 1), index);
        top = std::min(top, std::max(0, n - height));
        bool enabled = !store.inboxSecret().empty();
        line(box, 4, std::wstring(L"代写管理     ") + (enabled ? L"[ 投递已开启 ]" : L"[ 投递已关闭 ]") +
             L"     " + (history ? L"全部历史" : L"近三天合并") + L"     " + (author.empty() ? L"全部作者" : author));
        line(box, 5, L"按投递时间倒序    " + std::to_wstring(n) + L" 条    已选 " +
             std::to_wstring(selected.size()) + (anchor < 0 ? L"" : L"    移动到另一端再按 R"), AMBER_DIM);
        fillLine(box.x + 3, box.y + 6, box.w - 6, L'─', AMBER_DIM);
        for (int k = 0; k < height; ++k) {
            int i = top + k;
            if (i >= n) {
                std::wstring hint;
                if (!n && !k) hint = !enabled ? L"没有记录。按 O 开启本机加密投递。" :
                    (history ? L"没有符合条件的代写。" : L"近三天没有新合并的代写。按 Tab 查看全部历史。");
                if (!n && k == 2) hint = L"允许本机程序追加，署名由投递者填写。每条最多 600 字。";
                if (!n && k == 3) hint = L"解锁后自动合并。已修订及手写记录不参与撤回。";
                line(box, 7 + k, hint, AMBER_DIM);
                continue;
            }
            const Row& row = *list[i];
            std::wstring check = !row.eligible ? L"[-]" : selected.count(row.id) ? L"[x]" : L"[ ]";
            std::wstring summary = row.content;
            for (auto& c : summary) if (c == L'\n' || c == L'\r' || c == L'\t') c = L' ';
            std::wstring flag = row.edited ? L" 已修订" : row.fresh ? L" 新" : L"";
            line(box, 7 + k, std::wstring(i == index ? L"> " : L"  ") + check + L" " +
                 utf8_to_wstring(row.posted) + L"  " + row.author + flag + L"   " + summary,
                 i == index ? 0x70 : row.eligible ? AMBER : ATTR_NORMAL);
        }
        fillLine(box.x + 3, box.y + box.h - 6, box.w - 6, L'─', AMBER_DIM);
        std::wstring state = status;
        if (state.empty() && n) {
            auto& row = *list[index];
            state = row.merged.empty() ? L"文本导入 · 不可撤回" :
                L"合并于 " + utf8_to_wstring(row.merged) + (row.edited ? L"   已修订 · 受保护" :
                row.eligible ? L"   合并当天及后两天可撤回" : L"   已过撤回期");
        }
        line(box, box.h - 5, state);
        line(box, box.h - 4, L"↑↓ 移动   空格 勾选   A 选当天   R 选区间   D 撤回   Enter 预览", AMBER_DIM);
        line(box, box.h - 3, L"Tab 近期/历史   F 选作者   O 投递开关   Esc 返回", AMBER_DIM);
        line(box, box.h - 2, L">> AGENT LOG READY");
        int key = readKey();
        if (key == MENU_RESIZE) { redraw = true; continue; }
        if (key == VK_ESCAPE) break;
        status.clear();
        if (key == VK_TAB) {
            history = !history;
            reset();
        } else if (key == 'O') {
            redraw = true;
            if (!confirm(enabled ? L"关闭外部代写？" : L"开启外部代写？",
                         enabled ? L"先合并已投递的记录，再停用当前公钥。已入库记录不变。" :
                                   L"本机程序可免确认投递。署名未经验证，接口不提供读取功能。",
                         enabled ? L"关闭代写" : L"开启代写")) continue;
            auto result = agent::toggle(store, saver);
            status = feedback(result, store.inboxSecret().empty() ? L"已关闭投递" : L"已开启加密投递");
            all = records(store, today);
            reset();
        } else if (key == 'F') {
            std::set<std::wstring> names;
            for (const auto& row : all) names.insert(row.author);
            std::vector<MenuItem> items{{L"全部作者", true}};
            for (const auto& name : names) items.push_back({name, true});
            int choice = choose(L"筛选作者", L"更换筛选条件后清空已勾选项。", items, 0);
            redraw = true;
            if (choice < 0) continue;
            author = choice == 0 ? L"" : items[choice].text;
            reset();
        } else if (!n) continue;
        else if (key == VK_UP) --index;
        else if (key == VK_DOWN) ++index;
        else if (key == VK_HOME) index = 0;
        else if (key == VK_END) index = n - 1;
        else if (key == VK_PRIOR) index -= height;
        else if (key == VK_NEXT) index += height;
        else if (key == VK_RETURN) {
            preview(*list[index]);
            redraw = true;
        } else if (key == VK_SPACE && list[index]->eligible) {
            const auto& id = list[index]->id;
            if (!selected.erase(id)) selected.insert(id);
        } else if (key == 'A') {
            auto day = list[index]->posted.substr(0, 10);
            bool add = false;
            for (auto r : list) {
                if (r->eligible && r->posted.substr(0, 10) == day && !selected.count(r->id)) add = true;
            }
            for (auto r : list) {
                if (!r->eligible || r->posted.substr(0, 10) != day) continue;
                if (add) selected.insert(r->id);
                else selected.erase(r->id);
            }
        } else if (key == 'R') {
            if (anchor < 0) anchor = index;
            else {
                for (int i = std::min(anchor, index); i <= std::max(anchor, index); ++i)
                    if (list[i]->eligible) selected.insert(list[i]->id);
                anchor = -1;
            }
        } else if (key == 'D') {
            if (selected.empty()) { status = L"请先勾选可撤回的记录。"; continue; }
            std::wstring first, last;
            for (auto r : list) if (selected.count(r->id)) {
                if (last.empty()) last = utf8_to_wstring(r->posted);
                first = utf8_to_wstring(r->posted);
            }
            redraw = true;
            if (!confirm(L"撤回已勾选的 " + std::to_wstring(selected.size()) +
                         L" 条代写？手写和已修订记录保留。", first + L"  至  " + last, L"确认撤回")) continue;
            auto result = agent::withdraw(store, saver, selected);
            status = feedback(result, L"已撤回 " + std::to_wstring(selected.size()) + L" 条代写。");
            all = records(store, agent::calendarDay(getCurrentTimestampStr()));
            reset();
        }
    }
    SetConsoleCursorInfo(g_hOut, &cursor);
}
