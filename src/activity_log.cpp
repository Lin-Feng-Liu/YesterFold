#include "activity_log.h"

#include "diary_store.h"
#include "agent_entry.h"
#include "ui_render.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

namespace {

static const wchar_t* monthNames[] = {
    L"", L"JANUARY", L"FEBRUARY", L"MARCH", L"APRIL",
    L"MAY", L"JUNE", L"JULY", L"AUGUST",
    L"SEPTEMBER", L"OCTOBER", L"NOVEMBER", L"DECEMBER"
};

bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int daysInMonthForActivity(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 30;
    if (month == 2 && isLeapYear(year)) return 29;
    return days[month - 1];
}

int entryTotalChars(const nlohmann::json& entry) {
    if (!entry.contains("segments") || !entry["segments"].is_array()) return 0;

    int total = 0;
    for (const auto& seg : entry["segments"]) {
        if (agent::attributed(seg)) continue;
        std::string content = seg.value("content", "");
        for (unsigned char c : content) {
            if ((c & 0xC0) != 0x80) total++;
        }
    }
    return total;
}

std::wstring buildActivityTitle(const MonthActivity& activity,
                                const ActivityLogRenderOptions& options) {
    if (options.titleUsesMonthName && activity.month >= 1 && activity.month <= 12) {
        return L"[ " + std::wstring(monthNames[activity.month]) + L" ACTIVITY LOG ]";
    }

    std::wstringstream ss;
    ss << L"[ " << activity.year << L" / " << activity.month << L" ACTIVITY LOG ]";
    return ss.str();
}

int displayWidth(const std::wstring& text) {
    int width = 0;
    for (wchar_t ch : text) width += wcharWidth(ch);
    return width;
}

std::vector<std::wstring> buildStatLines(const MonthActivity& activity,
                                         const ActivityLogRenderOptions& options) {
    std::vector<std::wstring> lines;
    lines.push_back(L"TOTAL: " + std::to_wstring(activity.totalEntries));
    if (options.showStreak) {
        lines.push_back(L"STREAK: " + std::to_wstring(options.streak));
    }
    lines.push_back(L"AVG: " + std::to_wstring(activity.avgChars));
    return lines;
}

int daysInActivityWeek(const MonthActivity& activity, int week) {
    int firstDay = week * 7;
    if (firstDay >= activity.daysInMonth) return 0;
    return std::min(7, activity.daysInMonth - firstDay);
}

int activityRowWidth(const MonthActivity& activity, int week) {
    std::wstringstream ss;
    ss << L"WEEK " << (week + 1) << L": ";
    return displayWidth(ss.str()) + daysInActivityWeek(activity, week) * 2 + 2;
}

int maxActivityRowWidth(const MonthActivity& activity) {
    int width = 0;
    for (int week = 0; week < activity.weeks; ++week) {
        width = std::max(width, activityRowWidth(activity, week));
    }
    return width;
}

} // namespace

MonthActivity computeMonthActivity(const DiaryStore& store, int year, int month) {
    MonthActivity activity{};
    activity.year = year;
    activity.month = month;
    activity.daysInMonth = daysInMonthForActivity(year, month);
    activity.weeks = (activity.daysInMonth + 6) / 7;

    for (int day = 1; day <= activity.daysInMonth; ++day) {
        int idx = store.findEntry(year, month, day);
        if (idx < 0 || !agent::hasHandwriting(store.entries()[idx])) continue;

        int chars = entryTotalChars(store.entries()[idx]);
        activity.dayChars[day - 1] = chars;
        activity.totalEntries++;
        activity.totalChars += chars;
        activity.maxChars = std::max(activity.maxChars, chars);
    }

    int divisor = std::max(1, activity.maxChars);
    for (int day = 0; day < activity.daysInMonth; ++day) {
        int chars = activity.dayChars[day];
        if (chars == 0) {
            activity.levels[day] = 0;
            continue;
        }

        double ratio = static_cast<double>(chars) / static_cast<double>(divisor);
        if (ratio <= 0.25)      activity.levels[day] = 1;
        else if (ratio <= 0.50) activity.levels[day] = 2;
        else if (ratio <= 0.75) activity.levels[day] = 3;
        else                    activity.levels[day] = 4;
    }

    activity.avgChars = activity.totalEntries > 0
        ? activity.totalChars / activity.totalEntries
        : 0;

    return activity;
}

