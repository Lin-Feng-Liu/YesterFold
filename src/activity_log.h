#pragma once

class DiaryStore;

struct MonthActivity {
    int year = 0;
    int month = 0;
    int daysInMonth = 0;
    int weeks = 0;
    int levels[31] = {};
    int dayChars[31] = {};
    int totalEntries = 0;
    int totalChars = 0;
    int avgChars = 0;
    int maxChars = 0;
};

enum class ActivityLogDensity {
    Full,
    Compact,
};

struct ActivityLogRenderOptions {
    ActivityLogDensity density = ActivityLogDensity::Full;
    bool showTitle = true;
    bool titleUsesMonthName = true;
    bool showStats = true;
    bool showStreak = false;
    int streak = 0;
    bool showTodayMarker = false;
    int todayYear = 0;
    int todayMonth = 0;
    int todayDay = 0;
};

MonthActivity computeMonthActivity(const DiaryStore& store, int year, int month);
int monthActivityLogHeight(const MonthActivity& activity, const ActivityLogRenderOptions& options);
void drawMonthActivityLog(int x,
                          int y,
                          int width,
                          const MonthActivity& activity,
                          const ActivityLogRenderOptions& options);
