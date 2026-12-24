// かなと英数を切り替えたとき、カーソルのすぐ下に「あ」か「A」を 0.8 秒だけ出す (12/10 いただいた意見)。
// 窓は前に出ず (WS_EX_NOACTIVATE)、クリックも通す (WS_EX_TRANSPARENT)。text_service.cpp からだけ使う
#pragma once
#include <windows.h>
#include "globals.h"
#include "theme_ui.h"

namespace shunti::win::mode_tip {

constexpr UINT_PTR TIMER_HIDE = 1;
constexpr UINT SHOW_MS = 800;
inline HWND g_wnd = nullptr;
inline bool g_open = false;

// 既定のテーマ (auto・light・dark) は 084ca84 の見た目 (Windows の明暗に従う旧来の色と Yu Gothic UI)。
// custom のときだけ設定の見た目を使う
inline ThemeStyle current_style(int dpi) {
    const Settings& s = user_settings().get();
    if (s.theme == "custom") return resolved_theme_style(s.theme, s.theme_custom, apps_dark(), dpi);
    const bool dark = apps_dark();
    return theme_style(default_theme_set(dark), dpi, dark);
}

inline LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == TIMER_HIDE) { KillTimer(h, TIMER_HIDE); ShowWindow(h, SW_HIDE); return 0; }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        const int dpi = GetDeviceCaps(dc, LOGPIXELSY) ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
        const ThemeStyle st = current_style(dpi);
        paint_mode_tip_content(dc, rc, g_open, st);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

/** open = 日本語入力がオン。at = カーソルの四角 (画面の座標)。null ならマウスの位置の近く */
inline void show(bool open, const RECT* at) {
    if (!g_wnd) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = proc;
        wc.hInstance = g_inst;
        wc.lpszClassName = L"shunti_mode_tip";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        g_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, wc.lpszClassName, L"",
                                WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_inst, nullptr);
        if (!g_wnd) return;
    }
    user_settings().refresh();
    g_open = open;
    POINT p;
    if (at) p = {at->left, at->bottom + 4};
    else { GetCursorPos(&p); p.x += 12; p.y += 20; }
    const UINT dpi = GetDpiForWindow(g_wnd) ? GetDpiForWindow(g_wnd) : 96;
    const int sz = MulDiv(34, int(dpi), 96);
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        if (p.x + sz > mi.rcWork.right) p.x = mi.rcWork.right - sz;
        if (p.y + sz > mi.rcWork.bottom && at) p.y = at->top - sz - 4;
        if (p.y < mi.rcWork.top) p.y = mi.rcWork.top;
    }
    apply_theme_window(g_wnd, current_style(int(dpi)), false);
    SetWindowPos(g_wnd, HWND_TOPMOST, p.x, p.y, sz, sz, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_wnd, nullptr, TRUE);
    SetTimer(g_wnd, TIMER_HIDE, SHOW_MS, nullptr);
}

}  // namespace mode_tip