int monthActivityLogHeight(const MonthActivity& activity, const ActivityLogRenderOptions& options) {
    int height = activity.weeks;
    if (options.density == ActivityLogDensity::Compact) {
        return height + 1;
    }

    if (options.showTitle) height += 2;
    if (options.showStats) {
        height += 2;
    }
    return height;
}

void drawMonthActivityLog(int x,
                          int y,
                          int width,
                          const MonthActivity& activity,
                          const ActivityLogRenderOptions& options) {
    if (width <= 0) return;

    int cursorY = y;
    if (options.density == ActivityLogDensity::Compact) {
        std::vector<std::wstring> statLines;
        int statWidth = 0;
        if (options.showStats) {
            statLines = buildStatLines(activity, options);
            for (const auto& line : statLines) {
                statWidth = std::max(statWidth, displayWidth(line));
            }
        }

        int rowWidth = maxActivityRowWidth(activity);
        int statGap = 4;
        if (rowWidth + statGap + statWidth > width) {
            statGap = (rowWidth + 2 + statWidth <= width) ? 2 : 0;
        }

        int statX = x + rowWidth + statGap;
        if (statGap == 0 || statX + statWidth > x + width) {
            statLines.clear();
            statWidth = 0;
        }

        int dividerW = std::min(width, rowWidth + (statLines.empty() ? 0 : statGap + statWidth));
        fillLine(x, cursorY, std::max(1, dividerW), L'\u2500', AMBER_DIM);
        cursorY++;

        for (int week = 0; week < activity.weeks; ++week) {
            int rowX = x;
            std::wstringstream ss;
            ss << L"WEEK " << (week + 1) << L": ";
            writeAtColor(rowX, cursorY, ss.str(), AMBER);
            rowX += static_cast<int>(ss.str().size());

            writeAtColor(rowX, cursorY, L"[", AMBER);
            rowX++;

            for (int dayOfWeek = 0; dayOfWeek < 7; ++dayOfWeek) {
                int dayIdx = week * 7 + dayOfWeek;
                if (dayIdx >= activity.daysInMonth) break;
                drawHeatmapCell(rowX, cursorY, activity.levels[dayIdx]);
                rowX += 2;
            }

            writeAtColor(rowX, cursorY, L"]", AMBER);
            if (week < static_cast<int>(statLines.size())) {
                writeAtColor(statX, cursorY, statLines[week], AMBER);
            }
            cursorY++;
        }
        return;
    }

    if (options.showTitle) {
        std::wstring title = buildActivityTitle(activity, options);
        writeAtColor(x, cursorY, fitTextToWidth(title, width), AMBER_DIM);
        cursorY++;
        fillLine(x, cursorY, width, L'\u2500', AMBER_DIM);
        cursorY++;
    }

    int todayWeek = 0;
    if (options.showTodayMarker &&
        options.todayYear == activity.year &&
        options.todayMonth == activity.month &&
        options.todayDay >= 1 &&
        options.todayDay <= activity.daysInMonth) {
        todayWeek = (options.todayDay - 1) / 7 + 1;
    }

    for (int week = 0; week < activity.weeks; ++week) {
        int rowX = x;
        std::wstringstream ss;
        ss << L"WEEK " << (week + 1) << L": ";
        writeAtColor(rowX, cursorY, ss.str(), AMBER);
        rowX += static_cast<int>(ss.str().size());

        writeAtColor(rowX, cursorY, L"[", AMBER);
        rowX++;

        for (int dayOfWeek = 0; dayOfWeek < 7; ++dayOfWeek) {
            int dayIdx = week * 7 + dayOfWeek;
            if (dayIdx >= activity.daysInMonth) break;
            drawHeatmapCell(rowX, cursorY, activity.levels[dayIdx]);
            rowX += 2;
        }

        writeAtColor(rowX, cursorY, L"]", AMBER);
        if (todayWeek == week + 1) {
            writeAtColor(rowX + 2, cursorY, fitTextToWidth(L"<-- TODAY", std::max(0, width - (rowX + 2 - x))), AMBER_DIM);
        }
        cursorY++;
    }

    if (options.showStats) {
        fillLine(x, cursorY, width, L'\u2500', AMBER_DIM);
        cursorY++;

        std::wstringstream ss;
        ss << L"TOTAL: " << activity.totalEntries;
        if (options.showStreak) {
            ss << L"  |  STREAK: " << options.streak;
        }
        ss << L"  |  AVG: " << activity.avgChars;
        writeAtColor(x, cursorY, fitTextToWidth(ss.str(), width), AMBER);
    }
}
