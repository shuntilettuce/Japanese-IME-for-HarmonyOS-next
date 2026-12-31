// タスクバーのアイコンの右クリックのメニューの位置 (windows/tray_menu.h) の試験。
// 偽のタスクバー (同じクラス名の窓) を画面の端に置き、本当にメニューを出して、タスクバーに重ならないことを見る
#include <windows.h>

#include <cstdio>

#include "../windows/tray_menu.h"

using namespace shunti::win;

static int g_bad = 0, g_all = 0;
static void ok(const char* name, bool v) {
    g_all++;
    if (!v) { g_bad++; printf("FAIL %s\n", name); fflush(stdout); }
}
static bool overlap(const RECT& a, const RECT& b) { RECT r; return IntersectRect(&r, &a, &b) != FALSE; }
static bool inside(const RECT& a, const RECT& w) { return a.left >= w.left && a.top >= w.top && a.right <= w.right && a.bottom <= w.bottom; }

static RECT g_menu;      // 出たメニューの四角
static RECT g_last;      // 一番下の項目の四角
static HMENU g_items;

static BOOL CALLBACK find_menu(HWND w, LPARAM out) {
    wchar_t name[16] = {};
    GetClassNameW(w, name, 16);
    if (lstrcmpW(name, L"#32768") || !IsWindowVisible(w)) return TRUE;
    *reinterpret_cast<HWND*>(out) = w;
    return FALSE;
}
// メニューが出ている間に四角を測って閉じる
static void CALLBACK measure(HWND, UINT, UINT_PTR id, DWORD) {
    const RealPixels real;
    HWND w = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), find_menu, LPARAM(&w));
    static int tries = 0;
    if (!w && ++tries < 50) return;
    tries = 0;
    if (w) {
        GetWindowRect(w, &g_menu);
        GetMenuItemRect(nullptr, g_items, GetMenuItemCount(g_items) - 1, &g_last);
    }
    KillTimer(nullptr, id);
    EndMenu();
}

static void show(POINT p) {
    g_menu = g_last = {};
    g_items = CreatePopupMenu();
    for (int i = 1; i <= 4; i++) AppendMenuW(g_items, MF_STRING, i, L"Zori-chan menu item");
    SetTimer(nullptr, 0, 50, measure);
    track_tray_menu(g_items, p, GetModuleHandleW(nullptr));
    DestroyMenu(g_items);
}

static HWND make_bar(const wchar_t* cls, RECT r) {
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, L"", WS_POPUP | WS_VISIBLE, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    UpdateWindow(w);
    return w;
}

static void test_spot() {
    const RECT scr = {0, 0, 1920, 1080};
    MenuSpot s = menu_spot({1700, 1060}, {0, 1032, 1920, 1080}, scr);
    ok("spot bottom", s.at.x == 1700 && s.at.y == 1032 && (s.align & TPM_BOTTOMALIGN));
    s = menu_spot({1700, 20}, {0, 0, 1920, 48}, scr);
    ok("spot top", s.at.y == 48 && !(s.align & TPM_BOTTOMALIGN));
    s = menu_spot({20, 900}, {0, 0, 62, 1080}, scr);
    ok("spot left", s.at.x == 62 && !(s.align & TPM_RIGHTALIGN));
    s = menu_spot({1900, 900}, {1858, 0, 1920, 1080}, scr);
    ok("spot right", s.at.x == 1858 && (s.align & TPM_RIGHTALIGN));
    s = menu_spot({500, 400}, {}, scr);
    ok("spot without taskbar", s.at.x == 500 && s.at.y == 400 && (s.align & TPM_BOTTOMALIGN));
    // 左に置いた 2 枚目の画面 (座標が負)
    s = menu_spot({-200, 1190}, {-1920, 1152, 0, 1200}, {-1920, 0, 0, 1200});
    ok("spot second screen", s.at.x == -200 && s.at.y == 1152 && (s.align & TPM_BOTTOMALIGN));
}

// 本当にメニューを出す。aware = 開いているアプリの DPI の扱い
static void test_popup(const char* app, DPI_AWARENESS_CONTEXT aware) {
    RECT scr = {};
    {
        const RealPixels real;
        scr = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    const int t = 60;
    const struct { const char* name; const wchar_t* cls; RECT bar; POINT click; } CASES[] = {
        {"bottom", L"Shell_TrayWnd", {0, scr.bottom - t, scr.right, scr.bottom}, {scr.right - 200, scr.bottom - 10}},
        {"bottom corner", L"Shell_SecondaryTrayWnd", {0, scr.bottom - t, scr.right, scr.bottom}, {scr.right - 2, scr.bottom - 2}},
        {"top", L"Shell_TrayWnd", {0, 0, scr.right, t}, {scr.right - 200, 10}},
        {"left", L"Shell_TrayWnd", {0, 0, t, scr.bottom}, {10, scr.bottom - 100}},
        {"right", L"Shell_TrayWnd", {scr.right - t, 0, scr.right, scr.bottom}, {scr.right - 10, scr.bottom - 100}},
    };
    for (const auto& c : CASES) {
        HWND bar;
        {
            const RealPixels real;
            bar = make_bar(c.cls, c.bar);
            SetCursorPos(c.click.x, c.click.y);
        }
        for (const bool wrong : {false, true}) {   // wrong = Windows の知らせてきた点が、タスクバーから外れている
            const DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(aware);
            const DPI_AWARENESS_CONTEXT before = GetThreadDpiAwarenessContext();
            show(wrong ? POINT{scr.right / 2, scr.bottom / 2} : c.click);
            ok("thread DPI is restored", AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), before) != FALSE);
            SetThreadDpiAwarenessContext(old);
            char name[128];
            snprintf(name, sizeof(name), "%s, %s%s: menu (%ld,%ld)-(%ld,%ld)", app, c.name, wrong ? ", wrong point" : "", g_menu.left, g_menu.top, g_menu.right, g_menu.bottom);
            ok(name, g_menu.right > g_menu.left && inside(g_menu, scr) && !overlap(g_menu, c.bar));
            RECT last;
            ok(name, g_last.bottom > g_last.top && IntersectRect(&last, &g_last, &c.bar) == FALSE);
        }
        DestroyWindow(bar);
    }
}

int main() {
    for (const wchar_t* cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = cls;
        RegisterClassW(&wc);
    }
    test_spot();
    test_popup("browser", DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    test_popup("system aware app", DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    test_popup("old app", DPI_AWARENESS_CONTEXT_UNAWARE);
    printf("tray menu: %d checks, %d bad\n", g_all, g_bad);
    return g_bad ? 1 : 0;
}
