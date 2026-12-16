#include "metrics.h"
#include "diary_store.h"
#include "agent_entry.h"
#include <windows.h>
#include <algorithm>

// ─── 工具 ───

static bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

static int daysInMonth(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 30;
    if (month == 2 && isLeapYear(year)) return 29;
    return days[month - 1];
}

static int dayOfYear(int year, int month, int day) {
    int doy = day;
    for (int m = 0; m < month - 1; ++m)
        doy += daysInMonth(year, m + 1);
    return doy;
}

static int daysInYearCount(int year) {
    return isLeapYear(year) ? 366 : 365;
}

// ─── 主计算函数 ───

DiaryMetrics computeMetrics(const DiaryStore& store) {
    DiaryMetrics m = {};

    // 获取当前时间
    SYSTEMTIME st;
    GetLocalTime(&st);
    m.currentYear = st.wYear;
    m.currentMonth = st.wMonth;
    m.currentDay = st.wDay;
    m.daysInCurrentMonth = daysInMonth(m.currentYear, m.currentMonth);

    // ── DAY PROG ──
    int secondsToday = st.wHour * 3600 + st.wMinute * 60 + st.wSecond;
    m.dayProgress = static_cast<double>(secondsToday) / 86400.0 * 100.0;

    // ── YEAR PROG ──
    int doy = dayOfYear(m.currentYear, m.currentMonth, m.currentDay);
    int yearDays = daysInYearCount(m.currentYear);
    m.yearProgress = static_cast<double>((doy - 1) * 86400 + secondsToday)
                     / static_cast<double>(yearDays * 86400) * 100.0;

    // ── WEEK LOG (本周 Mon-Sun) ──
    m.weekCount = 0;
    SYSTEMTIME localNow;
    GetLocalTime(&localNow);
    FILETIME nowFtLocal;
    SystemTimeToFileTime(&localNow, &nowFtLocal);
    ULARGE_INTEGER weekBase;
    weekBase.LowPart = nowFtLocal.dwLowDateTime;
    weekBase.HighPart = nowFtLocal.dwHighDateTime;

    int mondayIndex = (localNow.wDayOfWeek + 6) % 7; // Sun=0 -> 6, Mon=1 -> 0
    weekBase.QuadPart -= static_cast<ULONGLONG>(mondayIndex) * 864000000000ULL;

    for (int i = 0; i < 7; ++i) {
        ULARGE_INTEGER dayTick = weekBase;
        dayTick.QuadPart += static_cast<ULONGLONG>(i) * 864000000000ULL;
        FILETIME ft;
        ft.dwLowDateTime = dayTick.LowPart;
        ft.dwHighDateTime = dayTick.HighPart;

        SYSTEMTIME daySt;
        FileTimeToSystemTime(&ft, &daySt);
        int idx = store.findEntry(daySt.wYear, daySt.wMonth, daySt.wDay);
        m.weekActivity[i] = idx >= 0 && agent::hasHandwriting(store.entries()[idx]);
        if (m.weekActivity[i]) m.weekCount++;
    }

    // ── MONTH HEATMAP ──
    m.monthActivity = computeMonthActivity(store, m.currentYear, m.currentMonth);
    m.daysInCurrentMonth = m.monthActivity.daysInMonth;
    m.monthWeeks = m.monthActivity.weeks;
    std::copy(m.monthActivity.levels,
              m.monthActivity.levels + 31,
              m.monthHeatmap);

    // ── STREAK ──
    m.streak = 0;
    FILETIME ftNow;
    SystemTimeToFileTime(&localNow, &ftNow);
    ULARGE_INTEGER uliNow;
    uliNow.LowPart = ftNow.dwLowDateTime;
    uliNow.HighPart = ftNow.dwHighDateTime;

    for (int back = 0; back < 366; ++back) {
        ULARGE_INTEGER uli = uliNow;
        uli.QuadPart -= static_cast<LONG64>(back) * 864000000000LL;
        FILETIME ft2;
        ft2.dwLowDateTime = uli.LowPart;
        ft2.dwHighDateTime = uli.HighPart;
        SYSTEMTIME st2;
        FileTimeToSystemTime(&ft2, &st2);

        int idx = store.findEntry(st2.wYear, st2.wMonth, st2.wDay);
        if (idx >= 0 && agent::hasHandwriting(store.entries()[idx])) {
            m.streak++;
        } else {
            break;
        }
    }

    // ── TOTAL / AVG ──
    m.totalEntries = m.monthActivity.totalEntries;
    m.avgChars = m.monthActivity.avgChars;

    return m;
}
