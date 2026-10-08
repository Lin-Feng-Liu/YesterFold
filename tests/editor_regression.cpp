#include "diary_editor.h"
#include "ui_render.h"

#include <string>
#include <windows.h>

// Only the editor and renderer are linked. No diary storage or application entry point.
extern "C" __declspec(dllexport) bool configureEditorTestConsole(int width, int height) {
    if (!g_hIn) {
        g_hIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        g_hOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (g_hIn == INVALID_HANDLE_VALUE || g_hOut == INVALID_HANDLE_VALUE) return false;
    if (!SetConsoleMode(g_hIn, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT)) return false;
    if (width == 0 || height == 0) return true;

    SMALL_RECT small{0, 0, 79, 24};
    if (!SetConsoleWindowInfo(g_hOut, TRUE, &small)) return false;
    if (!SetConsoleScreenBufferSize(g_hOut, COORD{160, 80})) return false;
    SMALL_RECT window{0, 0, static_cast<SHORT>(width - 1), static_cast<SHORT>(height - 1)};
    return SetConsoleWindowInfo(g_hOut, TRUE, &window) != FALSE;
}

extern "C" __declspec(dllexport) const wchar_t* runEditorRegressionCase(
    const wchar_t* initial, bool confirmExit, bool liveHistory, int* confirmed) {
    static std::wstring content;
    EditorScreenConfig cfg;
    cfg.panelTitle = L"SYNTHETIC EDITOR TEST";
    cfg.adaptiveHistory = true;
    cfg.projectBufferToHistory = liveHistory;
    cfg.minEditInnerH = 5;
    cfg.confirmExitWhenBufferNotEmpty = confirmExit;
    const EditorResult result = openDiaryEditor(initial, cfg);
    *confirmed = result.confirmed ? 1 : 0;
    content = result.content;
    return content.c_str();
}
