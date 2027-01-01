// shunti IME の設定 (shunti_settings.exe)。Windows の標準の部品だけで作った小さな窓。
// 変えるとすぐ %APPDATA%\shunti IME\settings.json に書き、IME は次に打ち始めたときに読み直す。
// ユーザー辞書 (userdict.json) の登録・編集・削除と、学習 (learned.json) のリセットもここで行う。
#include "update.h"
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <uxtheme.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#include <fstream>
#include <iterator>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "../core/backup.h"
#include "../core/clip_rules.h"
#include "../core/flow.h"
#include "../core/layout.h"
#include "../core/layout_import.h"
#include "../core/settings.h"
#include "../core/store.h"
#include "../core/text.h"
#include "../core/unknown_words.h"
#include "shortcut_key.h"
#include "strings.h"
#include "kana_field.h"
#include "theme_ui.h"

using namespace shunti;
using namespace shunti::win;
namespace fs = std::filesystem;

namespace {

constexpr wchar_t VERSION[] = L"1.0.4";

enum Id {
    ID_PUNCT = 100, ID_SPACE, ID_DIGITS, ID_LIVE, ID_LIVEDISPLAY, ID_LIVECOMMIT, ID_SUGGEST,
    ID_ADVANCED, ID_UPDATE, ID_RESET, ID_RECENT_SPAN, ID_RECENT_FORGET, ID_RECENT_SPAN_AI, ID_RECENT_FORGET_AI, ID_LEARN_LOG, ID_LEARN_CLEAR, ID_LICENSE, ID_GITHUB, ID_MODEL, ID_DICT, ID_CANDTREE, ID_SPACELIT, ID_LATIN, ID_CAPS, ID_TYPO, ID_PUNCTCOMMIT, ID_AILEARN, ID_CLIPHIST, ID_LOG_CUT, ID_DICTMGR, ID_REPHRASE, ID_PROOF, ID_SUPPRESSED, ID_VOICEAUTO, ID_VOICEON, ID_VOICELEARN, ID_VOICERESET, ID_VOICEHOLD, ID_MODETIP, ID_INFERREAD, ID_LEARNUNK, ID_CLIPRULES,
};

// 変換モデル (settings.json の model の値と、画面の表示)。名前は配布の呼び名 (開発名は出さない)
std::vector<std::string> g_models = {"light", "standard", "s2", "m5", "pure"};   // 変換モデルの欄の並び

struct PosItem { const wchar_t* label; const char* pos; const char* group; };
// 品詞は MS-IME の分類にそろえる (MS-IME の一覧の出力をそのまま読み込めるように)
const std::vector<PosItem>& pos_items() {
    static const std::vector<PosItem> POS = {
        {T(1), "noun", ""}, {T(164), "latin", ""}, {T(2), "abbrev", ""}, {T(3), "kaomoji", ""}, {T(4), "person", ""},
        {T(5), "place", ""}, {T(6), "org", ""},
        {T(7), "verb", "godan"}, {T(8), "verb", "ichidan"}, {T(9), "adjective", ""},
        {T(10), "adverb", ""}, {T(11), "interjection", ""},
    };
    return POS;
}

fs::path g_dir;
Settings g_s;
UserDict* g_dict = nullptr;
HWND g_wnd = nullptr;
HWND g_adv = nullptr;
HFONT g_font = nullptr;
UINT g_dpi = 96;
bool g_dark = false;   // Windows のアプリのダークモード (設定の画面だけ。IME の見た目とは別)
bool g_loading = false;
int g_main_last_y = 849;
int g_main_last_h = 25;
int g_adv_content_h = 646;

int S(int v) { return MulDiv(v, int(g_dpi), 96); }

void use_dpi(UINT dpi) {
    if (g_font && dpi == g_dpi) return;
    g_dpi = dpi;
    NONCLIENTMETRICSW ncm = {sizeof ncm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, g_dpi);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
}

void destroy_children(HWND hwnd) {
    while (HWND c = GetWindow(hwnd, GW_CHILD)) DestroyWindow(c);
}

std::wstring W(const u16& s) { return std::wstring(s.begin(), s.end()); }
u16 U(const std::wstring& s) { return u16(s.begin(), s.end()); }
std::wstring W8(const std::string& s) { return W(from_utf8(s)); }

// 自分で塗るときの色 (g_dark のとき)。Windows のダークの色、または表示設定の「設定の画面」の色 (refresh_window_colors)
COLORREF DARK_BG = RGB(32, 32, 32);
COLORREF DARK_CTRL_BG = RGB(45, 45, 45);
COLORREF DARK_LIST_BG = RGB(32, 32, 32);
COLORREF DARK_HEADER_BG = RGB(45, 45, 45);
COLORREF DARK_HOT_BG = RGB(58, 58, 58);
COLORREF DARK_SEL_BG = RGB(0, 120, 215);
COLORREF DARK_TEXT = RGB(255, 255, 255);
COLORREF DARK_DISABLED = RGB(150, 150, 150);
bool g_native_dark = false;   // 部品に Windows のダークの見た目 (DarkMode_*) を使う。自分の色が明るいときは使わない

bool os_apps_dark() {
    DWORD v = 1, n = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &v, &n) != ERROR_SUCCESS) return false;
    return v == 0;
}

// 色が変わったら作り直すブラシ
HBRUSH cached_brush(HBRUSH& b, COLORREF& have, COLORREF want) {
    if (!b || have != want) { if (b) DeleteObject(b); b = CreateSolidBrush(want); have = want; }
    return b;
}
HBRUSH dark_bg_brush() { static HBRUSH b = nullptr; static COLORREF c = 0; return cached_brush(b, c, DARK_BG); }
HBRUSH dark_ctrl_brush() { static HBRUSH b = nullptr; static COLORREF c = 0; return cached_brush(b, c, DARK_CTRL_BG); }
HBRUSH dark_list_brush() { static HBRUSH b = nullptr; static COLORREF c = 0; return cached_brush(b, c, DARK_LIST_BG); }
HBRUSH dark_header_brush() { static HBRUSH b = nullptr; static COLORREF c = 0; return cached_brush(b, c, DARK_HEADER_BG); }

COLORREF mix_color(COLORREF a, COLORREF b, int t256) {   // a と b を t256/256 で混ぜる
    auto m = [&](int x, int y) { return x + (y - x) * t256 / 256; };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}
bool color_is_dark(COLORREF c) { return GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114 < 128000; }

// 表示設定が「カスタム」で「設定の画面」の色があればその色で、無ければ Windows のダーク (アプリのモード) に合わせて塗る
bool refresh_window_colors_impl();
// 色が前と変わったら true
bool refresh_window_colors() {
    const COLORREF before[] = {DARK_BG, DARK_CTRL_BG, DARK_TEXT, DARK_SEL_BG};
    const bool d0 = g_dark, n0 = g_native_dark;
    refresh_window_colors_impl();
    const COLORREF after[] = {DARK_BG, DARK_CTRL_BG, DARK_TEXT, DARK_SEL_BG};
    return d0 != g_dark || n0 != g_native_dark || !std::equal(std::begin(before), std::end(before), std::begin(after));
}
bool refresh_window_colors_impl() {
    const bool sys = os_apps_dark();
    // Windows の明暗の組に色が無ければ、もう片方の組の色を使う (ライトの欄で選んだ色がダークの Windows で効かなかった)
    const ThemeSet& ts0 = active_theme_set(g_s.theme, g_s.theme_custom, sys);
    const ThemeSet& ts = !ts0.win_bg.empty() ? ts0 : (sys ? g_s.theme_custom.light : g_s.theme_custom.dark);
    auto col = [](const std::string& hex, COLORREF& out) {
        int r = 0, g = 0, b = 0;
        if (hex.empty() || !theme_parse_color(hex, r, g, b)) return false;
        out = RGB(r, g, b);
        return true;
    };
    COLORREF bg = sys ? RGB(32, 32, 32) : GetSysColor(COLOR_BTNFACE);
    const bool custom = g_s.theme == "custom" && col(ts.win_bg, bg);
    g_dark = sys || custom;
    if (!custom) {
        DARK_BG = RGB(32, 32, 32); DARK_CTRL_BG = RGB(45, 45, 45); DARK_LIST_BG = RGB(32, 32, 32);
        DARK_HEADER_BG = RGB(45, 45, 45); DARK_HOT_BG = RGB(58, 58, 58); DARK_SEL_BG = RGB(0, 120, 215);
        DARK_TEXT = RGB(255, 255, 255); DARK_DISABLED = RGB(150, 150, 150);
        g_native_dark = sys;
        return true;
    }
    const bool dk = color_is_dark(bg);
    COLORREF text = dk ? RGB(255, 255, 255) : RGB(0, 0, 0);
    col(ts.win_text, text);
    COLORREF ctrl = mix_color(bg, text, 20);
    col(ts.win_ctrl, ctrl);
    COLORREF sel = RGB(0, 120, 215);
    col(ts.win_sel, sel);
    DARK_BG = bg; DARK_LIST_BG = bg; DARK_CTRL_BG = ctrl; DARK_HEADER_BG = ctrl;
    DARK_HOT_BG = mix_color(bg, text, 40); DARK_SEL_BG = sel; DARK_TEXT = text; DARK_DISABLED = mix_color(text, bg, 110);
    g_native_dark = dk;
    return true;
}

// 部品の見た目の名前。自分の色が明るいときは Windows の明るい見た目のまま
const wchar_t* dm_theme(const wchar_t* dark_name) { return g_native_dark ? dark_name : nullptr; }

bool has_prop(HWND h, const wchar_t* name) { return h && GetPropW(h, name) != nullptr; }
void mark_prop(HWND h, const wchar_t* name) { if (h) SetPropW(h, name, reinterpret_cast<HANDLE>(1)); }

LRESULT dark_header_customdraw(NMCUSTOMDRAW* cd) {
    if (!cd) return CDRF_DODEFAULT;
    switch (cd->dwDrawStage) {
        case CDDS_PREPAINT:
            if (cd->hdc) FillRect(cd->hdc, &cd->rc, dark_header_brush());
            return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT:
            if (cd->hdc) {
                SetTextColor(cd->hdc, DARK_TEXT);
                SetBkColor(cd->hdc, DARK_HEADER_BG);
                SetBkMode(cd->hdc, TRANSPARENT);
            }
            return CDRF_NEWFONT;
        default:
            return CDRF_DODEFAULT;
    }
}

LRESULT dark_listview_customdraw(NMLVCUSTOMDRAW* cd) {
    if (!cd) return CDRF_DODEFAULT;
    switch (cd->nmcd.dwDrawStage) {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT: {
            // 選択は一覧に聞く: uItemState の CDIS_SELECTED は当てにならず、何も選んでいない時に全部の行が青くなった (12/25)
            const bool sel = ListView_GetItemState(cd->nmcd.hdr.hwndFrom, int(cd->nmcd.dwItemSpec), LVIS_SELECTED) != 0;
            const bool hot = (cd->nmcd.uItemState & CDIS_HOT) != 0;
            cd->clrText = DARK_TEXT;
            cd->clrTextBk = sel ? DARK_SEL_BG : hot ? DARK_HOT_BG : DARK_LIST_BG;
            return CDRF_NOTIFYSUBITEMDRAW;
        }
        case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
            // 選択は一覧に聞く: uItemState の CDIS_SELECTED は当てにならず、何も選んでいない時に全部の行が青くなった (12/25)
            const bool sel = ListView_GetItemState(cd->nmcd.hdr.hwndFrom, int(cd->nmcd.dwItemSpec), LVIS_SELECTED) != 0;
            const bool hot = (cd->nmcd.uItemState & CDIS_HOT) != 0;
            cd->clrText = DARK_TEXT;
            cd->clrTextBk = sel ? DARK_SEL_BG : hot ? DARK_HOT_BG : DARK_LIST_BG;
            return CDRF_NEWFONT;
        }
        default:
            return CDRF_DODEFAULT;
    }
}

LRESULT CALLBACK dark_lv_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) {
        RemoveWindowSubclass(h, dark_lv_sub, id);
        return DefSubclassProc(h, m, w, l);
    }
    if (m == WM_NOTIFY && g_dark) {
        auto* nm = reinterpret_cast<NMHDR*>(l);
        if (nm && nm->code == NM_CUSTOMDRAW) {
            const HWND hdr = ListView_GetHeader(h);
            if (hdr && nm->hwndFrom == hdr) return dark_header_customdraw(reinterpret_cast<NMCUSTOMDRAW*>(l));
        }
    }
    return DefSubclassProc(h, m, w, l);
}

void apply_control_theme(HWND c) {
    if (!c || !IsWindow(c)) return;
    wchar_t cls[64] = {};
    GetClassNameW(c, cls, 64);
    if (!g_dark) {
        if (!has_prop(c, L"shunti_dark_ctl")) return;
        RemovePropW(c, L"shunti_dark_ctl");
        if (!lstrcmpiW(cls, WC_LISTVIEWW)) {
            if (HWND hdr = ListView_GetHeader(c)) SetWindowTheme(hdr, nullptr, nullptr);
            ListView_SetBkColor(c, GetSysColor(COLOR_WINDOW));
            ListView_SetTextBkColor(c, GetSysColor(COLOR_WINDOW));
            ListView_SetTextColor(c, GetSysColor(COLOR_WINDOWTEXT));
        }
        SetWindowTheme(c, nullptr, nullptr);
        InvalidateRect(c, nullptr, TRUE);
        return;
    }
    bool themed = false;
    if (!lstrcmpiW(cls, L"Button")) {
        const DWORD t = DWORD(GetWindowLongPtrW(c, GWL_STYLE)) & BS_TYPEMASK;
        if (t != BS_OWNERDRAW) {
            if (t == BS_GROUPBOX || t == BS_CHECKBOX || t == BS_AUTOCHECKBOX || t == BS_RADIOBUTTON ||
                t == BS_AUTORADIOBUTTON || t == BS_3STATE || t == BS_AUTO3STATE)
                SetWindowTheme(c, L"", L"");
            else
                SetWindowTheme(c, dm_theme(L"DarkMode_Explorer"), nullptr);
            themed = true;
        }
    } else if (!lstrcmpiW(cls, L"Edit") || !lstrcmpiW(cls, WC_COMBOBOXW)) {
        SetWindowTheme(c, dm_theme(L"DarkMode_CFD"), nullptr);
        themed = true;
    } else if (!lstrcmpiW(cls, WC_LISTVIEWW)) {
        SetWindowTheme(c, dm_theme(L"DarkMode_Explorer"), nullptr);
        if (HWND hdr = ListView_GetHeader(c)) SetWindowTheme(hdr, dm_theme(L"DarkMode_ItemsView"), nullptr);
        ListView_SetBkColor(c, DARK_LIST_BG);
        ListView_SetTextBkColor(c, DARK_LIST_BG);
        ListView_SetTextColor(c, DARK_TEXT);
        if (!has_prop(c, L"shunti_lv_sub")) {
            SetWindowSubclass(c, dark_lv_sub, 2, 0);
            mark_prop(c, L"shunti_lv_sub");
        }
        themed = true;
    } else if (!lstrcmpiW(cls, L"SysHeader32")) {
        SetWindowTheme(c, dm_theme(L"DarkMode_ItemsView"), nullptr);
        themed = true;
    } else if (!lstrcmpiW(cls, L"ListBox") || !lstrcmpiW(cls, L"SysTreeView32") || !lstrcmpiW(cls, L"ScrollBar")) {
        SetWindowTheme(c, dm_theme(L"DarkMode_Explorer"), nullptr);
        themed = true;
    }
    if (themed) {
        mark_prop(c, L"shunti_dark_ctl");
        InvalidateRect(c, nullptr, TRUE);
    }
}

BOOL CALLBACK apply_child_theme(HWND c, LPARAM) {
    apply_control_theme(c);
    return TRUE;
}

void apply_window_theme(HWND h) {
    if (!h || !IsWindow(h)) return;
    if (!g_dark) {
        if (!has_prop(h, L"shunti_dark_win")) return;
        RemovePropW(h, L"shunti_dark_win");
        const BOOL on = FALSE;
        DwmSetWindowAttribute(h, 20, &on, sizeof on);
        SetWindowTheme(h, nullptr, nullptr);
        EnumChildWindows(h, apply_child_theme, 0);
        InvalidateRect(h, nullptr, TRUE);
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
        return;
    }
    mark_prop(h, L"shunti_dark_win");
    const BOOL on = g_native_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(h, 20, &on, sizeof on);
    SetWindowTheme(h, dm_theme(L"DarkMode_Explorer"), nullptr);
    EnumChildWindows(h, apply_child_theme, 0);
    InvalidateRect(h, nullptr, TRUE);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

LRESULT handle_ctl_color(HWND h, UINT m, WPARAM w, LPARAM l) {
    HDC dc = reinterpret_cast<HDC>(w);
    HWND ctl = reinterpret_cast<HWND>(l);
    const bool enabled = !ctl || (IsWindowEnabled(ctl) && !GetPropW(ctl, L"shunti_dim"));
    switch (m) {
        case WM_CTLCOLORDLG:
            SetTextColor(dc, DARK_TEXT);
            SetBkColor(dc, DARK_BG);
            return LRESULT(dark_bg_brush());
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            SetTextColor(dc, enabled ? DARK_TEXT : DARK_DISABLED);
            SetBkColor(dc, DARK_BG);
            return LRESULT(dark_bg_brush());
        case WM_CTLCOLOREDIT:
            SetTextColor(dc, enabled ? DARK_TEXT : DARK_DISABLED);
            SetBkColor(dc, DARK_CTRL_BG);
            return LRESULT(dark_ctrl_brush());
        case WM_CTLCOLORLISTBOX:
            SetTextColor(dc, DARK_TEXT);
            SetBkColor(dc, DARK_LIST_BG);
            return LRESULT(dark_list_brush());
        default:
            return DefWindowProcW(h, m, w, l);
    }
}

bool dark_proc_message(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& out) {
    if (m == WM_SETTINGCHANGE) {
        if (l && lstrcmpiW(reinterpret_cast<LPCWSTR>(l), L"ImmersiveColorSet") == 0) {
            refresh_window_colors();
            apply_window_theme(h);
            out = 0;
            return true;
        }
        return false;
    }
    if (m == WM_ERASEBKGND) {
        if (!g_dark) return false;
        RECT rc = {};
        GetClientRect(h, &rc);
        FillRect(reinterpret_cast<HDC>(w), &rc, dark_bg_brush());
        out = 1;
        return true;
    }
    if (m == WM_CTLCOLORDLG || m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX || m == WM_CTLCOLORBTN) {
        if (!g_dark) {
            HWND ctl = reinterpret_cast<HWND>(l);
            if (m != WM_CTLCOLORSTATIC || !ctl || !GetPropW(ctl, L"shunti_dim")) return false;
            out = DefWindowProcW(h, m, w, l);   // ライトでも灰色の印の見出しは灰色の字で
            SetTextColor(reinterpret_cast<HDC>(w), GetSysColor(COLOR_GRAYTEXT));
            return true;
        }
        out = handle_ctl_color(h, m, w, l);
        return true;
    }
    return false;
}

std::wstring text_of(int id) {
    HWND h = GetDlgItem(g_wnd, id);
    int n = GetWindowTextLengthW(h);
    std::wstring s(size_t(n) + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(size_t(n));
    return s;
}

LRESULT CALLBACK wheel_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR);
void create_advanced_controls();
void rebuild_advanced_for_dpi(UINT dpi);
void open_theme_editor();

HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), g_wnd,
                             reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, WPARAM(g_font), TRUE);
    SetWindowSubclass(c, wheel_sub, 1, 0);
    apply_control_theme(c);
    return c;
}

void group(const wchar_t* title, int y, int h) { make(L"BUTTON", title, BS_GROUPBOX, 10, y, 460, h, 0); }

HWND combo(int x, int y, int w, int id, std::initializer_list<const wchar_t*> items) {
    HWND c = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, x, y, w, 200, id);
    for (auto it : items) SendMessageW(c, CB_ADDSTRING, 0, LPARAM(it));
    return c;
}

#ifdef SHUNTI_INPUT_LOG
void size_debug_log(const std::wstring& line) {
    OutputDebugStringW((line + L"\n").c_str());
    wchar_t path[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"SHUNTI_SETTINGS_SIZE_LOG", path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), int(line.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return;
    std::string out(size_t(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.c_str(), int(line.size()), out.data(), bytes, nullptr, nullptr);
    out += '\n';
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(f, out.data(), DWORD(out.size()), &written, nullptr);
    CloseHandle(f);
}
#endif

// ---- 画面が作業領域より高くなるときの縦スクロール (150% の拡大など) ----
struct ScrollWin {
    HWND hwnd = nullptr;
    int content_w = 0;   // 中身の幅 (スクロールバーが出てもクリップしない幅)
    int content_h = 0;   // 中身の高さ (クライアント座標の下端 + 余白)
    int offset = 0;      // いまの縦スクロール (0 = 先頭)
    int wheel_acc = 0;   // ホイールの端数の溜め
    bool busy = false;   // スクロールバーの付け外しの再入防止
};
ScrollWin g_main_scroll, g_adv_scroll;

// 縦スクロールの位置を target に合わせ、子ウィンドウを動かして背景を ScrollWindowEx で描き直す
void scroll_to(HWND hwnd, ScrollWin& sw, int target) {
    if (!hwnd || !IsWindow(hwnd) || sw.hwnd != hwnd) return;
    RECT c = {};
    GetClientRect(hwnd, &c);
    const int visible = c.bottom - c.top;
    const int max_off = std::max(0, sw.content_h - visible);
    target = std::clamp(target, 0, max_off);
    const int delta = target - sw.offset;
    if (delta != 0) {
        // 画面の外にある子コントロールも一緒に動かす (ScrollWindowEx の SW_SCROLLCHILDREN だけでは
        // クライアントの外にある子が動かないことがあるため、子は 1 つずつ動かして背景を ScrollWindowEx で描き直す)
        // 動かす間は描かずに、全部動かしてから 1 回だけ描く (ホイールのたびに消して描き直すとちらつく)
        SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);
        int n = 0;
        for (HWND c = GetWindow(hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) n++;
        HDWP dwp = BeginDeferWindowPos(std::max(1, n));
        for (HWND c = GetWindow(hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            RECT cr = {};
            GetWindowRect(c, &cr);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&cr), 2);
            if (dwp) dwp = DeferWindowPos(dwp, c, nullptr, cr.left, cr.top - delta, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (dwp) EndDeferWindowPos(dwp);
        sw.offset = target;
        SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
    SCROLLINFO si = {sizeof si};
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = std::max(0, sw.content_h - 1);
    si.nPage = UINT(std::max(1, visible));
    si.nPos = sw.offset;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
}

RECT monitor_work(HMONITOR mon) {
    MONITORINFO mi = {sizeof mi};
    if (mon && GetMonitorInfoW(mon, &mi)) return mi.rcWork;
    RECT work = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return work;
}

constexpr DWORD MAIN_STYLE = WS_OVERLAPPEDWINDOW;   // 枠・最大化・大きさの変更ができる
constexpr DWORD ADV_STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;

int scaled(int v, UINT dpi) { return MulDiv(v, int(dpi), 96); }

int main_content_h(UINT dpi) {
    return scaled(g_main_last_y + g_main_last_h + 10, dpi);
}

constexpr int MAIN_CONTENT_W = 480;
constexpr int ADV_CONTENT_W = 960;
constexpr int MIN_CLIENT_H = 300;   // 窓の最低の高さ (96 dpi のクライアントの高さ)

int client_height(HWND hwnd) {
    RECT c = {};
    GetClientRect(hwnd, &c);
    return c.bottom - c.top;
}

bool can_scroll(HWND hwnd, const ScrollWin& sw) {
    return hwnd && sw.hwnd == hwnd && sw.content_h > client_height(hwnd);
}

// 窓の大きさの下限: 横は中身の幅 (スクロールバーの分も見る)、縦は 300 px (96 dpi 換算)
void apply_min_size(HWND hwnd, MINMAXINFO* mmi, int content_w, DWORD base_style) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    if (!dpi) dpi = g_dpi ? g_dpi : 96;
    DWORD st = base_style & ~DWORD(WS_VSCROLL);
    if (hwnd && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VSCROLL)) st |= WS_VSCROLL;
    RECT r = {0, 0, scaled(content_w, dpi), scaled(MIN_CLIENT_H, dpi)};
    AdjustWindowRectExForDpi(&r, st, FALSE, 0, dpi);
    mmi->ptMinTrackSize.x = r.right - r.left;
    mmi->ptMinTrackSize.y = r.bottom - r.top;
}

// クライアントの高さに合わせて WS_VSCROLL を出し入れし、スクロールの範囲と位置を更新する
void refresh_scroll(HWND hwnd, ScrollWin& sw) {
    if (!hwnd || !IsWindow(hwnd) || sw.hwnd != hwnd || sw.content_h <= 0 || sw.busy) return;
    sw.busy = true;
    const int visible = std::max(1, client_height(hwnd));
    const bool need = sw.content_h > visible;
    const LONG_PTR st = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const bool has = (st & WS_VSCROLL) != 0;
    if (need != has) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, need ? (st | WS_VSCROLL) : (st & ~LONG_PTR(WS_VSCROLL)));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (need && sw.content_w > 0) {   // バーが出て狭くなったクライアントの幅を元に戻す (中身をクリップしない)
            RECT c = {};
            GetClientRect(hwnd, &c);
            const int cw = c.right - c.left;
            if (cw < sw.content_w) {
                RECT wr = {};
                GetWindowRect(hwnd, &wr);
                SetWindowPos(hwnd, nullptr, 0, 0, (wr.right - wr.left) + (sw.content_w - cw), wr.bottom - wr.top,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    sw.busy = false;
    scroll_to(hwnd, sw, sw.offset);   // はみ出しを収め、スクロール情報も設定する
}

// 中身に合わせた大きさにする。高さが作業領域に収まらないときは収めて縦スクロールバーを付ける。
// 位置は作業領域の中に収める (150% の拡大などで画面からはみ出さないように)
void fit_scroll_window(HWND hwnd, ScrollWin& sw, int client_w, int content_h, DWORD base_style) {
    if (!hwnd || !IsWindow(hwnd)) return;
    sw.hwnd = hwnd;
    sw.content_w = client_w;
    sw.content_h = content_h;
    sw.wheel_acc = 0;
    if (sw.offset != 0) scroll_to(hwnd, sw, 0);
    const UINT dpi = GetDpiForWindow(hwnd);
    const RECT work = monitor_work(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
    const int work_h = std::max<int>(1, int(work.bottom - work.top));
    const DWORD plain = base_style & ~DWORD(WS_VSCROLL);
    RECT r = {0, 0, client_w, content_h};
    AdjustWindowRectExForDpi(&r, plain, FALSE, 0, dpi);
    int w = r.right - r.left, h = r.bottom - r.top;
    bool scroll = false;
    if (h > work_h) {
        scroll = true;
        h = work_h;
        RECT sr = {0, 0, client_w, 0};
        AdjustWindowRectExForDpi(&sr, plain | WS_VSCROLL, FALSE, 0, dpi);
        w = sr.right - sr.left;
    }
    RECT cur = {};
    GetWindowRect(hwnd, &cur);
    int x = int(cur.left), y = int(cur.top);
    if (x + w > work.right) x = std::max<int>(int(work.left), int(work.right) - w);
    if (y + h > work.bottom) y = std::max<int>(int(work.top), int(work.bottom) - h);
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    const LONG_PTR old_style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR new_style = (old_style & ~LONG_PTR(WS_VSCROLL)) | (scroll ? WS_VSCROLL : 0);
    if (new_style != old_style) SetWindowLongPtrW(hwnd, GWL_STYLE, new_style);
    sw.busy = true;
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    sw.busy = false;
    refresh_scroll(hwnd, sw);
#ifdef SHUNTI_INPUT_LOG
    {
        RECT c = {};
        GetClientRect(hwnd, &c);
        int kid_b = 0;
        for (HWND ch = GetWindow(hwnd, GW_CHILD); ch; ch = GetWindow(ch, GW_HWNDNEXT)) {
            RECT kr = {};
            GetWindowRect(ch, &kr);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&kr), 2);
            kid_b = std::max<int>(kid_b, int(kr.bottom));
        }
        wchar_t cls[64] = {};
        GetClassNameW(hwnd, cls, 64);
        RECT wr = {};
        GetWindowRect(hwnd, &wr);
        size_debug_log(std::wstring(L"settings-size ") + cls +
                       L" dpi=" + std::to_wstring(dpi) +
                       L" content=" + std::to_wstring(client_w) + L"x" + std::to_wstring(content_h) +
                       L" kids_bottom=" + std::to_wstring(kid_b) +
                       L" outer=" + std::to_wstring(wr.right - wr.left) + L"x" + std::to_wstring(wr.bottom - wr.top) +
                       L" client=" + std::to_wstring(c.right - c.left) + L"x" + std::to_wstring(c.bottom - c.top) +
                       L" scroll=" + std::to_wstring((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VSCROLL) ? 1 : 0));
    }
#endif
}

void scroll_vscroll(HWND hwnd, ScrollWin& sw, WPARAM w) {
    if (!hwnd || sw.hwnd != hwnd) return;
    SCROLLINFO si = {sizeof si};
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_TRACKPOS;
    GetScrollInfo(hwnd, SB_VERT, &si);
    const int visible = std::max(1, client_height(hwnd));
    const int line = scaled(24, GetDpiForWindow(hwnd));
    const int page = std::max(line, visible - line);
    int pos = sw.offset;
    switch (LOWORD(w)) {
        case SB_LINEUP: pos -= line; break;
        case SB_LINEDOWN: pos += line; break;
        case SB_PAGEUP: pos -= page; break;
        case SB_PAGEDOWN: pos += page; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: pos = si.nTrackPos; break;
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = sw.content_h; break;
        default: return;
    }
    scroll_to(hwnd, sw, pos);
}

void scroll_wheel(HWND hwnd, ScrollWin& sw, WPARAM w) {
    if (!hwnd || sw.hwnd != hwnd) return;
    const int delta = GET_WHEEL_DELTA_WPARAM(w);
    if (delta == 0) return;
    sw.wheel_acc += delta;
    const int steps = sw.wheel_acc / WHEEL_DELTA;
    sw.wheel_acc -= steps * WHEEL_DELTA;
    if (steps == 0) return;
    scroll_to(hwnd, sw, sw.offset - steps * scaled(72, GetDpiForWindow(hwnd)));
}

// 一覧やリストのように自分で縦にスクロールできる子は、そちらを優先する
bool child_scrolls_itself(HWND h) {
    wchar_t cls[32] = {};
    GetClassNameW(h, cls, 32);
    if (lstrcmpiW(cls, L"ListBox") != 0 && lstrcmpiW(cls, L"SysListView32") != 0 && lstrcmpiW(cls, L"Edit") != 0)
        return false;
    SCROLLINFO si = {sizeof si};
    si.fMask = SIF_RANGE | SIF_PAGE;
    if (!GetScrollInfo(h, SB_VERT, &si)) return false;
    return si.nMax - int(si.nMin) + 1 > int(si.nPage);
}

// 子ウィンドウ (ボタン・チェック・静的テキストなど) の上でのホイールも、親のスクロールに使う
LRESULT CALLBACK wheel_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_MOUSEWHEEL) {
        const HWND p = GetParent(h);
        if (child_scrolls_itself(h)) return DefSubclassProc(h, m, w, l);
        if (can_scroll(p, g_main_scroll)) {
            scroll_wheel(p, g_main_scroll, w);
            return 0;
        }
        if (can_scroll(p, g_adv_scroll)) {
            scroll_wheel(p, g_adv_scroll, w);
            return 0;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

void check(int id, bool on) { SendDlgItemMessageW(g_wnd, id, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
bool checked(int id) { return SendDlgItemMessageW(g_wnd, id, BM_GETCHECK, 0, 0) == BST_CHECKED; }
void select(int id, int i) { SendDlgItemMessageW(g_wnd, id, CB_SETCURSEL, WPARAM(i), 0); }
int selected(int id) { return int(SendDlgItemMessageW(g_wnd, id, CB_GETCURSEL, 0, 0)); }

// プライベートはショートカットキー (IME 側) でも変わる。ほかの設定を保存するときは、ファイルの今の値を残す
void keep_private() {
    Settings now;
    if (load_settings(g_dir / L"settings.json", now)) g_s.private_mode = now.private_mode;
}

void save() {
    if (g_loading) return;
    keep_private();
    g_s.punct = std::max(0, selected(ID_PUNCT));
    g_s.space_fullwidth = checked(ID_SPACE);
    g_s.digits_fullwidth = checked(ID_DIGITS);
    g_s.live = checked(ID_LIVE);
    g_s.live_display = selected(ID_LIVEDISPLAY) > 0;
    g_s.live_wait = selected(ID_LIVEDISPLAY) == 1;
    g_s.cand_tree = checked(ID_CANDTREE);
    g_s.rephrase = checked(ID_REPHRASE);
    g_s.proofread = checked(ID_PROOF);
    g_s.space_literal = checked(ID_SPACELIT);
    g_s.latin_auto = checked(ID_LATIN);
    g_s.caps_alpha = checked(ID_CAPS);
    g_s.typo_fix = checked(ID_TYPO);
    g_s.punct_commit = checked(ID_PUNCTCOMMIT);
    g_s.clip_history = checked(ID_CLIPHIST);
    g_s.voice_enabled = checked(ID_VOICEON);
    g_s.voice_auto_commit = checked(ID_VOICEAUTO);
    g_s.voice_hold_mode = selected(ID_VOICEHOLD) == 1 ? "toggle" : "hold";
    g_s.mode_tip = checked(ID_MODETIP);
    g_s.learn_unknown_words = checked(ID_LEARNUNK);
    g_s.infer_readings = checked(ID_INFERREAD);
    g_s.voice_learn = checked(ID_VOICELEARN);
    g_s.ai_learn = checked(ID_AILEARN);
    g_s.live_commit = checked(ID_LIVECOMMIT);
    g_s.model = g_models[size_t(std::clamp(selected(ID_MODEL), 0, int(g_models.size()) - 1))];
    // PureXS2 の間は欄を止めてクリーンを見せているだけなので、前に選んだ辞書を残す
    if (IsWindowEnabled(GetDlgItem(g_wnd, ID_DICT)) && g_s.model != "pure") g_s.dict = selected(ID_DICT) == 1 ? "clean" : "standard";
    if (!save_settings(g_dir / L"settings.json", g_s))
        MessageBoxW(g_wnd, T(12), L"shunti IME", MB_ICONWARNING);
}

// 品詞の欄の何番目か。無ければ -1
int pos_index(const UserDict::Entry& e) {
    const auto& ps = pos_items();
    for (size_t i = 0; i < ps.size(); i++)
        if (e.pos == ps[i].pos && (e.pos != "verb" || e.group == ps[i].group || (e.group.empty() && std::string(ps[i].group) == "godan"))) return int(i);
    return -1;
}

std::wstring pos_label(const UserDict::Entry& e) {
    const int i = pos_index(e);
    return i >= 0 ? std::wstring(pos_items()[size_t(i)].label) : W8(e.pos);
}

// ---------------- 名前を入れる小さな窓 (パックの名前。読み込みのときは「パックとして保存する」のチェックつき) ----------------
struct NamePrompt {
    std::wstring title, value;
    bool has_check = false, check = true;   // has_check: 読み込みの確認 (チェックを外すと未収録に入れる)
    bool has_trim = false, trim = true;     // has_trim: 単語の前後の空白を取り除く (既定オン)
    const wchar_t* ok = nullptr;
    bool done = false, accepted = false;
};
NamePrompt* g_np = nullptr;
enum { NP_CHECK = 10, NP_EDIT = 11, NP_TRIM = 12 };   // 1・2 は IDOK・IDCANCEL と重なる (欄が選ばれた知らせで「やめる」になっていた)

LRESULT CALLBACK np_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_COMMAND && g_np) {
        const int id = LOWORD(w);
        if (id == NP_CHECK && HIWORD(w) == BN_CLICKED) {
            EnableWindow(GetDlgItem(h, NP_EDIT), SendDlgItemMessageW(h, NP_CHECK, BM_GETCHECK, 0, 0) == BST_CHECKED);
        } else if (id == IDOK) {
            HWND e = GetDlgItem(h, NP_EDIT);
            std::wstring v(size_t(GetWindowTextLengthW(e)) + 1, L'\0');
            v.resize(size_t(GetWindowTextW(e, v.data(), int(v.size()))));
            while (!v.empty() && (v.back() == L' ' || v.back() == 0x3000)) v.pop_back();
            while (!v.empty() && (v[0] == L' ' || v[0] == 0x3000)) v.erase(0, 1);
            g_np->check = !g_np->has_check || SendDlgItemMessageW(h, NP_CHECK, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_np->trim = !g_np->has_trim || SendDlgItemMessageW(h, NP_TRIM, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (g_np->check && v.empty()) { MessageBoxW(h, T(272), g_np->title.c_str(), MB_ICONINFORMATION); return 0; }
            g_np->value = v;
            g_np->accepted = g_np->done = true;
        } else if (id == IDCANCEL) {
            g_np->done = true;
        }
        return 0;
    }
    if (m == WM_CLOSE) { if (g_np) g_np->done = true; return 0; }
    return DefWindowProcW(h, m, w, l);
}

// 開いている間は owner を使えなくする。OK なら true (p.value に名前、p.check にチェック)
bool ask_name(HWND owner, NamePrompt& p) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = np_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"ShuntiImeName";
        RegisterClassExW(&wc);
        reg = true;
    }
    const int checks = (p.has_check ? 1 : 0) + (p.has_trim ? 1 : 0);
    const int top = checks ? 12 + (checks - 1) * 26 + 22 : 0;
    RECT r = {0, 0, S(400), S(top + 92)};
    AdjustWindowRectExForDpi(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, g_dpi);
    RECT o = {};
    GetWindowRect(owner, &o);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, L"ShuntiImeName", p.title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (o.left + o.right - ww) / 2, (o.top + o.bottom - wh) / 2, ww, wh, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!h) return false;
    HWND keep = g_wnd;
    g_wnd = h;
    int cy = 12;
    if (p.has_check) {
        make(L"BUTTON", T(257), BS_AUTOCHECKBOX | WS_TABSTOP, 14, cy, 376, 22, NP_CHECK);
        check(NP_CHECK, p.check);
        cy += 26;
    }
    if (p.has_trim) {
        make(L"BUTTON", T(314), BS_AUTOCHECKBOX | WS_TABSTOP, 14, cy, 376, 22, NP_TRIM);
        check(NP_TRIM, p.trim);
    }
    make(L"STATIC", T(258), 0, 14, top + 17, 90, 20, 0);
    HWND e = make(L"EDIT", p.value.c_str(), ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 106, top + 14, 280, 23, NP_EDIT);
    make(L"BUTTON", p.ok ? p.ok : T(273), BS_DEFPUSHBUTTON | WS_TABSTOP, 210, top + 54, 86, 25, IDOK);
    make(L"BUTTON", T(249), BS_PUSHBUTTON | WS_TABSTOP, 302, top + 54, 86, 25, IDCANCEL);
    g_wnd = keep;
    apply_window_theme(h);
    EnableWindow(e, p.check);
    g_np = &p;
    p.done = p.accepted = false;
    EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    SetFocus(e);
    SendMessageW(e, EM_SETSEL, 0, -1);
    MSG msg;
    while (!p.done) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) { PostQuitMessage(0); break; }   // 終わりの知らせは外の繰り返しに渡す
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    g_np = nullptr;
    EnableWindow(owner, TRUE);
    DestroyWindow(h);
    SetForegroundWindow(owner);
    return p.accepted;
}

// ---------------- 単語の登録 (IME のショートカットキー「単語を登録」。設定の窓は開かず、これだけを出す) ----------------
enum { RW_WORD = 20, RW_READING, RW_POS };

LRESULT CALLBACK rw_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_COMMAND) {
        const int id = LOWORD(w);
        auto text = [h](int c) {
            HWND e = GetDlgItem(h, c);
            std::wstring v(size_t(GetWindowTextLengthW(e)) + 1, L'\0');
            v.resize(size_t(GetWindowTextW(e, v.data(), int(v.size()))));
            return v;
        };
        if (id == RW_POS && HIWORD(w) == CBN_SELCHANGE) {   // 英字の語は、綴りが読みになるので読みは要らない (辞書の管理と同じ)
            const int p = std::max(0, int(SendDlgItemMessageW(h, RW_POS, CB_GETCURSEL, 0, 0)));
            EnableWindow(GetDlgItem(h, RW_READING), std::string(pos_items()[size_t(p)].pos) != "latin");
        } else if (id == IDOK) {
            const int p = std::max(0, int(SendDlgItemMessageW(h, RW_POS, CB_GETCURSEL, 0, 0)));
            const auto& pi = pos_items()[size_t(p)];
            const std::string err = g_dict->add(std::string(pi.pos) == "latin" ? u16() : U(text(RW_READING)), U(text(RW_WORD)), pi.pos, pi.group);
            if (err.empty()) DestroyWindow(h);
            else MessageBoxW(h, W8(err).c_str(), T(407), MB_ICONINFORMATION);
        } else if (id == IDCANCEL) {
            DestroyWindow(h);
        }
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int run_register_word(const std::wstring& reading, const std::wstring& word) {
    // 前に開いたままの登録の窓は閉じる (新しく選んだ語で開き直す)
    if (HWND old = FindWindowW(L"ShuntiImeRegister", nullptr)) PostMessageW(old, WM_CLOSE, 0, 0);
    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = rw_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"ShuntiImeRegister";
    RegisterClassExW(&wc);
    // 打っていた窓と同じ画面の中央に出す
    MONITORINFO mi = {sizeof mi};
    POINT pt = {};
    GetCursorPos(&pt);
    HWND front = GetForegroundWindow();
    GetMonitorInfoW(front ? MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    HWND h = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, T(407), style, mi.rcWork.left, mi.rcWork.top, 100, 100, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!h) return 1;
    use_dpi(GetDpiForWindow(h));
    RECT r = {0, 0, S(400), S(184)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, g_dpi);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    SetWindowPos(h, nullptr, (mi.rcWork.left + mi.rcWork.right - ww) / 2, (mi.rcWork.top + mi.rcWork.bottom - wh) / 2, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    g_wnd = h;
    make(L"STATIC", T(119), 0, 14, 17, 60, 20, 0);
    HWND ew = make(L"EDIT", word.c_str(), ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 80, 14, 306, 23, RW_WORD);
    make(L"STATIC", T(118), 0, 14, 49, 60, 20, 0);
    HWND er = make(L"EDIT", reading.c_str(), ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 80, 46, 306, 23, RW_READING);
    SetPropW(er, KANA_FIELD_PROP, HANDLE(1));
    make(L"STATIC", T(120), 0, 14, 81, 60, 20, 0);
    HWND pos = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 80, 78, 306, 240, RW_POS);
    for (auto& p : pos_items()) SendMessageW(pos, CB_ADDSTRING, 0, LPARAM(p.label));
    SendMessageW(pos, CB_SETCURSEL, 0, 0);
    make(L"STATIC", T(279), 0, 14, 110, 380, 36, 0);
    make(L"BUTTON", T(278), BS_DEFPUSHBUTTON | WS_TABSTOP, 208, 150, 86, 25, IDOK);
    make(L"BUTTON", T(249), BS_PUSHBUTTON | WS_TABSTOP, 300, 150, 86, 25, IDCANCEL);
    apply_window_theme(h);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    HWND first = word.empty() ? ew : er;   // 語が入っていれば、確かめるのは読み
    SetFocus(first);
    SendMessageW(first, EM_SETSEL, 0, -1);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

// ---------------- 辞書の管理 (別の窓): 左にすべて・未収録・パック、右にその語の一覧 ----------------
HWND g_dm = nullptr, g_dm_packs = nullptr, g_dm_list = nullptr;
std::vector<std::string> g_dm_names;             // 左の一覧の 3 行目から (パックの名前)
std::vector<std::string> g_dm_empty;             // 作ったばかりで語がまだないパック (窓を閉じると消える)
std::vector<uint32_t> g_dm_rows;                 // 右の一覧の行 → 辞書の語の番号 (一覧は表示する行だけ字を問い合わせる形。10 万語でも止まらないように)
int g_dm_sel = 0;                                // 0 = すべて、1 = 未収録、2 以降 = パック
std::string g_dm_target;                         // 新規登録の登録先のパック (空 = 未収録)。左でパック・未収録を選ぶとそれに合わせる
enum { DM_PACKS = 700, DM_LIST, DM_READING, DM_WORD, DM_POS, DM_ADD, DM_DEL, DM_MOVETO, DM_MOVE, DM_NEW, DM_RENAME, DM_DROP, DM_IMPORT, DM_FORMAT, DM_EXPORT, DM_TARGET, DM_MOVELBL, DM_TRIM, DM_EDIT, DM_EDITCANCEL, DM_FORM };
bool g_dm_editing = false;                       // 新規登録の欄で、登録した語 (g_dm_edit_old) を編集している
std::pair<u16, u16> g_dm_edit_old;
std::string g_dm_edit_target;                    // 編集の前の登録先 (終わったら戻す)
WPARAM g_dm_edit_trim = BST_CHECKED;             // 編集の前の「前後の空白を取り除く」(終わったら戻す)

// 今の左の選択に当たるパックの名前。すべてなら null
const std::string* dm_filter() {
    static const std::string none;
    if (g_dm_sel <= 0) return nullptr;
    if (g_dm_sel == 1) return &none;
    return size_t(g_dm_sel - 2) < g_dm_names.size() ? &g_dm_names[size_t(g_dm_sel - 2)] : nullptr;
}

void dm_move_visibility();

void dm_refresh(const std::string* select_pack = nullptr) {
    if (!g_dm) return;
    g_dict->refresh();
    const auto& es = g_dict->entries();
    std::string keep_name = select_pack ? *select_pack : (g_dm_sel >= 2 && size_t(g_dm_sel - 2) < g_dm_names.size() ? g_dm_names[size_t(g_dm_sel - 2)] : "");
    const bool keep_pack = select_pack || g_dm_sel >= 2;
    g_dm_names = g_dict->packs();
    for (auto it = g_dm_empty.begin(); it != g_dm_empty.end();) {   // 語が入ったら普通のパック
        if (std::find(g_dm_names.begin(), g_dm_names.end(), *it) != g_dm_names.end()) it = g_dm_empty.erase(it);
        else g_dm_names.push_back(*it++);
    }
    if (keep_pack) {
        auto f = std::find(g_dm_names.begin(), g_dm_names.end(), keep_name);
        g_dm_sel = f == g_dm_names.end() ? 0 : 2 + int(f - g_dm_names.begin());
    }
    if (select_pack) g_dm_target = *select_pack;   // 作った・読み込んだパックを登録先にも
    // 左の一覧 (語の数つき)。数は 1 回なめて数える
    std::unordered_map<std::string, int> counts;
    for (auto& e : es) counts[e.pack]++;
    SendMessageW(g_dm_packs, LB_RESETCONTENT, 0, 0);
    auto add_row = [&](const std::wstring& s, int n) { SendMessageW(g_dm_packs, LB_ADDSTRING, 0, LPARAM((s + L" (" + std::to_wstring(n) + L")").c_str())); };
    add_row(T(254), int(es.size()));
    add_row(T(255), counts[""]);
    for (auto& k : g_dm_names) add_row(W8(k), counts[k]);
    SendMessageW(g_dm_packs, LB_SETCURSEL, WPARAM(g_dm_sel), 0);
    // 移動先と新規登録の登録先 (未収録 + パック)。登録先は左で選んだパックに合わせる (すべてなら前のまま)
    auto fill = [&](int id, int sel) {
        HWND c = GetDlgItem(g_dm, id);
        SendMessageW(c, CB_RESETCONTENT, 0, 0);
        SendMessageW(c, CB_ADDSTRING, 0, LPARAM(T(255)));
        for (auto& k : g_dm_names) SendMessageW(c, CB_ADDSTRING, 0, LPARAM(W8(k).c_str()));
        SendMessageW(c, CB_SETCURSEL, WPARAM(std::clamp(sel, 0, int(g_dm_names.size()))), 0);
    };
    fill(DM_MOVETO, int(SendDlgItemMessageW(g_dm, DM_MOVETO, CB_GETCURSEL, 0, 0)));
    {
        const auto f = std::find(g_dm_names.begin(), g_dm_names.end(), g_dm_target);
        if (f == g_dm_names.end()) g_dm_target.clear();   // パックが消えた・名前が変わった
        fill(DM_TARGET, f == g_dm_names.end() ? 0 : 1 + int(f - g_dm_names.begin()));
    }
    // パックを選んでいるときだけ、名前を変える・消すを使える
    EnableWindow(GetDlgItem(g_dm, DM_RENAME), g_dm_sel >= 2);
    EnableWindow(GetDlgItem(g_dm, DM_DROP), g_dm_sel >= 2);
    // 右の一覧
    const std::string* k = dm_filter();
    static int shown_sel = -1;   // 左の選択が変わったら一覧の頭に戻す
    ListView_SetItemState(g_dm_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    g_dm_rows.clear();
    for (size_t i = 0; i < es.size(); i++)
        if (!k || es[i].pack == *k) g_dm_rows.push_back(uint32_t(i));
    ListView_SetItemCountEx(g_dm_list, int(g_dm_rows.size()), LVSICF_NOSCROLL);
    if (shown_sel != g_dm_sel && !g_dm_rows.empty()) ListView_EnsureVisible(g_dm_list, 0, FALSE);
    shown_sel = g_dm_sel;
    InvalidateRect(g_dm_list, nullptr, FALSE);
    dm_move_visibility();
}

// 一覧の行の字 (表示する行だけ聞かれる)
void dm_dispinfo(NMLVDISPINFOW* di) {
    if (!(di->item.mask & LVIF_TEXT) || !di->item.pszText || di->item.cchTextMax <= 0) return;
    const auto& es = g_dict->entries();
    const size_t row = size_t(di->item.iItem);
    std::wstring t;
    if (row < g_dm_rows.size() && g_dm_rows[row] < es.size()) {
        const auto& e = es[g_dm_rows[row]];
        switch (di->item.iSubItem) {
            case 0: t = W(e.reading); break;
            case 1: t = W(e.word); break;
            case 2: t = pos_label(e); break;
            default: t = e.pack.empty() ? std::wstring(T(255)) : W8(e.pack); break;
        }
    }
    wcsncpy_s(di->item.pszText, size_t(di->item.cchTextMax), t.c_str(), _TRUNCATE);
}

std::vector<std::pair<u16, u16>> dm_selected() {
    std::vector<std::pair<u16, u16>> out;
    const auto& es = g_dict->entries();
    for (int i = ListView_GetNextItem(g_dm_list, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(g_dm_list, i, LVNI_SELECTED))
        if (size_t(i) < g_dm_rows.size() && g_dm_rows[size_t(i)] < es.size()) out.push_back({es[g_dm_rows[size_t(i)]].reading, es[g_dm_rows[size_t(i)]].word});
    return out;
}

// パックの移動 (移動先・移す) と削除は、語を選んでいるときだけ使える (それ以外は灰色。2026-11-18 ユーザー)
void dm_move_visibility() {
    const BOOL on = !g_dm_editing && ListView_GetSelectedCount(g_dm_list) > 0;
    for (int id : {DM_MOVETO, DM_MOVE, DM_DEL}) EnableWindow(GetDlgItem(g_dm, id), on);
    // 見出しの字は無効にしない: 無効の STATIC は Windows が浮き彫りの 2 重の字で描き、ダークでは字がにじんだ (12/25)。
    // 灰色にするのは印 (dim) で、handle_ctl_color が字の色を変える
    HWND lbl = GetDlgItem(g_dm, DM_MOVELBL);
    if (on) RemovePropW(lbl, L"shunti_dim"); else SetPropW(lbl, L"shunti_dim", HANDLE(1));
    InvalidateRect(lbl, nullptr, TRUE);
    EnableWindow(GetDlgItem(g_dm, DM_EDIT), !g_dm_editing && ListView_GetSelectedCount(g_dm_list) == 1);
}

std::wstring dlg_text(HWND h, int id) {
    HWND c = GetDlgItem(h, id);
    std::wstring s(size_t(GetWindowTextLengthW(c)) + 1, L'\0');
    s.resize(size_t(GetWindowTextW(c, s.data(), int(s.size()))));
    return s;
}

// 品詞が英字の語なら、読みの欄は使わない (綴りが読みになる)
void dm_pos_changed() {
    const int p = std::max(0, int(SendDlgItemMessageW(g_dm, DM_POS, CB_GETCURSEL, 0, 0)));
    const bool latin = std::string(pos_items()[size_t(p)].pos) == "latin";
    if (latin) SetDlgItemTextW(g_dm, DM_READING, L"");
    EnableWindow(GetDlgItem(g_dm, DM_READING), !latin);
}

// 編集の間は、一覧の選び直し・削除をさせない。無効にするとダークで選んだ行の字が読めなくなるので、クリックとキーを受けないだけにする
LRESULT CALLBACK dm_list_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, dm_list_sub, id);
    else if (g_dm_editing && (m == WM_KEYDOWN || m == WM_CHAR || (m >= WM_LBUTTONDOWN && m <= WM_MBUTTONDBLCLK && m != WM_LBUTTONUP))) return 0;
    return DefSubclassProc(h, m, w, l);
}

// 編集の間は下の欄だけを使えるようにする (途中で語やパックが変わらないように)
void dm_edit_mode(bool on) {
    g_dm_editing = on;
    SetDlgItemTextW(g_dm, DM_FORM, T(on ? 319 : 276));
    SetDlgItemTextW(g_dm, DM_ADD, T(on ? 248 : 278));
    ShowWindow(GetDlgItem(g_dm, DM_EDITCANCEL), on ? SW_SHOW : SW_HIDE);
    for (int id : {DM_PACKS, DM_NEW, DM_RENAME, DM_DROP, DM_IMPORT, DM_EXPORT, DM_FORMAT})
        EnableWindow(GetDlgItem(g_dm, id), !on);
    dm_move_visibility();
}

void dm_edit_begin() {
    const int row = ListView_GetNextItem(g_dm_list, -1, LVNI_SELECTED);
    const auto& es = g_dict->entries();
    if (g_dm_editing || ListView_GetSelectedCount(g_dm_list) != 1 || row < 0 || size_t(row) >= g_dm_rows.size() || g_dm_rows[size_t(row)] >= es.size()) return;
    const UserDict::Entry e = es[g_dm_rows[size_t(row)]];
    g_dm_edit_old = {e.reading, e.word};
    g_dm_edit_target = g_dm_target;
    g_dm_target = e.pack;
    const auto f = std::find(g_dm_names.begin(), g_dm_names.end(), e.pack);
    SendDlgItemMessageW(g_dm, DM_TARGET, CB_SETCURSEL, f == g_dm_names.end() ? 0 : WPARAM(1 + (f - g_dm_names.begin())), 0);
    SetDlgItemTextW(g_dm, DM_READING, W(e.reading).c_str());
    SetDlgItemTextW(g_dm, DM_WORD, W(e.word).c_str());
    SendDlgItemMessageW(g_dm, DM_POS, CB_SETCURSEL, WPARAM(std::max(0, pos_index(e))), 0);
    dm_pos_changed();
    // 前後に空白のある語は、そのまま保存しても空白が消えないようにチェックを外しておく
    auto space = [](char16_t c) { return c == u' ' || c == 0x3000; };
    g_dm_edit_trim = WPARAM(SendDlgItemMessageW(g_dm, DM_TRIM, BM_GETCHECK, 0, 0));
    if (!e.word.empty() && (space(e.word.front()) || space(e.word.back()))) SendDlgItemMessageW(g_dm, DM_TRIM, BM_SETCHECK, BST_UNCHECKED, 0);
    HWND word = GetDlgItem(g_dm, DM_WORD);
    SetFocus(word);
    SendMessageW(word, EM_SETSEL, 0, -1);
    dm_edit_mode(true);
}

void dm_edit_end() {
    dm_edit_mode(false);
    SetFocus(g_dm_list);
    g_dm_target = g_dm_edit_target;
    SendDlgItemMessageW(g_dm, DM_TRIM, BM_SETCHECK, g_dm_edit_trim, 0);
    SetDlgItemTextW(g_dm, DM_READING, L"");
    SetDlgItemTextW(g_dm, DM_WORD, L"");
    SendDlgItemMessageW(g_dm, DM_POS, CB_SETCURSEL, 0, 0);
    dm_pos_changed();
    dm_refresh();
}

// 新規登録・編集の保存
void dm_add() {
    const int p = std::max(0, int(SendDlgItemMessageW(g_dm, DM_POS, CB_GETCURSEL, 0, 0)));
    const auto& pi = pos_items()[size_t(p)];
    const std::wstring r = std::string(pi.pos) == "latin" ? L"" : dlg_text(g_dm, DM_READING), w = dlg_text(g_dm, DM_WORD);
    const bool trim = SendDlgItemMessageW(g_dm, DM_TRIM, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const std::string err = g_dm_editing ? g_dict->update(g_dm_edit_old.first, g_dm_edit_old.second, U(r), U(w), pi.pos, pi.group, g_dm_target, trim)
                                         : g_dict->add(U(r), U(w), pi.pos, pi.group, g_dm_target, trim);
    if (!err.empty()) { MessageBoxW(g_dm, W8(err).c_str(), T(13), MB_ICONINFORMATION); return; }
    if (g_dm_editing) { dm_edit_end(); return; }
    SetDlgItemTextW(g_dm, DM_READING, L"");
    SetDlgItemTextW(g_dm, DM_WORD, L"");
    dm_refresh();
    SetFocus(GetDlgItem(g_dm, std::string(pi.pos) == "latin" ? DM_WORD : DM_READING));
}

void forget_learned_words(const std::vector<std::pair<u16, u16>>& items) {
    if (items.empty()) return;
    UnknownWordLearner learner(g_dir / L"unknown_words.json");
    bool any = false;
    for (auto& it : items) any |= learner.forget(it.first, it.second);
    if (any) learner.save();
}

void dm_delete() {
    auto items = dm_selected();
    if (items.empty()) return;
    g_dict->remove_many(items);   // 保存は 1 回
    forget_learned_words(items);
    dm_refresh();
}

void dm_move() {
    auto items = dm_selected();
    if (items.empty()) return;
    const int t = int(SendDlgItemMessageW(g_dm, DM_MOVETO, CB_GETCURSEL, 0, 0));
    const std::string to = t >= 1 && size_t(t - 1) < g_dm_names.size() ? g_dm_names[size_t(t - 1)] : "";
    g_dict->move_to_pack(items, to);
    dm_refresh();
}

void dm_new_pack() {
    NamePrompt p;
    p.title = T(261);
    if (!ask_name(g_dm, p)) return;
    const std::string name = to_utf8(U(p.value));
    if (std::find(g_dm_names.begin(), g_dm_names.end(), name) == g_dm_names.end()) g_dm_empty.push_back(name);
    dm_refresh(&name);
}

void dm_rename() {
    const std::string* k = dm_filter();
    if (!k || k->empty()) return;
    const std::string from = *k;
    NamePrompt p;
    p.title = T(262);
    p.value = W8(from);
    if (!ask_name(g_dm, p)) return;
    const std::string to = to_utf8(U(p.value));
    g_dict->rename_pack(from, to);
    for (auto& e : g_dm_empty) if (e == from) e = to;
    dm_refresh(&to);
}

void dm_drop() {
    const std::string* k = dm_filter();
    if (!k || k->empty()) return;
    const std::string name = *k;
    const int r = MessageBoxW(g_dm, T(271), W8(name).c_str(), MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (r == IDCANCEL) return;
    std::vector<std::pair<u16, u16>> items;
    if (r == IDYES) {
        g_dict->refresh();
        for (auto& e : g_dict->entries()) if (e.pack == name) items.push_back({e.reading, e.word});
    }
    g_dict->remove_pack(name, r == IDYES);
    forget_learned_words(items);
    g_dm_empty.erase(std::remove(g_dm_empty.begin(), g_dm_empty.end(), name), g_dm_empty.end());
    g_dm_sel = 0;
    dm_refresh();
}

void dm_export() {
    const int fi = std::clamp(int(SendDlgItemMessageW(g_dm, DM_FORMAT, CB_GETCURSEL, 0, 0)), 0, 2);
    const UserDict::Format f = fi == 1 ? UserDict::Format::Csv : fi == 2 ? UserDict::Format::Mozc : UserDict::Format::MsIme;
    const std::string* k = dm_filter();
    g_dict->refresh();
    int n = 0;
    const std::string b = g_dict->export_bytes(f, k, &n);
    if (n == 0) { MessageBoxW(g_dm, T(274), T(13), MB_ICONINFORMATION); return; }
    // ファイル名の初め: パックならその名前 (ファイル名に使えない字は _ に)
    std::wstring base = k && !k->empty() ? W8(*k) : k ? std::wstring(T(255)) : L"shunti_userdict";
    for (auto& c : base) if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    const wchar_t* ext = f == UserDict::Format::Csv ? L"csv" : L"txt";
    wchar_t path[MAX_PATH] = L"";
    wcsncpy_s(path, (base + L"." + ext).c_str(), _TRUNCATE);
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = g_dm;
    of.lpstrFilter = f == UserDict::Format::Csv ? L"CSV (*.csv)\0*.csv\0" : L"テキスト (*.txt)\0*.txt\0";
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = ext;
    of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&of)) return;
    std::ofstream o(path, std::ios::binary);
    o.write(b.data(), std::streamsize(b.size()));
    o.close();
    if (!o) { MessageBoxW(g_dm, T(36), T(13), MB_ICONWARNING); return; }
    MessageBoxW(g_dm, (std::to_wstring(n) + T(37)).c_str(), T(13), MB_ICONINFORMATION);
}

void import_words(HWND owner);

LRESULT CALLBACK dm_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_COMMAND) {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == IDCANCEL) {
            if (g_dm_editing && GetKeyState(VK_ESCAPE) < 0) dm_edit_end();   // 編集中の Esc は編集だけをやめる
            else DestroyWindow(h);
        }
        else if (id == IDOK) {   // 読み・単語の欄で Enter → 追加・保存
            const HWND f = GetFocus();
            if (f == GetDlgItem(h, DM_READING) || f == GetDlgItem(h, DM_WORD)) dm_add();
        }
        else if (id == DM_PACKS && code == LBN_SELCHANGE) {
            g_dm_sel = std::max(0, int(SendMessageW(g_dm_packs, LB_GETCURSEL, 0, 0)));
            if (const std::string* k = dm_filter()) g_dm_target = *k;   // すべてなら登録先は前のまま
            dm_refresh();
        }
        else if (id == DM_TARGET && code == CBN_SELCHANGE) {
            const int t = int(SendDlgItemMessageW(h, DM_TARGET, CB_GETCURSEL, 0, 0));
            g_dm_target = t >= 1 && size_t(t - 1) < g_dm_names.size() ? g_dm_names[size_t(t - 1)] : "";
        }
        else if (id == DM_POS && code == CBN_SELCHANGE) dm_pos_changed();
        else if (id == DM_ADD) dm_add();
        else if (id == DM_EDIT) dm_edit_begin();
        else if (id == DM_EDITCANCEL) dm_edit_end();
        else if (id == DM_DEL) dm_delete();
        else if (id == DM_MOVE) dm_move();
        else if (id == DM_NEW) dm_new_pack();
        else if (id == DM_RENAME) dm_rename();
        else if (id == DM_DROP) dm_drop();
        else if (id == DM_IMPORT) import_words(h);
        else if (id == DM_EXPORT) dm_export();
        return 0;
    }
    if (m == WM_NOTIFY) {
        auto* nm = reinterpret_cast<NMHDR*>(l);
        if (g_dark && nm && nm->code == NM_CUSTOMDRAW && nm->hwndFrom == g_dm_list)
            return dark_listview_customdraw(reinterpret_cast<NMLVCUSTOMDRAW*>(l));
        if (nm->idFrom == DM_LIST && nm->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(l)->wVKey == VK_DELETE) dm_delete();
        if (nm->idFrom == DM_LIST && nm->code == NM_DBLCLK && reinterpret_cast<NMITEMACTIVATE*>(l)->iItem >= 0) dm_edit_begin();
        if (nm->idFrom == DM_LIST && nm->code == LVN_ITEMCHANGED && (reinterpret_cast<NMLISTVIEW*>(l)->uChanged & LVIF_STATE)) dm_move_visibility();
        if (nm->idFrom == DM_LIST && nm->code == LVN_ODSTATECHANGED) dm_move_visibility();   // Shift で範囲を選んだとき
        if (nm->idFrom == DM_LIST && nm->code == LVN_GETDISPINFOW) dm_dispinfo(reinterpret_cast<NMLVDISPINFOW*>(l));
        return 0;
    }
    if (m == WM_DESTROY) {
        g_dm = nullptr;
        g_dm_editing = false;
        g_dm_empty.clear();
        EnableWindow(g_wnd, TRUE);
        SetForegroundWindow(g_wnd);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void open_dict_manager() {
    if (g_dm) { SetForegroundWindow(g_dm); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = dm_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"ShuntiImeDict";
        RegisterClassExW(&wc);
        reg = true;
    }
    RECT r = {0, 0, S(800), S(520)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
    g_dm = CreateWindowExW(0, L"ShuntiImeDict", T(253), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_dm) return;
    HWND keep = g_wnd;
    g_wnd = g_dm;
    // 左: すべて・未収録・パック と、パックの操作
    g_dm_packs = make(L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_BORDER | WS_VSCROLL | WS_TABSTOP, 10, 10, 200, 380, DM_PACKS);
    make(L"BUTTON", T(261), BS_PUSHBUTTON | WS_TABSTOP, 10, 398, 200, 25, DM_NEW);
    make(L"BUTTON", T(262), BS_PUSHBUTTON | WS_TABSTOP, 10, 429, 97, 25, DM_RENAME);
    make(L"BUTTON", T(263), BS_PUSHBUTTON | WS_TABSTOP, 113, 429, 97, 25, DM_DROP);
    // 右: 語の一覧 (いくつも選べる)
    g_dm_list = make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP, 222, 10, 568, 242, DM_LIST);
    ListView_SetExtendedListViewStyle(g_dm_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowSubclass(g_dm_list, dm_list_sub, 1, 0);
    const wchar_t* cols[] = {T(115), T(116), T(117), T(256)};
    const int widths[] = {140, 160, 130, 120};
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<wchar_t*>(cols[i]);
        c.cx = S(widths[i]);
        ListView_InsertColumn(g_dm_list, i, &c);
    }
    // 一覧の下: 選んだ語の編集 (1 つだけ選んだとき。ダブルクリックでも)・削除と、ほかのパックへの移動
    make(L"STATIC", T(264), 0, 222, 266, 140, 20, DM_MOVELBL);
    make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 366, 262, 130, 240, DM_MOVETO);
    make(L"BUTTON", T(265), BS_PUSHBUTTON | WS_TABSTOP, 502, 261, 84, 25, DM_MOVE);
    make(L"BUTTON", T(319), BS_PUSHBUTTON | WS_TABSTOP, 616, 261, 84, 25, DM_EDIT);
    make(L"BUTTON", T(79), BS_PUSHBUTTON | WS_TABSTOP, 706, 261, 84, 25, DM_DEL);
    // 新規登録と編集 (仕切った欄。登録先のパックも選ぶ)
    make(L"BUTTON", T(276), BS_GROUPBOX, 222, 296, 568, 144, DM_FORM);
    make(L"STATIC", T(118), 0, 236, 321, 44, 20, 0);
    SetPropW(make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 282, 318, 190, 23, DM_READING), KANA_FIELD_PROP, HANDLE(1));
    make(L"STATIC", T(119), 0, 486, 321, 44, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 532, 318, 244, 23, DM_WORD);
    make(L"STATIC", T(120), 0, 236, 352, 44, 20, 0);
    HWND pos = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 282, 348, 190, 240, DM_POS);
    for (auto& p : pos_items()) SendMessageW(pos, CB_ADDSTRING, 0, LPARAM(p.label));
    SendMessageW(pos, CB_SETCURSEL, 0, 0);
    make(L"STATIC", T(277), 0, 486, 352, 60, 20, 0);
    make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 548, 348, 140, 240, DM_TARGET);
    make(L"BUTTON", T(278), BS_PUSHBUTTON | WS_TABSTOP, 692, 347, 84, 25, DM_ADD);
    make(L"BUTTON", T(314), BS_AUTOCHECKBOX | WS_TABSTOP, 236, 377, 450, 22, DM_TRIM);
    SendDlgItemMessageW(g_dm, DM_TRIM, BM_SETCHECK, BST_CHECKED, 0);
    make(L"STATIC", T(279), 0, 236, 404, 540, 20, 0);
    ShowWindow(make(L"BUTTON", T(249), BS_PUSHBUTTON | WS_TABSTOP, 692, 379, 84, 25, DM_EDITCANCEL), SW_HIDE);
    // ファイル: 読み込み (パックとして保存するかを聞く)・書き出し (左で選んでいるもの: すべて・未収録・そのパック)
    make(L"BUTTON", T(121), BS_PUSHBUTTON | WS_TABSTOP, 222, 448, 200, 25, DM_IMPORT);
    make(L"BUTTON", T(266), BS_PUSHBUTTON | WS_TABSTOP, 530, 447, 98, 25, DM_EXPORT);
    combo(634, 448, 156, DM_FORMAT, {T(268), T(269), T(270)});
    SendDlgItemMessageW(g_dm, DM_FORMAT, CB_SETCURSEL, 0, 0);
    make(L"BUTTON", T(71), BS_PUSHBUTTON | WS_TABSTOP, 706, 480, 84, 25, IDCANCEL);
    g_wnd = keep;
    g_dm_sel = 0;
    g_dm_target.clear();
    dm_refresh();
    apply_window_theme(g_dm);
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_dm, SW_SHOW);
    SetFocus(GetDlgItem(g_dm, DM_READING));
}

// まとめて登録: MS-IME の「一覧の出力」の .txt (UTF-16) や、読み,語句,品詞 の CSV (UTF-8 / Shift_JIS)、Google 日本語入力の .txt。
// 読む前に、パックとして保存するか (名前の初めはファイル名、書き出したパックなら書いてある名前) を聞く
void import_words(HWND owner) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = owner;
    of.lpstrFilter = L"辞書の一覧 (*.txt;*.csv;*.tsv)\0*.txt;*.csv;*.tsv\0すべてのファイル\0*.*\0";
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return;
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        MessageBoxW(owner, T(14), T(13), MB_ICONWARNING);
        return;
    }
    std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::wstring text;
    if (b.size() >= 2 && uint8_t(b[0]) == 0xFF && uint8_t(b[1]) == 0xFE) {   // UTF-16 (MS-IME の出力)
        text.assign(reinterpret_cast<const wchar_t*>(b.data() + 2), (b.size() - 2) / 2);
    } else {
        size_t off = b.size() >= 3 && uint8_t(b[0]) == 0xEF && uint8_t(b[1]) == 0xBB && uint8_t(b[2]) == 0xBF ? 3 : 0;
        // UTF-8 として読めなければ Shift_JIS
        UINT cp = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b.data() + off, int(b.size() - off), nullptr, 0) > 0 ? CP_UTF8 : 932;
        int n = MultiByteToWideChar(cp, 0, b.data() + off, int(b.size() - off), nullptr, 0);
        text.resize(size_t(std::max(n, 0)));
        if (n > 0) MultiByteToWideChar(cp, 0, b.data() + off, int(b.size() - off), text.data(), n);
    }
    NamePrompt p;
    p.title = T(259);
    p.has_check = true;
    p.has_trim = true;
    p.trim = true;
    p.ok = T(260);
    p.value = fs::path(path).stem().wstring();
    const size_t at = text.find(L"!パック: ");   // このアプリで書き出したパック
    if (at != std::wstring::npos) {
        const size_t s = at + 6, e = text.find_first_of(L"\r\n", s);
        if (e != std::wstring::npos && e > s) p.value = text.substr(s, e - s);
    }
    if (!ask_name(owner, p)) return;
    const std::string pack = p.check ? to_utf8(U(p.value)) : "";
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    auto res = g_dict->import_text(U(text), pack, p.trim);
    SetCursor(old);
    dm_refresh(p.check ? &pack : nullptr);
    std::wstring msg = std::to_wstring(res.first) + T(15);
    if (!res.second.empty()) {
        msg += T(16) + std::to_wstring(res.second.size()) + L"):";
        for (size_t i = 0; i < res.second.size() && i < 12; i++) msg += L"\n" + W8(res.second[i]);
        if (res.second.size() > 12) msg += L"\n…";
    }
    MessageBoxW(owner, msg.c_str(), T(13), MB_ICONINFORMATION);
}

// ---------------- 詳細設定 (別の窓) ----------------
// 記号ごとの全角/半角・テンキー・候補の数・無変換キー・再変換・プライベート・ローマ字の表・辞書の書き出し
const wchar_t SYMS[] = L"!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
enum { ADV_SYM0 = 500, ADV_NUMPAD = 600, ADV_PAGE, ADV_APPOPEN, ADV_PRIVATE, ADV_ROMAJI, ADV_EXPORT, ADV_CLOSE, ADV_TYPOLV, ADV_CTXL, ADV_CTXR,
       ADV_KEYMAP = 710, ADV_LAYOUT = 711, ADV_LAYOUT_NOTE = 712, ADV_LTHUMBS = 713, ADV_LCONT, ADV_LTAP, ADV_LREP, ADV_LADD, ADV_RLIST = 720, ADV_RKEY, ADV_RKANA, ADV_RADD, ADV_RDEL, ADV_ALIST = 730, ADV_ATOGGLE, ADV_ADEL, ADV_THEME = 740, ADV_ICON, ADV_STRIP, ADV_THEME_EDIT,
       ADV_SLIST = 800, ADV_SKEY, ADV_SFUNC, ADV_SADD, ADV_SCHG, ADV_SDEL, ADV_SUP, ADV_SDOWN, ADV_SRESET, ADV_SKIND,
       ADV_DATETOP = 750, ADV_DATEPAREN };
// キー割り当ての型 (Google 日本語入力 = Mozc の keymap と同じ字)
struct Keymap { const char* id; const wchar_t* name; };
const std::vector<Keymap>& keymaps() {
    static const std::vector<Keymap> KEYMAPS = {{"msime", L"MS-IME"}, {"atok", L"ATOK"}, {"kotoeri", T(17)}};
    return KEYMAPS;
}
// キー配列: 置いてある layout_<id>.bnz・.tsv を全部 (設定のフォルダ → インストール先)。名前・作者・公式ページは表の #! の行から
struct LayoutEntry { std::string id; std::wstring name, note; bool thumbs = false; };   // thumbs: 親指シフトの配列 (表に lthumb・rthumb がある)
HWND g_lgroup = nullptr, g_lthumb_label = nullptr, g_lother = nullptr;
HWND g_alist = nullptr, g_agroup = nullptr;   // 詳細設定のソフトごとの日本語入力の欄   // 詳細設定のキー配列の欄 (並べ直す部品)
int g_lgroup_y = 0;
std::vector<LayoutEntry> g_layouts;
void load_layouts() {
    g_layouts.clear();
    g_layouts.push_back({"", T(18), L""});
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::vector<LayoutEntry> found;
    for (const std::filesystem::path& dir : {g_dir, std::filesystem::path(exe).parent_path()}) {
        std::error_code ec;
        for (auto& de : std::filesystem::directory_iterator(dir, ec)) {
            const std::wstring fn = de.path().filename().wstring();
            const std::wstring ext = de.path().extension().wstring();
            if (fn.size() < 12 || fn.compare(0, 7, L"layout_") != 0 || (ext != L".tsv" && ext != L".bnz")) continue;
            const std::wstring idw = fn.substr(7, fn.size() - 11);
            const std::string id(idw.begin(), idw.end());
            bool dup = false;
            for (auto& f : found) dup = dup || f.id == id;
            if (dup) continue;   // 設定のフォルダに同じ名前があればそちら
            std::string t;   // .bnz (+ .txt) は表に直してから名前などを読む
            auto rd = [&](const std::string& f, std::string& out) { return read_file(dir / std::wstring(f.begin(), f.end()), out); };
            if (!load_layout_files(rd, id, t)) continue;
            LayoutEntry e{id, idw, L""};
            std::wstring author, url;
            size_t i = 0;
            while (i < t.size()) {
                size_t j = t.find('\n', i);
                if (j == std::string::npos) j = t.size();
                std::string line = t.substr(i, j - i);
                i = j + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.compare(0, 8, "#! name ") == 0) e.name = W8(line.substr(8));
                else if (line.compare(0, 10, "#! author ") == 0) author = W8(line.substr(10));
                else if (line.compare(0, 7, "#! url ") == 0) url = W8(line.substr(7));
                else if (line.compare(0, 7, "lthumb+") == 0 || line.compare(0, 7, "rthumb+") == 0) e.thumbs = true;
            }
            e.note = author.empty() ? url : (T(19) + author + (url.empty() ? L"" : L"  " + url));
            found.push_back(std::move(e));
        }
    }
    std::sort(found.begin(), found.end(), [](const LayoutEntry& a, const LayoutEntry& b) { return a.name < b.name; });
    g_layouts.insert(g_layouts.end(), found.begin(), found.end());
}
int layout_index(const std::string& id);

void adv_layout_relayout(bool resize_window);
void show_advanced_settings();

int layout_index(const std::string& id) {
    for (size_t i = 0; i < g_layouts.size(); i++)
        if (g_layouts[i].id == id) return int(i);
    return 0;
}
HWND g_rlist = nullptr;   // ローマ字の表に足した綴りの一覧
std::string g_half;   // 詳細設定の窓で選んでいる「半角にする記号」

// その記号を打ったときに入る字 (半角ならそのまま、全角なら 、。・ー「」￥ や全角の記号)
std::wstring sym_shown(wchar_t c, bool half) {
    if (half) return std::wstring(1, c);
    switch (c) {
        case L',': return T(20);
        case L'.': return T(21);
        case L'/': return T(22);
        case L'-': return T(23);
        case L'[': return T(24);
        case L']': return T(25);
        case L'\\': return T(26);
        default: return std::wstring(1, wchar_t(c + 0xFEE0));
    }
}

void sym_label(int i) {
    const bool half = g_half.find(char(SYMS[i])) != std::string::npos;
    SetDlgItemTextW(g_adv, ADV_SYM0 + i, (sym_shown(SYMS[i], half) + (half ? T(27) : T(28))).c_str());
}

// 詳細設定の右の列の下端 (窓の高さを決める)。キー割り当て (341) + 間 (10) + ローマ字の表 (172)
constexpr int ADV_ROMAJI_LIST_H = 176;   // ローマ字の表の高さ (66 では 2 行しか見えなかった、ユーザー 2026-10-20)
constexpr int ADV_RIGHT_BOTTOM = 8 + 341 + 10 + ADV_ROMAJI_LIST_H + 66;   // 右の列の下端 (キー割り当て・ローマ字の表)

// 詳細設定のキー配列の欄を並べ直す: 親指シフトの配列のときだけ親指の設定 (親指キー・連続シフト・単独打鍵) を出し、
// 欄と窓の高さをそれに合わせる (ユーザー 2026-10-16)
void adv_layout_relayout(bool resize_window) {
    if (!g_adv || !g_lgroup) return;
    if (g_adv_scroll.offset != 0) scroll_to(g_adv, g_adv_scroll, 0);
    const int idx = layout_index(g_s.layout);
    const bool any = !g_s.layout.empty();
    const bool thumb = idx > 0 && idx < int(g_layouts.size()) && g_layouts[size_t(idx)].thumbs;
    auto place = [&](HWND h, int x, int y, int w, int hh, bool show) {
        if (!h) return;
        SetWindowPos(h, nullptr, S(x), S(y), S(w), S(hh), SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(h, show ? SW_SHOW : SW_HIDE);
    };
    place(GetDlgItem(g_adv, ADV_LAYOUT_NOTE), 24, g_lgroup_y + 52, 430, 20, any);   // 作者・公式ページ (配列を選んだときだけ)
    int y = g_lgroup_y + (any ? 74 : 52);   // 配列の名前 (と作者) の下
    place(g_lthumb_label, 24, y + 4, 80, 20, thumb);
    place(GetDlgItem(g_adv, ADV_LTHUMBS), 110, y, 200, 200, thumb);
    if (thumb) y += 28;
    place(GetDlgItem(g_adv, ADV_LCONT), 24, y, 430, 22, thumb);
    if (thumb) y += 22;
    place(GetDlgItem(g_adv, ADV_LTAP), 24, y, 430, 22, thumb);
    if (thumb) y += 22;
    place(GetDlgItem(g_adv, ADV_LREP), 24, y, 430, 22, any);
    if (any) y += 24;
    place(g_lother, 24, y + 2, 180, 25, true);
    y += 32;
    place(g_lgroup, 10, g_lgroup_y, 460, y - g_lgroup_y, true);
    // ソフトごとの日本語入力: 右の列のローマ字の表の下 (左の列が変換の欄で長くなり、右下が空いた。ユーザー 2026-11-06)。
    // 一覧は左の列の下端まで伸ばす (最低でも 6 行ほど。64 では 2 行しか見えなかった、ユーザー 2026-10-20)
    const int ay = ADV_RIGHT_BOTTOM + 10;
    const int list_h = std::max(130, y - ay - 56);
    place(g_agroup, 490, ay, 460, list_h + 56, true);
    place(g_alist, 506, ay + 20, 428, list_h, true);
    place(GetDlgItem(g_adv, ADV_ATOGGLE), 506, ay + 24 + list_h, 160, 25, true);
    place(GetDlgItem(g_adv, ADV_ADEL), 674, ay + 24 + list_h, 120, 25, true);
    // 閉じるボタンと窓の高さ (両方の列の下端より下)
    const int bottom = std::max(y, ay + list_h + 56) + 10;
    place(GetDlgItem(g_adv, ADV_CLOSE), 870, bottom, 80, 25, true);
    g_adv_content_h = bottom + 35;
    g_adv_scroll.hwnd = g_adv;
    g_adv_scroll.content_w = S(ADV_CONTENT_W);
    g_adv_scroll.content_h = S(g_adv_content_h);
    if (resize_window) fit_scroll_window(g_adv, g_adv_scroll, S(ADV_CONTENT_W), S(g_adv_content_h), ADV_STYLE);
    else refresh_scroll(g_adv, g_adv_scroll);
    InvalidateRect(g_adv, nullptr, TRUE);
}

// IME を登録し直すと、登録アイコンをいまのタスクバーの色 (ダーク = 白、ライト = 黒) で選び直す (管理者の許可が要る)
void reregister_icon() {
    wchar_t exe[MAX_PATH], sys[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    GetSystemDirectoryW(sys, MAX_PATH);
    // ARM64 では ARM64X の shunti_ime_arm64.dll を登録し直す (x64 版を登録すると x64 アプリ用の CLSID が上書きされる)
    std::wstring dll = L"shunti_ime_x64.dll";
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) dll = L"shunti_ime_arm64.dll";
    std::wstring args = L"/s \"" + (fs::path(exe).parent_path() / dll).wstring() + L"\"";
    std::wstring reg = std::wstring(sys) + L"\\regsvr32.exe";
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(g_adv, L"runas", reg.c_str(), args.c_str(), nullptr, SW_HIDE)) > 32)
        MessageBoxW(g_adv, T(128),
                    L"shunti IME", MB_ICONINFORMATION);
}

void adv_save(bool private_clicked = false) {
    if (g_loading) return;
    HWND keep = g_wnd;
    g_wnd = g_adv;
    const char* themes[] = {"auto", "light", "dark", "custom"};
    g_s.theme = themes[std::clamp(selected(ADV_THEME), 0, 3)];
    g_s.typed_strip = checked(ADV_STRIP);
    g_s.typo_level = std::clamp(selected(ADV_TYPOLV), 0, 2);
    g_s.ctx_left = std::clamp(int(GetDlgItemInt(g_adv, ADV_CTXL, nullptr, FALSE)), 0, CTX_LIMIT);
    g_s.ctx_right = std::clamp(int(GetDlgItemInt(g_adv, ADV_CTXR, nullptr, FALSE)), 0, CTX_LIMIT);
    g_s.half_symbols = g_half;
    g_s.numpad = std::clamp(selected(ADV_NUMPAD), 0, 3);
    g_s.date_top = std::clamp(selected(ADV_DATETOP), 0, 13) - 1;
    g_s.date_full_paren = checked(ADV_DATEPAREN);
    if (private_clicked) g_s.private_mode = checked(ADV_PRIVATE);
    else keep_private();
    check(ADV_PRIVATE, g_s.private_mode);
    g_s.app_default_open = SendDlgItemMessageW(g_adv, ADV_APPOPEN, CB_GETCURSEL, 0, 0) != 1;
    if (!g_layouts.empty()) {
        g_s.layout = g_layouts[size_t(std::clamp(selected(ADV_LAYOUT), 0, int(g_layouts.size()) - 1))].id;
        SetDlgItemTextW(g_adv, ADV_LAYOUT_NOTE, g_layouts[size_t(layout_index(g_s.layout))].note.c_str());
    }
    g_s.layout_thumbs = std::clamp(selected(ADV_LTHUMBS), 0, 2);
    g_s.layout_continuous = checked(ADV_LCONT);
    g_s.layout_thumb_tap = checked(ADV_LTAP);
    g_s.layout_repeat = checked(ADV_LREP);
    g_wnd = keep;
    if (!save_settings(g_dir / L"settings.json", g_s))
        MessageBoxW(g_adv, T(12), L"shunti IME", MB_ICONWARNING);
}

// 配列のファイルを足す: shunti IME の表 (.tsv) のほか、やまぶき・紅皿 (.yab・.bnz)・DvorakJ・Google 日本語入力のローマ字テーブルを
// 表に直し (core/layout_import)、読めるか確かめてから設定のフォルダに layout_my_<名前>.tsv で書く
void layout_add() {
    wchar_t path[MAX_PATH] = L"";
    const std::wstring filter = std::wstring(T(420)) + L'\0' + L"*.tsv;*.yab;*.bnz;*.txt" + L'\0' + L'\0';
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = g_adv;
    of.lpstrFilter = filter.c_str();
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return;
    std::string raw;
    if (!read_file(path, raw)) {
        MessageBoxW(g_adv, T(14), T(13), MB_ICONWARNING);
        return;
    }
    // やまぶき・紅皿は UTF-8、DvorakJ やほかの古い配布物は Shift_JIS のことがある: UTF-8 として読めなければ Shift_JIS
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), int(raw.size()), nullptr, 0) <= 0 && !raw.empty()) {
        const int n = MultiByteToWideChar(932, 0, raw.data(), int(raw.size()), nullptr, 0);
        std::wstring w(size_t(std::max(n, 0)), L'\0');
        if (n > 0) MultiByteToWideChar(932, 0, raw.data(), int(raw.size()), w.data(), n);
        raw = to_utf8(U(w));
    }
    std::wstring stem = fs::path(path).stem().wstring();
    if (stem.compare(0, 7, L"layout_") == 0) stem = stem.substr(7);
    LayoutImport imp;
    std::string err;
    Layout check;
    if (!import_layout(raw, to_utf8(U(stem)), imp, err) || !check.load(imp.tsv, &err) || !check.loaded()) {
        MessageBoxW(g_adv, (std::wstring(T(419)) + L"\n" + W8(err)).c_str(), L"shunti IME", MB_ICONWARNING);
        return;
    }
    // 表の名前 (id) は英数字だけで作る (日本語のファイル名は、同じ名前のものを上書きできるように名前から短い印を作る)。
    // 入っている配列 (nicola など) を隠さないよう my_ を付ける
    std::string id;
    for (wchar_t c : stem) {
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-') id += char(c);
        else if (c >= L'A' && c <= L'Z') id += char(c + 32);
    }
    if (id.size() < stem.size()) {
        uint32_t h = 2166136261u;
        for (wchar_t c : stem) { h ^= uint32_t(c); h *= 16777619u; }
        char hex[16];
        snprintf(hex, sizeof(hex), "%06x", h & 0xFFFFFFu);
        id += (id.empty() ? "" : "_") + std::string(hex);
    }
    id = "my_" + id;
    // できるだけ広く使われている形のまま置く: やまぶき・紅皿は .bnz、ローマ字テーブルは .txt (名前を書いた .bnz と組)。
    // DvorakJ は書き直す処理がまだ無いので shunti IME の表 (.tsv)。同じ名前の別の形は消す (.bnz が先に読まれるため)
    const std::wstring base = (g_dir / (L"layout_" + std::wstring(id.begin(), id.end()))).wstring();
    std::error_code rm;
    for (const wchar_t* ext : {L".bnz", L".txt", L".tsv"}) fs::remove(base + ext, rm);
    auto write = [](const std::wstring& file, const std::string& text) {
        std::ofstream o(file, std::ios::binary);
        o << text;
        o.close();
        return bool(o);
    };
    bool ok;
    if (imp.format == "yab") {
        ok = write(base + L".bnz", raw);
    } else if (imp.format == "romaji") {
        ok = write(base + L".txt", raw) &&
             write(base + L".bnz", "[配列]\r\n名称=" + to_utf8(U(stem)) + "\r\n種類=ローマ字\r\n");
    } else {
        ok = write(base + L".tsv", imp.tsv);
    }
    if (!ok) {
        MessageBoxW(g_adv, T(14), T(13), MB_ICONWARNING);
        return;
    }
    load_layouts();
    HWND cb = GetDlgItem(g_adv, ADV_LAYOUT);
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    for (auto& l : g_layouts) SendMessageW(cb, CB_ADDSTRING, 0, LPARAM(l.name.c_str()));
    g_s.layout = id;
    SendMessageW(cb, CB_SETCURSEL, WPARAM(layout_index(id)), 0);
    adv_save();
    adv_layout_relayout(false);
}


void open_romaji_table() {
    fs::path p = g_dir / L"romaji.tsv";
    std::error_code ec;
    if (!fs::exists(p, ec))
        write_file_atomic(p, "# ローマ字の表に足す綴り: 綴り<TAB>かな (1 行に 1 つ。既にある綴りは上書き)\n# 例:\n# xn\tん\n# la\tぁ\n");
    ShellExecuteW(g_adv, L"open", L"notepad.exe", (L"\"" + p.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

// ローマ字の表に足す綴り (romaji.tsv: 綴り<TAB>かな)
std::vector<std::pair<std::wstring, std::wstring>> romaji_rows() {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    std::string t;
    if (!read_file(g_dir / L"romaji.tsv", t)) return out;
    size_t i = 0;
    while (i < t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        std::string line = t.substr(i, j - i);
        i = j + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t tab = line.find('\t');
        if (line.empty() || line[0] == '#' || tab == std::string::npos) continue;
        out.push_back({W8(line.substr(0, tab)), W8(line.substr(tab + 1))});
    }
    return out;
}

void romaji_save(const std::vector<std::pair<std::wstring, std::wstring>>& rows) {
    std::string t = "# ローマ字の表に足す綴り: 綴り<TAB>かな (詳細設定で編集できます)\n";
    for (auto& r : rows) t += to_utf8(U(r.first)) + "\t" + to_utf8(U(r.second)) + "\n";
    write_file_atomic(g_dir / L"romaji.tsv", t);
}

// ---- ソフトごとの日本語入力 (IME が書く app_open.tsv: 実行ファイルの名前<TAB>1 か 0)

// app_open.tsv の行: 名前 	 オン(1)/オフ(0) [	 窓の名前 [	 印]]。印 noshortcut = そのソフトではショートカットを使わない
struct AppRowS { std::wstring name; bool open = false; std::string title, flags; };
std::vector<AppRowS> app_rows() {
    std::vector<AppRowS> rows;
    std::string t;
    if (!read_file(g_dir / L"app_open.tsv", t)) return rows;
    size_t i = 0;
    while (i < t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        std::string line = t.substr(i, j - i);
        i = j + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> f;
        for (size_t a = 0;;) {
            size_t b = line.find('\t', a);
            f.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        if (f.size() < 2 || f[0].empty()) continue;
        AppRowS r;
        r.name = W8(f[0]);
        for (auto& c : r.name) c = wchar_t(towlower(c));   // 大文字小文字の違う同じソフト (Claude.exe・claude.exe) は 1 つに (後の行が新しい)
        r.open = f[1].substr(0, 1) == "1";
        if (f.size() > 2) r.title = f[2];
        if (f.size() > 3) r.flags = f[3];
        else if (r.name == L"javaw.exe" || r.name == L"java.exe") r.flags = "noshortcut";   // 古い行の Java のソフト (IME と同じ既定)
        bool dup = false;
        for (auto& x : rows) if (x.name == r.name) { x = r; dup = true; }
        if (!dup) rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end(), [](const AppRowS& a, const AppRowS& b) { return a.name < b.name; });
    return rows;
}

void app_write(const std::vector<AppRowS>& rows) {
    std::string o;
    for (auto& r : rows) o += to_utf8(U(r.name)) + "\t" + (r.open ? "1" : "0") + "\t" + r.title + "\t" + r.flags + "\n";
    write_file_atomic(g_dir / L"app_open.tsv", o);
}

bool app_no_shortcut(const AppRowS& r) { return r.flags.find("noshortcut") != std::string::npos; }

void apps_refresh() {
    if (!g_alist) return;
    ListView_DeleteAllItems(g_alist);
    int i = 0;
    for (auto& r : app_rows()) {
        // 窓の名前があれば先に (javaw.exe が Minecraft だと分かるように)
        std::wstring a = r.title.empty() ? r.name : W8(r.title) + L" (" + r.name + L")";
        // オン / オフ / 常にオフ (オフにしてショートカットにも反応しない。ゲーム向け)
        std::wstring b = app_no_shortcut(r) ? T(162) : r.open ? T(29) : T(30);
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = a.data();
        ListView_InsertItem(g_alist, &it);
        ListView_SetItemText(g_alist, i, 1, b.data());
        i++;
    }
}

int app_selected() { return g_alist ? ListView_GetNextItem(g_alist, -1, LVNI_SELECTED) : -1; }

void app_toggle() {
    const int k = app_selected();
    auto rows = app_rows();
    if (k < 0 || k >= int(rows.size())) return;
    // オン → オフ → 常にオフ → オン
    auto& r = rows[size_t(k)];
    if (app_no_shortcut(r)) {
        r.flags.erase(r.flags.find("noshortcut"), 10);
        r.open = true;
    } else if (r.open) {
        r.open = false;
    } else {
        r.flags += "noshortcut";
    }
    app_write(rows);
    apps_refresh();
    ListView_SetItemState(g_alist, k, LVIS_SELECTED, LVIS_SELECTED);
}


void app_del() {
    const int k = app_selected();
    auto rows = app_rows();
    if (k < 0 || k >= int(rows.size())) return;
    rows.erase(rows.begin() + k);   // 消したソフトは次から「初めて使うソフト」の設定になる
    app_write(rows);
    apps_refresh();
}

void romaji_refresh() {
    ListView_DeleteAllItems(g_rlist);
    int i = 0;
    for (auto& r : romaji_rows()) {
        std::wstring a = r.first, b = r.second;
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = a.data();
        ListView_InsertItem(g_rlist, &it);
        ListView_SetItemText(g_rlist, i, 1, b.data());
        i++;
    }
}

std::wstring adv_text(int id) {
    HWND h = GetDlgItem(g_adv, id);
    int n = GetWindowTextLengthW(h);
    std::wstring s(size_t(n) + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(size_t(n));
    return s;
}

void romaji_add() {
    std::wstring k = adv_text(ADV_RKEY), v = adv_text(ADV_RKANA);
    if (k.empty() || v.empty()) return;
    for (auto& c : k) if (c >= L'A' && c <= L'Z') c = wchar_t(c + 32);
    auto rows = romaji_rows();
    rows.erase(std::remove_if(rows.begin(), rows.end(), [&](auto& r) { return r.first == k; }), rows.end());
    rows.push_back({k, v});
    romaji_save(rows);
    SetDlgItemTextW(g_adv, ADV_RKEY, L"");
    SetDlgItemTextW(g_adv, ADV_RKANA, L"");
    romaji_refresh();
}

void romaji_del() {
    int i = ListView_GetNextItem(g_rlist, -1, LVNI_SELECTED);
    auto rows = romaji_rows();
    if (i < 0 || i >= int(rows.size())) return;
    rows.erase(rows.begin() + i);
    romaji_save(rows);
    romaji_refresh();
}

// ---- ショートカットキー (既定も自分で追加も同じ一覧) ----
int press_kind_index(shunti::PressKind k) {
    switch (k) {
        case shunti::PressKind::Double: return 1;
        case shunti::PressKind::Triple: return 2;
        case shunti::PressKind::Long: return 3;
        default: return 0;
    }
}
shunti::PressKind press_kind_from_index(int i) {
    switch (i) {
        case 1: return shunti::PressKind::Double;
        case 2: return shunti::PressKind::Triple;
        case 3: return shunti::PressKind::Long;
        default: return shunti::PressKind::Single;
    }
}
const wchar_t* press_kind_name(shunti::PressKind k) {
    switch (k) {
        case shunti::PressKind::Double: return T(356);
        case shunti::PressKind::Triple: return T(357);
        case shunti::PressKind::Long: return T(358);
        default: return T(355);
    }
}
std::wstring shortcut_line(const std::string& key, const std::string& func) {
    const wchar_t* n = shortcut_func_name(func);
    const std::wstring name = n && *n ? n : W8(func);
    std::string base;
    shunti::PressKind kind = shunti::PressKind::Single;
    shunti::split_press_kind(key, base, kind);
    // 日本語キーボードのキーは日本語の名前で見せる (保存は英字の名前のまま)
    std::wstring k = W8(base);
    for (auto [en, ja] : {std::pair{L"Muhenkan", T(31)}, {L"Henkan", T(32)}, {L"Hiragana", T(33)}, {L"Kana", T(34)}})
        if (size_t i = k.rfind(en); i != std::wstring::npos && i + wcslen(en) == k.size()) { k = k.substr(0, i) + ja; break; }
    if (kind != shunti::PressKind::Single) k += L" (" + std::wstring(press_kind_name(kind)) + L")";
    return k + L" → " + name;
}

void shortcut_refresh() {
    HWND lb = GetDlgItem(g_adv, ADV_SLIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (auto& p : g_s.shortcuts)
        SendMessageW(lb, LB_ADDSTRING, 0, LPARAM(shortcut_line(p.first, p.second).c_str()));
}

// キーと機能の欄の値を読む (キーが押されていなければ false)
bool shortcut_fields(std::string& key, std::string& func) {
    const WORD hot = WORD(SendMessageW(GetDlgItem(g_adv, ADV_SKEY), HKM_GETHOTKEY, 0, 0));
    const UINT vk = LOBYTE(hot);
    if (!vk) return false;
    key = shortcut_key_string(vk, (HIBYTE(hot) & HOTKEYF_CONTROL) != 0, (HIBYTE(hot) & HOTKEYF_SHIFT) != 0,
                              (HIBYTE(hot) & HOTKEYF_ALT) != 0);
    const int ki = int(SendDlgItemMessageW(g_adv, ADV_SKIND, CB_GETCURSEL, 0, 0));
    key = shunti::press_kind_key(key, press_kind_from_index(ki));
    const int fi = int(SendDlgItemMessageW(g_adv, ADV_SFUNC, CB_GETCURSEL, 0, 0));
    if (fi < 0 || fi >= int(shortcut_funcs().size())) return false;
    func = shortcut_funcs()[size_t(fi)].id;
    return true;
}

// 一覧で選ぶとキーと機能の欄に入れる
void shortcut_select() {
    HWND lb = GetDlgItem(g_adv, ADV_SLIST);
    const int i = int(SendMessageW(lb, LB_GETCURSEL, 0, 0));
    if (i < 0 || i >= int(g_s.shortcuts.size())) return;
    const ShortcutKey k = parse_shortcut_key(g_s.shortcuts[size_t(i)].first);
    if (k.ok) {
        const WORD mods = WORD((k.ctrl ? HOTKEYF_CONTROL : 0) | (k.shift ? HOTKEYF_SHIFT : 0) | (k.alt ? HOTKEYF_ALT : 0));
        SendMessageW(GetDlgItem(g_adv, ADV_SKEY), HKM_SETHOTKEY, MAKEWORD(k.vk, mods), 0);
        SendDlgItemMessageW(g_adv, ADV_SKIND, CB_SETCURSEL, WPARAM(press_kind_index(k.press)), 0);
    }
    const std::string& func = g_s.shortcuts[size_t(i)].second;
    for (int f = 0; f < int(shortcut_funcs().size()); f++)
        if (shortcut_funcs()[size_t(f)].id == func) { SendDlgItemMessageW(g_adv, ADV_SFUNC, CB_SETCURSEL, WPARAM(f), 0); break; }
}

void shortcut_add() {
    std::string key, func;
    if (!shortcut_fields(key, func)) return;
    const bool state_func = func == "ime_on" || func == "ime_off";
    for (auto& p : g_s.shortcuts) {
        if (p.first != key) continue;
        if (p.second == func) { shortcut_refresh(); adv_save(); return; }
        if (state_func || p.second == "ime_on" || p.second == "ime_off") continue;
        p.second = func;
        shortcut_refresh();
        adv_save();
        return;
    }
    g_s.shortcuts.push_back({key, func});
    shortcut_refresh();
    adv_save();
}

void shortcut_change() {
    HWND lb = GetDlgItem(g_adv, ADV_SLIST);
    const int i = int(SendMessageW(lb, LB_GETCURSEL, 0, 0));
    if (i < 0 || i >= int(g_s.shortcuts.size())) return;
    std::string key, func;
    if (!shortcut_fields(key, func)) return;
    g_s.shortcuts[size_t(i)] = {key, func};
    shortcut_refresh();
    SendMessageW(lb, LB_SETCURSEL, WPARAM(i), 0);
    adv_save();
}

void shortcut_del() {
    HWND lb = GetDlgItem(g_adv, ADV_SLIST);
    const int i = int(SendMessageW(lb, LB_GETCURSEL, 0, 0));
    if (i < 0 || i >= int(g_s.shortcuts.size())) return;
    g_s.shortcuts.erase(g_s.shortcuts.begin() + i);
    shortcut_refresh();
    adv_save();
}

void shortcut_move(int delta) {
    HWND lb = GetDlgItem(g_adv, ADV_SLIST);
    const int i = int(SendMessageW(lb, LB_GETCURSEL, 0, 0));
    const int j = i + delta;
    if (i < 0 || i >= int(g_s.shortcuts.size()) || j < 0 || j >= int(g_s.shortcuts.size())) return;
    std::swap(g_s.shortcuts[size_t(i)], g_s.shortcuts[size_t(j)]);
    shortcut_refresh();
    SendMessageW(lb, LB_SETCURSEL, WPARAM(j), 0);
    adv_save();
}

void shortcut_reset() {
    const int kmi = std::clamp(int(SendDlgItemMessageW(g_adv, ADV_KEYMAP, CB_GETCURSEL, 0, 0)), 0, 2);
    if (MessageBoxW(g_adv, T(35), L"shunti IME",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    g_s.keymap = keymaps()[size_t(kmi)].id;
    g_s.shortcuts = default_shortcuts(g_s.keymap);
    shortcut_refresh();
    adv_save();
}

// ---- 削除した候補 (2026-12-09、Android・HarmonyOS 版と同じ) ----
// 変換中に Ctrl+Delete で消した候補 (学習の記録の回数 -1) の一覧。戻す・すべて戻す・自分で足す。
// 読みを空けて足した表記は、読みに関係なくその表記を含む候補を出さない
enum { SP_LIST = 800, SP_RESTORE, SP_ALL, SP_READING, SP_WORD, SP_ADD };
HWND g_sp = nullptr, g_sp_list = nullptr;
std::vector<std::pair<u16, u16>> g_sp_rows;

Learning& sp_learning() { static Learning l(g_dir / L"learned.json"); return l; }

void sp_refresh() {
    if (!g_sp) return;
    g_sp_rows = sp_learning().hidden_list();
    ListView_SetItemState(g_sp_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemCountEx(g_sp_list, int(g_sp_rows.size()), LVSICF_NOSCROLL);
    InvalidateRect(g_sp_list, nullptr, FALSE);
    EnableWindow(GetDlgItem(g_sp, SP_ALL), !g_sp_rows.empty());
}

void sp_restore() {
    std::vector<std::pair<u16, u16>> pick;
    for (int i = ListView_GetNextItem(g_sp_list, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(g_sp_list, i, LVNI_SELECTED))
        if (size_t(i) < g_sp_rows.size()) pick.push_back(g_sp_rows[size_t(i)]);
    for (auto& p : pick) sp_learning().unhide(p.first, p.second);
    sp_refresh();
}

void sp_add() {
    const std::string err = sp_learning().hide_manual(U(dlg_text(g_sp, SP_READING)), U(dlg_text(g_sp, SP_WORD)));
    if (!err.empty()) { MessageBoxW(g_sp, W8(err).c_str(), T(292), MB_ICONINFORMATION); return; }
    SetDlgItemTextW(g_sp, SP_READING, L"");
    SetDlgItemTextW(g_sp, SP_WORD, L"");
    sp_refresh();
    SetFocus(GetDlgItem(g_sp, SP_READING));
}

LRESULT CALLBACK sp_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_COMMAND) {
        const int id = LOWORD(w);
        if (id == IDCANCEL) DestroyWindow(h);
        else if (id == IDOK) {
            const HWND f = GetFocus();
            if (f == GetDlgItem(h, SP_READING) || f == GetDlgItem(h, SP_WORD)) sp_add();
        }
        else if (id == SP_RESTORE) sp_restore();
        else if (id == SP_ALL) {
            if (MessageBoxW(h, T(297), T(292), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) == IDOK) { sp_learning().unhide_all(); sp_refresh(); }
        }
        else if (id == SP_ADD) sp_add();
        return 0;
    }
    if (m == WM_NOTIFY) {
        auto* nm = reinterpret_cast<NMHDR*>(l);
        if (g_dark && nm && nm->code == NM_CUSTOMDRAW && nm->hwndFrom == g_sp_list)
            return dark_listview_customdraw(reinterpret_cast<NMLVCUSTOMDRAW*>(l));
        if (nm->idFrom == SP_LIST && nm->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(l)->wVKey == VK_DELETE) sp_restore();
        if (nm->idFrom == SP_LIST && nm->code == LVN_GETDISPINFOW) {
            auto* di = reinterpret_cast<NMLVDISPINFOW*>(l);
            if ((di->item.mask & LVIF_TEXT) && di->item.pszText && di->item.cchTextMax > 0) {
                std::wstring t;
                const size_t row = size_t(di->item.iItem);
                if (row < g_sp_rows.size()) t = di->item.iSubItem == 0 ? (g_sp_rows[row].first.empty() ? std::wstring(T(298)) : W(g_sp_rows[row].first)) : W(g_sp_rows[row].second);
                wcsncpy_s(di->item.pszText, size_t(di->item.cchTextMax), t.c_str(), _TRUNCATE);
            }
        }
        if (nm->idFrom == SP_LIST && (nm->code == LVN_ITEMCHANGED || nm->code == LVN_ODSTATECHANGED))
            EnableWindow(GetDlgItem(h, SP_RESTORE), ListView_GetSelectedCount(g_sp_list) > 0);
        return 0;
    }
    if (m == WM_DESTROY) {
        g_sp = nullptr;
        EnableWindow(g_wnd, TRUE);
        SetForegroundWindow(g_wnd);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void open_suppressed() {
    if (g_sp) { SetForegroundWindow(g_sp); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = sp_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"ShuntiImeSuppressed";
        RegisterClassExW(&wc);
        reg = true;
    }
    RECT r = {0, 0, S(520), S(470)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
    g_sp = CreateWindowExW(0, L"ShuntiImeSuppressed", T(292), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_sp) return;
    HWND keep = g_wnd;
    g_wnd = g_sp;
    make(L"STATIC", T(293), 0, 10, 10, 500, 36, 0);
    g_sp_list = make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP, 10, 50, 500, 250, SP_LIST);
    ListView_SetExtendedListViewStyle(g_sp_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const wchar_t* cols[] = {T(115), T(116)};
    const int widths[] = {220, 250};
    for (int i = 0; i < 2; i++) {
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = const_cast<wchar_t*>(cols[i]);
        c.cx = S(widths[i]);
        ListView_InsertColumn(g_sp_list, i, &c);
    }
    make(L"BUTTON", T(294), BS_PUSHBUTTON | WS_TABSTOP, 10, 308, 120, 25, SP_RESTORE);
    make(L"BUTTON", T(295), BS_PUSHBUTTON | WS_TABSTOP, 140, 308, 120, 25, SP_ALL);
    make(L"BUTTON", T(296), BS_GROUPBOX, 10, 344, 500, 116, 0);
    make(L"STATIC", T(118), 0, 24, 369, 44, 20, 0);
    SetPropW(make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 70, 366, 170, 23, SP_READING), KANA_FIELD_PROP, HANDLE(1));
    make(L"STATIC", T(119), 0, 254, 369, 44, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 300, 366, 196, 23, SP_WORD);
    make(L"STATIC", T(299), 0, 24, 398, 380, 40, 0);
    make(L"BUTTON", T(300), BS_PUSHBUTTON | WS_TABSTOP, 410, 400, 86, 25, SP_ADD);
    g_wnd = keep;
    EnableWindow(GetDlgItem(g_sp, SP_RESTORE), FALSE);
    sp_refresh();
    apply_window_theme(g_sp);
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_sp, SW_SHOW);
}

// ---------------------------------------------------------------- クリップボードの書き換え (12/26)
// テンプレートのオン・オフと自分の決まり。変えるたびに clip_rules.json に書く (shunti_clip.exe がコピーのたびに読む)
enum { CR_ENABLED = 900, CR_NOTIFY, CR_TPL, CR_RULES, CR_DEL, CR_KIND, CR_SITE, CR_FIND, CR_REPL, CR_ADD, CR_TEST, CR_RESULT,
       CR_TITLE, CR_DESC, CR_UPDATE, CR_RESTORE, CR_NOTE, CR_HINT };
HWND g_cr = nullptr, g_cr_rules = nullptr;
cliprules::Rules g_crr;
bool g_cr_loading = false;

std::filesystem::path cr_path() { return g_dir / L"clip_rules.json"; }
std::string U8(const std::wstring& w) { return to_utf8(U(w)); }
std::wstring cr_crlf(const std::string& s) {
    std::wstring w = W8(s), o;
    for (wchar_t c : w) { if (c == L'\n') o += L'\r'; if (c != L'\r') o += c; }
    return o;
}
std::string cr_lf(const std::wstring& w) {
    std::wstring o;
    for (wchar_t c : w) if (c != L'\r') o += c;
    return U8(o);
}

void cr_save() { if (!g_cr_loading) g_crr.save(cr_path()); }

void cr_lv_columns(HWND lv, std::initializer_list<std::pair<const wchar_t*, int>> cols) {
    int i = 0;
    for (auto& c : cols) {
        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = const_cast<wchar_t*>(c.first);
        col.cx = S(c.second);
        ListView_InsertColumn(lv, i++, &col);
    }
}

void cr_set_text(HWND lv, int row, int col, const std::wstring& t) {
    LVITEMW it = {};
    it.iSubItem = col;
    it.pszText = const_cast<wchar_t*>(t.c_str());
    SendMessageW(lv, LVM_SETITEMTEXTW, WPARAM(row), LPARAM(&it));
}

int cr_selected() { return ListView_GetNextItem(g_cr_rules, -1, LVNI_SELECTED); }
cliprules::Rule* cr_rule(int row) { return row >= 0 && size_t(row) < g_crr.rules.size() ? &g_crr.rules[size_t(row)] : nullptr; }

// 選んだ行に合わせて、下の欄を埋める。専用の処理は題名と説明だけ直せる
void cr_show_selected() {
    const cliprules::Rule* r = cr_rule(cr_selected());
    const bool special = r && r->kind == cliprules::Kind::Special;
    g_cr_loading = true;
    if (r) {
        SetDlgItemTextW(g_cr, CR_TITLE, W8(r->title).c_str());
        SetDlgItemTextW(g_cr, CR_DESC, cr_crlf(r->desc).c_str());
        SendDlgItemMessageW(g_cr, CR_KIND, CB_SETCURSEL, WPARAM(int(r->kind)), 0);
        SetDlgItemTextW(g_cr, CR_SITE, W8(r->site).c_str());
        SetDlgItemTextW(g_cr, CR_FIND, W8(r->find).c_str());
        SetDlgItemTextW(g_cr, CR_REPL, W8(r->repl).c_str());
    }
    g_cr_loading = false;
    for (int id : {CR_KIND, CR_SITE, CR_FIND, CR_REPL}) EnableWindow(GetDlgItem(g_cr, id), !special);
    ShowWindow(GetDlgItem(g_cr, CR_NOTE), special ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(g_cr, CR_HINT), special ? SW_HIDE : SW_SHOW);
    EnableWindow(GetDlgItem(g_cr, CR_UPDATE), r != nullptr);
    EnableWindow(GetDlgItem(g_cr, CR_DEL), r != nullptr);
}

void cr_clear_form() {
    ListView_SetItemState(g_cr_rules, -1, 0, LVIS_SELECTED);
    for (int id : {CR_TITLE, CR_DESC, CR_SITE, CR_FIND, CR_REPL}) SetDlgItemTextW(g_cr, id, L"");
    SendDlgItemMessageW(g_cr, CR_KIND, CB_SETCURSEL, 0, 0);
    cr_show_selected();
}

void cr_refresh_rules(int select = -1) {
    g_cr_loading = true;
    ListView_DeleteAllItems(g_cr_rules);
    for (size_t i = 0; i < g_crr.rules.size(); i++) {
        const auto& r = g_crr.rules[i];
        const std::wstring title = W8(r.name());
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = int(i);
        it.pszText = const_cast<wchar_t*>(title.c_str());
        ListView_InsertItem(g_cr_rules, &it);
        cr_set_text(g_cr_rules, int(i), 1, W8(cliprules::kind_label(r.kind)));
        cr_set_text(g_cr_rules, int(i), 2, r.site.empty() ? L"(どこでも)" : W8(r.site));
        ListView_SetCheckState(g_cr_rules, int(i), r.on);
    }
    if (select >= 0 && size_t(select) < g_crr.rules.size()) {
        ListView_SetItemState(g_cr_rules, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g_cr_rules, select, FALSE);
    }
    g_cr_loading = false;
    EnableWindow(GetDlgItem(g_cr, CR_RESTORE), g_crr.missing_templates());
    cr_show_selected();
}

void cr_test() {
    const std::string in = U8(dlg_text(g_cr, CR_TEST));
    const std::string out = in.empty() ? "" : g_crr.apply(in);
    SetDlgItemTextW(g_cr, CR_RESULT, cr_crlf(out).c_str());
}

// 欄を r に読む。専用の処理は題名と説明だけ
bool cr_read_form(cliprules::Rule& r, bool keep_kind) {
    r.title = U8(dlg_text(g_cr, CR_TITLE));
    r.desc = cr_lf(dlg_text(g_cr, CR_DESC));
    if (keep_kind && r.kind == cliprules::Kind::Special) return true;
    const int k = int(SendDlgItemMessageW(g_cr, CR_KIND, CB_GETCURSEL, 0, 0));
    if (k < 0 || k >= cliprules::KIND_USER_N) { MessageBoxW(g_cr, T(395), T(374), MB_ICONINFORMATION); return false; }
    r.kind = cliprules::Kind(k);
    r.site = U8(dlg_text(g_cr, CR_SITE));
    r.find = U8(dlg_text(g_cr, CR_FIND));
    r.repl = U8(dlg_text(g_cr, CR_REPL));
    if (r.kind == cliprules::Kind::UrlOnly ? r.site.empty() : r.find.empty()) { MessageBoxW(g_cr, T(389), T(374), MB_ICONINFORMATION); return false; }
    return true;
}

void cr_add() {
    cliprules::Rule r;
    if (!cr_read_form(r, false)) return;
    g_crr.rules.push_back(r);
    cr_save();
    cr_refresh_rules();
    cr_clear_form();
    cr_test();
}

void cr_update() {
    const int row = cr_selected();
    cliprules::Rule* dst = cr_rule(row);
    if (!dst) return;
    cliprules::Rule r = *dst;
    if (!cr_read_form(r, true)) return;
    *dst = r;
    cr_save();
    cr_refresh_rules(row);
    cr_test();
}

void cr_del() {
    std::vector<int> pick;
    for (int i = ListView_GetNextItem(g_cr_rules, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(g_cr_rules, i, LVNI_SELECTED)) pick.push_back(i);
    for (auto it = pick.rbegin(); it != pick.rend(); ++it) if (size_t(*it) < g_crr.rules.size()) g_crr.rules.erase(g_crr.rules.begin() + *it);
    cr_save();
    cr_refresh_rules();
    cr_clear_form();
    cr_test();
}

void cr_restore() {
    if (MessageBoxW(g_cr, T(394), T(374), MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    g_crr.restore_templates();
    cr_save();
    cr_refresh_rules();
    cr_test();
}

LRESULT CALLBACK cr_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_COMMAND) {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == IDCANCEL) DestroyWindow(h);
        else if (id == IDOK) {
            const HWND f = GetFocus();
            if (f == GetDlgItem(h, CR_FIND) || f == GetDlgItem(h, CR_REPL) || f == GetDlgItem(h, CR_SITE) || f == GetDlgItem(h, CR_TITLE)) {
                if (IsWindowEnabled(GetDlgItem(h, CR_UPDATE))) cr_update(); else cr_add();
            }
        }
        else if ((id == CR_ENABLED || id == CR_NOTIFY) && code == BN_CLICKED) {
            g_crr.enabled = IsDlgButtonChecked(h, CR_ENABLED) == BST_CHECKED;
            g_crr.notify = IsDlgButtonChecked(h, CR_NOTIFY) == BST_CHECKED;
            cr_save();
        }
        else if (id == CR_ADD) cr_add();
        else if (id == CR_UPDATE) cr_update();
        else if (id == CR_DEL) cr_del();
        else if (id == CR_RESTORE) cr_restore();
        else if (id == CR_TEST && code == EN_CHANGE) cr_test();
        return 0;
    }
    if (m == WM_NOTIFY) {
        auto* nm = reinterpret_cast<NMHDR*>(l);
        if (g_dark && nm->code == NM_CUSTOMDRAW && nm->hwndFrom == g_cr_rules)
            return dark_listview_customdraw(reinterpret_cast<NMLVCUSTOMDRAW*>(l));
        if (nm->idFrom == CR_RULES && nm->code == LVN_ITEMCHANGED && !g_cr_loading) {
            auto* iv = reinterpret_cast<NMLISTVIEW*>(l);
            if ((iv->uChanged & LVIF_STATE) && ((iv->uNewState ^ iv->uOldState) & LVIS_STATEIMAGEMASK) && iv->iItem >= 0) {
                const bool on = ListView_GetCheckState(g_cr_rules, iv->iItem) != 0;
                if (cliprules::Rule* r = cr_rule(iv->iItem)) r->on = on;
                cr_save();
                cr_test();
            }
            if ((iv->uChanged & LVIF_STATE) && ((iv->uNewState ^ iv->uOldState) & LVIS_SELECTED)) cr_show_selected();
        }
        if (nm->idFrom == CR_RULES && nm->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(l)->wVKey == VK_DELETE) cr_del();
        return 0;
    }
    if (m == WM_DESTROY) {
        g_cr = nullptr;
        EnableWindow(g_wnd, TRUE);
        SetForegroundWindow(g_wnd);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void open_clip_rules() {
    if (g_cr) { SetForegroundWindow(g_cr); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = cr_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"ShuntiImeClipRules";
        RegisterClassExW(&wc);
        reg = true;
    }
    g_crr = cliprules::Rules();
    g_crr.load(cr_path());
    RECT r = {0, 0, S(660), S(790)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
    g_cr = CreateWindowExW(0, L"ShuntiImeClipRules", T(374), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_cr) return;
    HWND keep = g_wnd;
    g_wnd = g_cr;
    make(L"BUTTON", T(375), BS_AUTOCHECKBOX | WS_TABSTOP, 10, 8, 300, 22, CR_ENABLED);
    make(L"BUTTON", T(376), BS_AUTOCHECKBOX | WS_TABSTOP, 320, 8, 300, 22, CR_NOTIFY);
    make(L"STATIC", T(377), 0, 10, 38, 640, 20, 0);
    g_cr_rules = make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_BORDER | WS_TABSTOP, 10, 58, 640, 260, CR_RULES);
    ListView_SetExtendedListViewStyle(g_cr_rules, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
    cr_lv_columns(g_cr_rules, {{T(380), 300}, {T(379), 130}, {T(381), 185}});
    make(L"BUTTON", T(386), BS_PUSHBUTTON | WS_TABSTOP, 10, 324, 90, 25, CR_DEL);
    make(L"BUTTON", T(392), BS_PUSHBUTTON | WS_TABSTOP, 470, 324, 180, 25, CR_RESTORE);
    make(L"BUTTON", T(384), BS_GROUPBOX, 10, 356, 640, 296, 0);
    make(L"STATIC", T(380), 0, 24, 381, 70, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 104, 378, 532, 23, CR_TITLE);
    make(L"STATIC", T(390), 0, 24, 412, 70, 20, 0);
    make(L"EDIT", L"", ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER | WS_TABSTOP, 104, 409, 532, 72, CR_DESC);
    make(L"STATIC", T(379), 0, 24, 494, 70, 20, 0);
    HWND kind = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 104, 491, 170, 200, CR_KIND);
    for (int k = 0; k <= 5; k++) SendMessageW(kind, CB_ADDSTRING, 0, LPARAM(W8(cliprules::kind_label(cliprules::Kind(k))).c_str()));
    SendMessageW(kind, CB_SETCURSEL, 0, 0);
    make(L"STATIC", T(381), 0, 290, 494, 50, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 344, 491, 292, 23, CR_SITE);
    make(L"STATIC", T(382), 0, 24, 525, 80, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 104, 522, 230, 23, CR_FIND);
    make(L"STATIC", T(383), 0, 344, 525, 70, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 414, 522, 222, 23, CR_REPL);
    make(L"STATIC", T(388), 0, 24, 552, 612, 54, CR_HINT);
    make(L"STATIC", T(393), 0, 24, 552, 612, 54, CR_NOTE);
    make(L"BUTTON", T(385), BS_PUSHBUTTON | WS_TABSTOP, 466, 614, 80, 27, CR_ADD);
    make(L"BUTTON", T(391), BS_PUSHBUTTON | WS_TABSTOP, 556, 614, 80, 27, CR_UPDATE);
    make(L"STATIC", T(387), 0, 10, 662, 640, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 10, 682, 640, 23, CR_TEST);
    make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_BORDER | WS_VSCROLL, 10, 710, 640, 44, CR_RESULT);
    make(L"BUTTON", T(71), BS_DEFPUSHBUTTON | WS_TABSTOP, 570, 760, 80, 25, IDCANCEL);
    g_wnd = keep;

    g_cr_loading = true;
    CheckDlgButton(g_cr, CR_ENABLED, g_crr.enabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_cr, CR_NOTIFY, g_crr.notify ? BST_CHECKED : BST_UNCHECKED);
    g_cr_loading = false;
    cr_refresh_rules();
    apply_window_theme(g_cr);
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_cr, SW_SHOW);
}

LRESULT CALLBACK adv_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_NOTIFY && g_dark) {
        auto* nm = reinterpret_cast<NMHDR*>(l);
        if (nm && nm->code == NM_CUSTOMDRAW && (nm->hwndFrom == g_rlist || nm->hwndFrom == g_alist))
            return dark_listview_customdraw(reinterpret_cast<NMLVCUSTOMDRAW*>(l));
    }
    if (m == WM_GETMINMAXINFO) {
        apply_min_size(h, reinterpret_cast<MINMAXINFO*>(l), ADV_CONTENT_W, ADV_STYLE);
        return 0;
    }
    if (m == WM_SIZE) { refresh_scroll(h, g_adv_scroll); return 0; }
    if (m == WM_DPICHANGED) {
        if (g_adv != h) return DefWindowProcW(h, m, w, l);
        const UINT dpi = HIWORD(w);
        const RECT* sug = reinterpret_cast<const RECT*>(l);
        SetWindowPos(h, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (dpi != g_dpi) rebuild_advanced_for_dpi(dpi);
        else adv_layout_relayout(true);
        return 0;
    }
    if (m == WM_VSCROLL) { scroll_vscroll(h, g_adv_scroll, w); return 0; }
    if (m == WM_MOUSEWHEEL) { scroll_wheel(h, g_adv_scroll, w); return 0; }
    if (m == WM_ACTIVATE && LOWORD(w) != WA_INACTIVE) {   // メインの窓と同じ。古い値で書き戻さない
        const std::string layout = g_s.layout;
        load_settings(g_dir / L"settings.json", g_s);
        show_advanced_settings();
        if (g_s.layout != layout) adv_layout_relayout(false);
    }
    if (m == WM_COMMAND) {
        int id = LOWORD(w), code = HIWORD(w);
        if (id == ADV_CLOSE || id == IDCANCEL) DestroyWindow(h);
        else if ((id == ADV_NUMPAD || id == ADV_DATETOP || id == ADV_PAGE || id == ADV_APPOPEN || id == ADV_THEME || id == ADV_TYPOLV) && code == CBN_SELCHANGE) {
            adv_save();
            if (id == ADV_THEME) {   // カスタムに替えた・外したら、設定の画面の色も替える
                refresh_window_colors();
                EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL { apply_window_theme(w); return TRUE; }, 0);
            }
        }
        else if (id == ADV_THEME_EDIT) open_theme_editor();
        else if ((id == ADV_CTXL || id == ADV_CTXR) && code == EN_CHANGE) adv_save();
        else if (id == ADV_ICON) reregister_icon();
        else if ((id == ADV_STRIP || id == ADV_DATEPAREN) && code == BN_CLICKED) adv_save();
        else if (id >= ADV_SYM0 && id < ADV_SYM0 + 64 && code == BN_CLICKED) {   // 押すたびに全角 ⇔ 半角
            const char c = char(SYMS[id - ADV_SYM0]);
            const size_t at = g_half.find(c);
            if (at == std::string::npos) g_half += c; else g_half.erase(at, 1);
            sym_label(id - ADV_SYM0);
            adv_save();
        }
        else if (id == ADV_PRIVATE && code == BN_CLICKED) adv_save(true);
        else if (id == ADV_ROMAJI) open_romaji_table();
        else if ((id == ADV_LAYOUT || id == ADV_LTHUMBS) && code == CBN_SELCHANGE) { adv_save(); adv_layout_relayout(false); }
        else if ((id == ADV_LCONT || id == ADV_LTAP || id == ADV_LREP) && code == BN_CLICKED) adv_save();
        else if (id == ADV_LADD && code == BN_CLICKED) layout_add();
        else if (id == ADV_RADD) romaji_add();
        else if (id == ADV_RDEL) romaji_del();
        else if (id == ADV_ATOGGLE) app_toggle();
        else if (id == ADV_ADEL) app_del();
        else if (id == ADV_SLIST && code == LBN_SELCHANGE) shortcut_select();
        else if (id == ADV_SADD) shortcut_add();
        else if (id == ADV_SCHG) shortcut_change();
        else if (id == ADV_SDEL) shortcut_del();
        else if (id == ADV_SUP) shortcut_move(-1);
        else if (id == ADV_SDOWN) shortcut_move(1);
        else if (id == ADV_SRESET) shortcut_reset();
        return 0;
    }
    if (m == WM_DESTROY) {
        g_adv = nullptr;
        g_adv_scroll = {};
        EnableWindow(g_wnd, TRUE);
        SetForegroundWindow(g_wnd);
        const UINT main_dpi = GetDpiForWindow(g_wnd);
        if (main_dpi != g_dpi) use_dpi(main_dpi);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// 更新を調べた結果を知らせる
void show_update(const shunti::update::Latest& l, bool interactive) {
    if (l.version.empty()) {
        if (interactive) MessageBoxW(g_wnd, (T(38) + l.error).c_str(), L"shunti IME", MB_ICONWARNING);
        return;
    }
    if (!shunti::update::older(VERSION, l.version)) {
        if (interactive) MessageBoxW(g_wnd, (std::wstring(T(39)) + VERSION + T(40)).c_str(), L"shunti IME", MB_ICONINFORMATION);
        return;
    }
    std::wstring changes;   // 変更点の箇条書き (Release の本文から)
    for (auto& c : l.changes) changes += L"・" + c + L"\n";
    if (!changes.empty()) changes = T(167) + changes + L"\n";
    const std::wstring q = T(41) + l.version + T(42) + VERSION + T(43) + changes + T(44) + T(45);
    const int a = MessageBoxW(g_wnd, q.c_str(), T(46), MB_ICONQUESTION | MB_YESNOCANCEL);
    if (a == IDNO) { ShellExecuteW(g_wnd, L"open", l.page_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
    if (a != IDYES) return;
    std::wstring err;
    if (!shunti::update::download_and_install(l, err)) {
        MessageBoxW(g_wnd, (T(47) + err).c_str(), L"shunti IME", MB_ICONERROR);
        return;
    }
    PostMessageW(g_wnd, WM_CLOSE, 0, 0);   // 設定画面も入れ直すので閉じる
}

// 更新の確認 (GitHub の最新の Windows 版)。interactive = ボタンから (結果を必ず知らせる)。開いたときは 1 日 1 回まで、新しい版があるときだけ知らせる
void check_update(bool interactive) {
    if (interactive) {
        HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
        const shunti::update::Latest l = shunti::update::find_latest();
        SetCursor(old);
        show_update(l, true);
        return;
    }
    const std::filesystem::path stamp = g_dir / L"update_check.txt";
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(stamp, ec);
    if (!ec && std::filesystem::file_time_type::clock::now() - t < std::chrono::hours(24)) return;
    write_file_atomic(stamp, "checked\n");
    // 開いたときの確認は裏で (ネットが遅くても画面を止めない)。結果は WM_APP + 8 で受け取る
    HWND wnd = g_wnd;
    std::thread([wnd] {
        auto* l = new shunti::update::Latest(shunti::update::find_latest());
        if (!PostMessageW(wnd, WM_APP + 8, 0, LPARAM(l))) delete l;
    }).detach();
}


// 12/09 Windows のキー入力欄 (HOTKEY_CLASS) は Space・Enter・Tab・Backspace・Delete・Esc を受け付けない。
// Ctrl+Shift+Space (声の入力の既定) などを割り当てられるよう、これらは自分で HKM_SETHOTKEY する。Tab は修飾キーつきの時だけ (無ければ欄の移動)
// 修飾キー単独 (Ctrl・Shift・Alt を押して離すだけ) も、ほかのキーを挟まずに離した時だけキーとして入れる
UINT g_hotkey_mod = 0;
bool g_hotkey_other = false;
UINT hotkey_generic_mod(UINT vk) {
    switch (vk) {
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return VK_CONTROL;
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return VK_SHIFT;
        case VK_MENU: case VK_LMENU: case VK_RMENU: return VK_MENU;
        default: return 0;
    }
}
LRESULT CALLBACK hotkey_sub(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if (msg == WM_KILLFOCUS) {
        g_hotkey_mod = 0;
        g_hotkey_other = false;
        return DefSubclassProc(h, msg, wp, lp);
    }
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
        const UINT vk = UINT(wp);
        const UINT gmod = hotkey_generic_mod(vk);
        if (gmod) {
            if (!(lp & (1 << 30))) {   // 押しっぱなしの繰り返しは無視
                if (!g_hotkey_mod) { g_hotkey_mod = vk; g_hotkey_other = false; }
                else if (hotkey_generic_mod(g_hotkey_mod) != gmod) g_hotkey_other = true;
            }
            return DefSubclassProc(h, msg, wp, lp);
        }
        if (g_hotkey_mod) g_hotkey_other = true;
        const bool special = vk == VK_SPACE || vk == VK_RETURN || vk == VK_BACK || vk == VK_DELETE || vk == VK_ESCAPE || vk == VK_TAB;
        if (vk == VK_TAB && !ctrl && !shift && !alt) {   // 欄の移動
            SetFocus(GetNextDlgTabItem(GetParent(h), h, FALSE));
            return 0;
        }
        if (special) {
            const WORD mods = WORD((ctrl ? HOTKEYF_CONTROL : 0) | (shift ? HOTKEYF_SHIFT : 0) | (alt ? HOTKEYF_ALT : 0));
            const bool ext = vk == VK_DELETE;
            SendMessageW(h, HKM_SETHOTKEY, MAKEWORD(BYTE(vk), mods | (ext ? HOTKEYF_EXT : 0)), 0);
            SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), EN_CHANGE), LPARAM(h));
            return 0;
        }
    }
    if (msg == WM_KEYUP || msg == WM_SYSKEYUP) {
        const UINT vk = UINT(wp);
        if (g_hotkey_mod && hotkey_generic_mod(vk) == hotkey_generic_mod(g_hotkey_mod)) {
            const bool alone = !g_hotkey_other;
            g_hotkey_mod = 0;
            g_hotkey_other = false;
            const UINT gmod = hotkey_generic_mod(vk);
            const bool others = (gmod != VK_CONTROL && GetKeyState(VK_CONTROL) < 0) || (gmod != VK_SHIFT && GetKeyState(VK_SHIFT) < 0) ||
                                (gmod != VK_MENU && GetKeyState(VK_MENU) < 0);
            if (alone && gmod && !others) {
                SendMessageW(h, HKM_SETHOTKEY, MAKEWORD(BYTE(gmod), 0), 0);
                SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), EN_CHANGE), LPARAM(h));
                return 0;
            }
        }
    }
    if ((msg == WM_CHAR || msg == WM_SYSCHAR) && (wp == L' ' || wp == 13 || wp == 9 || wp == 8 || wp == 27)) return 0;
    return DefSubclassProc(h, msg, wp, lp);
}

// 詳細設定の部品に g_s の値を映す (開いたときと、前に出て設定を読み直したとき)
void show_advanced_settings() {
    HWND keep = g_wnd;
    g_wnd = g_adv;
    g_loading = true;
    g_half = g_s.half_symbols;
    for (int i = 0; SYMS[i]; i++) sym_label(i);
    select(ADV_THEME, g_s.theme == "light" ? 1 : g_s.theme == "dark" ? 2 : g_s.theme == "custom" ? 3 : 0);
    check(ADV_STRIP, g_s.typed_strip);
    select(ADV_NUMPAD, g_s.numpad);
    select(ADV_DATETOP, std::clamp(g_s.date_top, -1, 12) + 1);
    check(ADV_DATEPAREN, g_s.date_full_paren);
    select(ADV_TYPOLV, std::clamp(g_s.typo_level, 0, 2));
    SetDlgItemInt(g_adv, ADV_CTXL, UINT(std::clamp(g_s.ctx_left, 0, CTX_LIMIT)), FALSE);
    SetDlgItemInt(g_adv, ADV_CTXR, UINT(std::clamp(g_s.ctx_right, 0, CTX_LIMIT)), FALSE);
    check(ADV_PRIVATE, g_s.private_mode);
    select(ADV_APPOPEN, g_s.app_default_open ? 0 : 1);
    select(ADV_KEYMAP, g_s.keymap == "atok" ? 1 : g_s.keymap == "kotoeri" ? 2 : 0);
    select(ADV_LAYOUT, layout_index(g_s.layout));
    select(ADV_LTHUMBS, g_s.layout_thumbs);
    check(ADV_LCONT, g_s.layout_continuous);
    check(ADV_LTAP, g_s.layout_thumb_tap);
    check(ADV_LREP, g_s.layout_repeat);
    if (!g_layouts.empty()) SetWindowTextW(GetDlgItem(g_adv, ADV_LAYOUT_NOTE), g_layouts[size_t(layout_index(g_s.layout))].note.c_str());
    g_loading = false;
    g_wnd = keep;
}

void create_advanced_controls() {
    int y = 8;
    group(T(49), y, 138);
    for (int i = 0; SYMS[i]; i++)
        make(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 24 + (i % 8) * 54, y + 24 + (i / 8) * 28, 50, 25, ADV_SYM0 + i);
    y += 146;
    group(T(50), y, 140);
    make(L"STATIC", T(51), 0, 24, y + 27, 120, 20, 0);
    combo(150, y + 23, 300, ADV_NUMPAD, {T(52), T(53), T(54), T(313)});
    // 候補の窓の数は「見た目を編集」へ移した (12/27 ユーザー)
    make(L"STATIC", T(56), 0, 24, y + 57, 120, 20, 0);
    combo(150, y + 53, 300, ADV_APPOPEN, {T(57), T(58)});
    // 日付の候補 (issue #92): 先頭に出す形と、曜日のカッコを全角に。並びは date_forms の番号 (先頭の「決めない」が -1)
    make(L"STATIC", T(396), 0, 24, y + 87, 120, 20, 0);
    combo(150, y + 83, 300, ADV_DATETOP, {T(397), L"2026年1月7日", L"2026年1月7日(木)", L"1月7日", L"1月7日(木)", L"1月7日(木曜日)",
                                          L"1/7", L"1/7(木)", L"2026/1/7", L"2026-1-7", L"令和8年1月7日", L"令和8年1月7日(木)", L"20260107", L"260107"});
    make(L"BUTTON", T(398), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 113, 430, 22, ADV_DATEPAREN);
    y += 148;
    // 変換: 打ち間違いの直しの強さ・文脈を読む字数 (ユーザー 2026-11-06。打ち間違いは typo_bias_of、字数は数字で)
    group(T(222), y, 106);
    make(L"STATIC", T(223), 0, 24, y + 27, 120, 20, 0);
    combo(150, y + 23, 300, ADV_TYPOLV, {T(224), T(225), T(226)});
    // 文脈を読む字数は数字で (0〜80。ユーザー 2026-11-06「自分で入力できるように」)
    make(L"STATIC", T(227), 0, 24, y + 57, 120, 20, 0);
    make(L"STATIC", T(228), 0, 150, y + 57, 24, 20, 0);
    make(L"EDIT", L"", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 176, y + 54, 50, 23, ADV_CTXL);
    make(L"STATIC", T(229), 0, 240, y + 57, 36, 20, 0);
    make(L"EDIT", L"", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 278, y + 54, 50, 23, ADV_CTXR);
    make(L"STATIC", T(230), 0, 24, y + 82, 440, 20, 0);
    y += 114;
    group(T(95), y, 112);
    make(L"STATIC", T(96), 0, 24, y + 27, 170, 20, 0);
    combo(200, y + 23, 250, ADV_THEME, {T(97), T(98), T(99), T(343)});
    make(L"BUTTON", T(100), BS_PUSHBUTTON | WS_TABSTOP, 24, y + 52, 250, 25, ADV_ICON);
    make(L"BUTTON", T(322), BS_PUSHBUTTON | WS_TABSTOP, 286, y + 52, 162, 25, ADV_THEME_EDIT);
    make(L"BUTTON", T(188), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 82, 430, 22, ADV_STRIP);
    y += 120;
    group(T(59), y, 56);   // 辞書の書き出しは「辞書の管理」へ (2026-11-18 ユーザー)
    make(L"BUTTON", T(60), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 22, 430, 22, ADV_PRIVATE);
    y += 64;
    g_lgroup_y = y;
    g_lgroup = make(L"BUTTON", T(62), BS_GROUPBOX, 10, y, 460, 198, 0);
    {
        load_layouts();
        HWND cb = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 24, y + 23, 300, 400, ADV_LAYOUT);
        for (auto& l : g_layouts) SendMessageW(cb, CB_ADDSTRING, 0, LPARAM(l.name.c_str()));
    }
    make(L"STATIC", L"", 0, 24, y + 52, 430, 20, ADV_LAYOUT_NOTE);
    // 流儀の分かれる所 (配列ソフトの設定と同じ)。位置は adv_layout_relayout が決める
    g_lthumb_label = make(L"STATIC", T(63), 0, 24, y + 78, 80, 20, 0);
    combo(110, y + 74, 200, ADV_LTHUMBS, {T(64), T(65), T(66)});
    make(L"BUTTON", T(67), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 102, 430, 22, ADV_LCONT);
    make(L"BUTTON", T(68), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 124, 430, 22, ADV_LTAP);
    make(L"BUTTON", T(69), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 146, 430, 22, ADV_LREP);
    g_lother = make(L"BUTTON", T(418), WS_TABSTOP, 24, y + 172, 180, 25, ADV_LADD);
    make(L"BUTTON", T(71), BS_DEFPUSHBUTTON | WS_TABSTOP, 870, y, 80, 25, ADV_CLOSE);

    // ---- 右の列: ショートカットキー・ローマ字の表 ----
    auto rgroup = [](const wchar_t* t, int gy, int h) { make(L"BUTTON", t, BS_GROUPBOX, 490, gy, 460, h, 0); };
    int ry = 8;
    rgroup(T(72), ry, 341);
    make(L"STATIC", T(73), 0, 506, ry + 24, 30, 20, 0);
    {
        HWND cb = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP, 542, ry + 20, 120, 200, ADV_KEYMAP);
        for (auto& km : keymaps()) SendMessageW(cb, CB_ADDSTRING, 0, LPARAM(km.name));
    }
    make(L"BUTTON", T(74), BS_PUSHBUTTON | WS_TABSTOP, 820, ry + 20, 114, 25, ADV_SRESET);
    // 既定も自分で追加も同じ一覧 (上から順に、使える状態のものが効く)
    make(WC_LISTBOXW, L"", LBS_NOTIFY | WS_BORDER | WS_VSCROLL | WS_TABSTOP, 506, ry + 52, 428, 182, ADV_SLIST);
    make(L"STATIC", T(75), 0, 506, ry + 242, 40, 20, 0);
    SetWindowSubclass(make(HOTKEY_CLASSW, L"", WS_BORDER | WS_TABSTOP, 548, ry + 238, 130, 23, ADV_SKEY), hotkey_sub, 1, 0);
    make(L"STATIC", T(76), 0, 686, ry + 242, 40, 20, 0);
    {
        HWND cb = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 728, ry + 238, 206, 300, ADV_SFUNC);
        for (auto& f : shortcut_funcs()) SendMessageW(cb, CB_ADDSTRING, 0, LPARAM(f.name));
        SendMessageW(cb, CB_SETCURSEL, 0, 0);
    }
    make(L"STATIC", T(354), 0, 506, ry + 270, 60, 20, 0);
    {
        HWND cb = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 568, ry + 266, 140, 200, ADV_SKIND);
        for (const wchar_t* k : {T(355), T(356), T(357), T(358)}) SendMessageW(cb, CB_ADDSTRING, 0, LPARAM(k));
        SendMessageW(cb, CB_SETCURSEL, 0, 0);
    }
    make(L"BUTTON", T(77), BS_PUSHBUTTON | WS_TABSTOP, 506, ry + 296, 60, 25, ADV_SADD);
    make(L"BUTTON", T(78), BS_PUSHBUTTON | WS_TABSTOP, 574, ry + 296, 60, 25, ADV_SCHG);
    make(L"BUTTON", T(79), BS_PUSHBUTTON | WS_TABSTOP, 642, ry + 296, 60, 25, ADV_SDEL);
    make(L"BUTTON", T(80), BS_PUSHBUTTON | WS_TABSTOP, 800, ry + 296, 60, 25, ADV_SUP);
    make(L"BUTTON", T(81), BS_PUSHBUTTON | WS_TABSTOP, 868, ry + 296, 60, 25, ADV_SDOWN);
    make(L"STATIC", T(321), 0, 506, ry + 322, 432, 18, 0);
    shortcut_refresh();
    ry += 351;
    rgroup(T(82), ry, ADV_ROMAJI_LIST_H + 66);
    g_rlist = make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP, 506, ry + 22, 428, ADV_ROMAJI_LIST_H, ADV_RLIST);
    const int rb = ry + 22 + ADV_ROMAJI_LIST_H;   // 表の下端 (入力欄はその下)
    ListView_SetExtendedListViewStyle(g_rlist, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    {
        const wchar_t* cols[] = {T(83), T(84)};
        for (int i = 0; i < 2; i++) {
            LVCOLUMNW c = {};
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = const_cast<wchar_t*>(cols[i]);
            c.cx = S(200);
            ListView_InsertColumn(g_rlist, i, &c);
        }
    }
    make(L"STATIC", T(85), 0, 506, rb + 11, 40, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 548, rb + 8, 100, 23, ADV_RKEY);
    make(L"STATIC", T(86), 0, 660, rb + 11, 40, 20, 0);
    make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 702, rb + 8, 100, 23, ADV_RKANA);
    make(L"BUTTON", T(77), BS_PUSHBUTTON | WS_TABSTOP, 810, rb + 7, 60, 25, ADV_RADD);
    make(L"BUTTON", T(79), BS_PUSHBUTTON | WS_TABSTOP, 874, rb + 7, 60, 25, ADV_RDEL);
    romaji_refresh();
    // ソフトごとの日本語入力のオン・オフ (ソフトを閉じたときの状態を覚えて、次に起動したとき戻す。ユーザー 2026-10-20)
    // 右の列のローマ字の表の下 (位置は adv_layout_relayout が決める。一覧の高さは左の列の下端に合わせ、窓を縦に長くしない)
    g_agroup = make(L"BUTTON", T(87), BS_GROUPBOX, 10, 0, 460, 120, 0);
    g_alist = make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP, 26, 20, 428, 64, ADV_ALIST);
    ListView_SetExtendedListViewStyle(g_alist, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    {
        const wchar_t* cols[] = {T(88), T(89)};
        const int widths[] = {300, 100};
        for (int i = 0; i < 2; i++) {
            LVCOLUMNW c = {};
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = const_cast<wchar_t*>(cols[i]);
            c.cx = S(widths[i]);
            ListView_InsertColumn(g_alist, i, &c);
        }
    }
    make(L"BUTTON", T(90), BS_PUSHBUTTON | WS_TABSTOP, 26, 88, 160, 25, ADV_ATOGGLE);
    make(L"BUTTON", T(91), BS_PUSHBUTTON | WS_TABSTOP, 194, 88, 120, 25, ADV_ADEL);
    apps_refresh();
    show_advanced_settings();
    adv_layout_relayout(true);
}

// ---------------- 見た目の編集 (別の窓): 候補の窓・読みの帯・モードの表示の色と形 ----------------
HWND g_te = nullptr, g_te_preview = nullptr, g_te_owner = nullptr;
ThemeCustom g_te_theme;
int g_te_set = 0;                // 0 = ライト、1 = ダーク
bool g_te_loading = false;
constexpr int TE_CONTENT_W = 760;
constexpr int TE_CONTENT_H = 610;
constexpr DWORD TE_STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MAXIMIZEBOX;
enum {
    TE_PREVIEW = 900, TE_LIGHT, TE_DARK, TE_PREVIEW_LABEL,
    TE_COLOR0 = 910,
    TE_FONT = 930, TE_FONT_LABEL, TE_RADIUS, TE_SPACING, TE_SCALE, TE_OPACITY,
    TE_RESET = 940, TE_SAVE, TE_CLOSE, TE_EXPORT, TE_IMPORT, TE_PAGE,
};
struct TeColorDef { int label; std::string ThemeSet::* field; };
const TeColorDef TE_COLORS[] = {
    {324, &ThemeSet::bg},       {325, &ThemeSet::text},     {326, &ThemeSet::sub},
    {327, &ThemeSet::chip},     {328, &ThemeSet::strip_bg}, {329, &ThemeSet::sel_bg},
    {330, &ThemeSet::sel_text}, {331, &ThemeSet::accent},   {332, &ThemeSet::border},
};
constexpr int TE_COLOR_N = int(sizeof(TE_COLORS) / sizeof(TE_COLORS[0]));
// 設定の画面の色 (12/25)。空 = Windows に合わせる。右クリックで空に戻す
const TeColorDef TE_WIN_COLORS[] = {
    {365, &ThemeSet::win_bg}, {366, &ThemeSet::win_ctrl}, {367, &ThemeSet::win_text}, {368, &ThemeSet::win_sel},
};
constexpr int TE_WIN_N = int(sizeof(TE_WIN_COLORS) / sizeof(TE_WIN_COLORS[0]));
constexpr int TE_WIN0 = 960;
constexpr int TE_WIN_RESET = 970;

ThemeSet& te_cur() { return g_te_set == 1 ? g_te_theme.dark : g_te_theme.light; }
const ThemeSet& te_cur_const() { return g_te_set == 1 ? g_te_theme.dark : g_te_theme.light; }

LRESULT CALLBACK te_preview_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        paint_theme_preview(dc, rc, te_cur_const(), g_te_set == 1, int(GetDpiForWindow(h)));
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProcW(h, m, w, l);
}

void te_refresh_controls(HWND h) {
    if (!h) return;
    g_te_loading = true;
    CheckRadioButton(h, TE_LIGHT, TE_DARK, g_te_set == 0 ? TE_LIGHT : TE_DARK);
    const ThemeSet& ts = te_cur_const();
    for (int i = 0; i < TE_COLOR_N; i++) {
        const std::wstring hex = W8(ts.*(TE_COLORS[i].field));
        SetDlgItemTextW(h, TE_COLOR0 + i, hex.c_str());
        if (HWND c = GetDlgItem(h, TE_COLOR0 + i)) InvalidateRect(c, nullptr, TRUE);
    }
    for (int i = 0; i < TE_WIN_N; i++) {
        const std::string& v = ts.*(TE_WIN_COLORS[i].field);
        SetDlgItemTextW(h, TE_WIN0 + i, v.empty() ? T(369) : W8(v).c_str());
        if (HWND c = GetDlgItem(h, TE_WIN0 + i)) InvalidateRect(c, nullptr, TRUE);
    }
    const std::wstring face = ts.font.empty() ? std::wstring(theme_default_face()) : W8(ts.font);
    SetDlgItemTextW(h, TE_FONT_LABEL, (face + L"  " + std::to_wstring(ts.font_scale) + L"%").c_str());
    SetDlgItemInt(h, TE_RADIUS, UINT(ts.radius), FALSE);
    SetDlgItemInt(h, TE_SPACING, UINT(ts.row_spacing), FALSE);
    SetDlgItemInt(h, TE_SCALE, UINT(ts.font_scale), FALSE);
    SetDlgItemInt(h, TE_OPACITY, UINT(ts.opacity), FALSE);
    g_te_loading = false;
    if (g_te_preview) InvalidateRect(g_te_preview, nullptr, FALSE);
}

void te_apply_numeric(HWND h) {
    if (g_te_loading || !h) return;
    ThemeSet& ts = te_cur();
    auto read = [&](int id, int lo, int hi, int& out) {
        HWND e = GetDlgItem(h, id);
        if (!e) return;
        wchar_t buf[32] = L"";
        GetWindowTextW(e, buf, 32);
        wchar_t* end = nullptr;
        const long v = wcstol(buf, &end, 10);
        if (end == buf) return;   // 空・数字でない途中は前の値のまま
        out = std::clamp(int(v), lo, hi);
    };
    read(TE_RADIUS, 0, 32, ts.radius);
    read(TE_SPACING, 0, 24, ts.row_spacing);
    read(TE_SCALE, 50, 200, ts.font_scale);
    read(TE_OPACITY, 20, 100, ts.opacity);
    const std::wstring face = ts.font.empty() ? std::wstring(theme_default_face()) : W8(ts.font);
    SetDlgItemTextW(h, TE_FONT_LABEL, (face + L"  " + std::to_wstring(ts.font_scale) + L"%").c_str());
    if (g_te_preview) InvalidateRect(g_te_preview, nullptr, FALSE);
}

void te_choose_color(HWND h, int idx) {
    if (idx < 0 || idx >= TE_COLOR_N) return;
    ThemeSet& ts = te_cur();
    std::string& field = ts.*(TE_COLORS[size_t(idx)].field);
    int r = 0, g = 0, b = 0;
    theme_parse_color(field, r, g, b);
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc = {sizeof cc};
    cc.hwndOwner = h;
    cc.rgbResult = RGB(r, g, b);
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (!ChooseColorW(&cc)) return;
    const std::string before = field;
    const std::string next = theme_color_hex(GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
    field = next;
    if (next != before) {   // あ/A の表示と副ボタンの地は、窓の地・枠・字と同じに追従させる
        if (&field == &ts.bg) {
            ts.tip_bg = next;
            ts.card = next;
        } else if (&field == &ts.border) {
            ts.tip_border = next;
        } else if (&field == &ts.text) {
            ts.tip_text = next;
        }
    }
    SetDlgItemTextW(h, TE_COLOR0 + idx, W8(field).c_str());
    if (HWND c = GetDlgItem(h, TE_COLOR0 + idx)) InvalidateRect(c, nullptr, TRUE);
    if (g_te_preview) InvalidateRect(g_te_preview, nullptr, FALSE);
}

void te_choose_win_color(HWND h, int idx) {   // 設定の画面の色。空 (Windows に合わせる) のときは今の画面の色から始める
    if (idx < 0 || idx >= TE_WIN_N) return;
    std::string& field = te_cur().*(TE_WIN_COLORS[size_t(idx)].field);
    COLORREF init = idx == 0 ? DARK_BG : idx == 1 ? DARK_CTRL_BG : idx == 2 ? DARK_TEXT : DARK_SEL_BG;
    if (!g_dark) init = idx == 0 ? GetSysColor(COLOR_BTNFACE) : idx == 1 ? GetSysColor(COLOR_WINDOW) : idx == 2 ? GetSysColor(COLOR_WINDOWTEXT) : GetSysColor(COLOR_HIGHLIGHT);
    int r = 0, g = 0, b = 0;
    if (theme_parse_color(field, r, g, b)) init = RGB(r, g, b);
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc = {sizeof cc};
    cc.hwndOwner = h;
    cc.rgbResult = init;
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (!ChooseColorW(&cc)) return;
    field = theme_color_hex(GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
    te_refresh_controls(h);
}

void te_choose_font(HWND h) {
    ThemeSet& ts = te_cur();
    HDC sdc = GetDC(nullptr);
    const int sysdpi = sdc ? GetDeviceCaps(sdc, LOGPIXELSY) : 96;
    if (sdc) ReleaseDC(nullptr, sdc);
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfWeight = FW_NORMAL;
    const std::wstring face = ts.font.empty() ? std::wstring(theme_default_face()) : W8(ts.font);
    wcsncpy_s(lf.lfFaceName, face.c_str(), _TRUNCATE);
    lf.lfHeight = -std::max(1, MulDiv(MulDiv(16, std::clamp(ts.font_scale, 50, 200), 100), sysdpi, 96));
    CHOOSEFONTW cf = {sizeof cf};
    cf.hwndOwner = h;
    cf.lpLogFont = &lf;
    cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOSTYLESEL | CF_NOSCRIPTSEL | CF_NOVERTFONTS;
    if (!ChooseFontW(&cf)) return;
    if (lf.lfFaceName[0]) ts.font = to_utf8(U(std::wstring(lf.lfFaceName)));
    const int hpx = std::abs(lf.lfHeight);
    if (hpx > 0 && sysdpi > 0) {
        const int px96 = MulDiv(hpx, 96, sysdpi);
        ts.font_scale = std::clamp(int(std::lround(px96 * 100.0 / 16.0)), 50, 200);
    }
    te_refresh_controls(h);
}

void te_layout(HWND h) {
    if (!h || !IsWindow(h)) return;
    RECT c = {};
    GetClientRect(h, &c);
    const int cw = c.right - c.left, ch = c.bottom - c.top;
    const UINT dpi = GetDpiForWindow(h);
    auto D = [&](int v) { return MulDiv(v, int(dpi), 96); };
    auto place = [&](int id, int x, int y, int w, int hh) {
        if (HWND ctl = GetDlgItem(h, id)) SetWindowPos(ctl, nullptr, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    };
    const int by = ch - D(38);
    place(TE_RESET, D(16), by, D(120), D(25));
    place(TE_EXPORT, D(146), by, D(90), D(25));
    place(TE_IMPORT, D(246), by, D(90), D(25));
    place(TE_CLOSE, cw - D(106), by, D(90), D(25));
    place(TE_SAVE, cw - D(206), by, D(90), D(25));
    if (g_te_preview) {
        const int pw = std::max(D(160), cw - D(372));
        const int ph = std::max(D(120), ch - D(112));
        SetWindowPos(g_te_preview, nullptr, D(360), D(56), pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void te_build_controls(HWND h) {
    HWND keep = g_wnd;
    g_wnd = h;
    g_te_loading = true;
    const int top = 14;
    make(L"BUTTON", T(98), BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 16, top, 76, 22, TE_LIGHT);
    make(L"BUTTON", T(99), BS_AUTORADIOBUTTON | WS_TABSTOP, 98, top, 76, 22, TE_DARK);
    make(L"STATIC", T(344), 0, 360, top + 2, 100, 20, TE_PREVIEW_LABEL);
    for (int i = 0; i < TE_COLOR_N; i++) {
        const int ry = 46 + i * 27;
        make(L"STATIC", T(TE_COLORS[i].label), 0, 16, ry + 2, 140, 20, 0);
        make(L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP, 160, ry, 170, 24, TE_COLOR0 + i);
    }
    const int fy = 300;
    make(L"STATIC", T(337), 0, 16, fy + 2, 70, 20, 0);
    make(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS | SS_CENTERIMAGE, 90, fy + 1, 240, 22, TE_FONT_LABEL);
    make(L"BUTTON", T(338), BS_PUSHBUTTON | WS_TABSTOP, 16, fy + 24, 150, 25, TE_FONT);
    auto num = [&](int label_id, int x, int yy, int edit_id) {
        make(L"STATIC", T(label_id), 0, x, yy + 2, 96, 20, 0);
        make(L"EDIT", L"0", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, x + 100, yy, 50, 23, edit_id);
    };
    num(333, 16, fy + 58, TE_RADIUS);
    num(334, 186, fy + 58, TE_SPACING);
    num(335, 16, fy + 88, TE_SCALE);
    num(336, 186, fy + 88, TE_OPACITY);
    // 候補の窓の数 (12/27 ユーザー「デザイン編集にあるべき」)。テーマではなく settings.json の page_size に保存する
    make(L"STATIC", T(55), 0, 186, fy + 28, 100, 20, 0);
    {
        HWND pc = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 286, fy + 24, 44, 200, TE_PAGE);
        for (const wchar_t* n : {L"5", L"6", L"7", L"8", L"9"}) SendMessageW(pc, CB_ADDSTRING, 0, LPARAM(n));
        SendMessageW(pc, CB_SETCURSEL, WPARAM(std::clamp(g_s.page_size, 5, 9) - 5), 0);
    }
    const int wy = 426;   // 設定の画面の色
    make(L"STATIC", T(364), 0, 16, wy + 2, 140, 20, 0);
    // 4 色を空 (Windowsに合わせる) に戻すボタン。色のボタンと見分けが付くよう、短い文で右に寄せる (12/25「一番上だけボタンなのが分かりにくい」)
    make(L"BUTTON", T(371), BS_PUSHBUTTON | WS_TABSTOP, 210, wy - 2, 120, 24, TE_WIN_RESET);
    for (int i = 0; i < TE_WIN_N; i++) {
        const int ry = wy + 24 + i * 27;
        make(L"STATIC", T(TE_WIN_COLORS[i].label), 0, 16, ry + 2, 140, 20, 0);
        make(L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP, 160, ry, 170, 24, TE_WIN0 + i);
    }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = te_preview_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"ShuntiImeThemePreview";
        RegisterClassExW(&wc);
        reg = true;
    }
    g_te_preview = CreateWindowExW(WS_EX_CLIENTEDGE, L"ShuntiImeThemePreview", L"", WS_CHILD | WS_VISIBLE, S(360), S(56), S(388), S(388), h,
                                   reinterpret_cast<HMENU>(INT_PTR(TE_PREVIEW)), GetModuleHandleW(nullptr), nullptr);
    make(L"BUTTON", T(339), BS_PUSHBUTTON | WS_TABSTOP, 16, 572, 120, 25, TE_RESET);
    make(L"BUTTON", T(341), BS_PUSHBUTTON | WS_TABSTOP, 146, 572, 90, 25, TE_EXPORT);
    make(L"BUTTON", T(342), BS_PUSHBUTTON | WS_TABSTOP, 246, 572, 90, 25, TE_IMPORT);
    make(L"BUTTON", T(340), BS_DEFPUSHBUTTON | WS_TABSTOP, 554, 572, 90, 25, TE_SAVE);
    make(L"BUTTON", T(71), BS_PUSHBUTTON | WS_TABSTOP, 654, 572, 90, 25, TE_CLOSE);
    g_wnd = keep;
    g_te_loading = false;
    te_refresh_controls(h);
    te_layout(h);
}

void te_rebuild_for_dpi(HWND h, UINT dpi) {
    g_te_loading = true;
    destroy_children(h);
    g_te_preview = nullptr;
    g_te_loading = false;
    use_dpi(dpi);
    te_build_controls(h);
    apply_window_theme(h);
}

void te_save(HWND h) {
    te_apply_numeric(h);
    te_refresh_controls(h);
    keep_private();
    g_s.theme_custom = g_te_theme;
    g_s.theme = "custom";
    g_s.page_size = 5 + std::max(0, int(SendDlgItemMessageW(h, TE_PAGE, CB_GETCURSEL, 0, 0)));
    if (!save_settings(g_dir / L"settings.json", g_s)) {
        MessageBoxW(h, T(12), L"shunti IME", MB_ICONWARNING);
        return;
    }
    if (g_adv && IsWindow(g_adv)) SendDlgItemMessageW(g_adv, ADV_THEME, CB_SETCURSEL, 3, 0);
    // 設定の画面の色をすぐ変える (開いている自分の窓を全部塗り直す)
    refresh_window_colors();
    EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL { apply_window_theme(w); return TRUE; }, 0);
}

void te_export(HWND h) {
    te_apply_numeric(h);
    wchar_t path[MAX_PATH] = L"shunti_theme.json";
    std::wstring flt = std::wstring(T(345)) + L"\0*.json\0";
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = h;
    of.lpstrFilter = flt.c_str();
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = L"json";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&of)) return;
    const std::string j = theme_custom_json(g_te_theme);
    std::ofstream o(path, std::ios::binary);
    o.write(j.data(), std::streamsize(j.size()));
    o.close();
    if (!o) {
        MessageBoxW(h, T(36), T(323), MB_ICONWARNING);
        return;
    }
    MessageBoxW(h, T(346), T(323), MB_ICONINFORMATION);
}

void te_import(HWND h) {
    wchar_t path[MAX_PATH] = L"";
    std::wstring flt = std::wstring(T(345)) + L"\0*.json\0";
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = h;
    of.lpstrFilter = flt.c_str();
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return;
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        MessageBoxW(h, T(14), T(323), MB_ICONWARNING);
        return;
    }
    const std::string b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    ThemeCustom t;
    if (!parse_theme_custom(b, t)) {
        MessageBoxW(h, T(347), T(323), MB_ICONWARNING);
        return;
    }
    g_te_theme = t;
    te_refresh_controls(h);
    MessageBoxW(h, T(348), T(323), MB_ICONINFORMATION);
}

LRESULT CALLBACK te_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_GETMINMAXINFO) {
        UINT dpi = h ? GetDpiForWindow(h) : 0;
        if (!dpi) dpi = g_dpi ? g_dpi : 96;
        RECT r = {0, 0, scaled(TE_CONTENT_W, dpi), scaled(TE_CONTENT_H, dpi)};
        AdjustWindowRectExForDpi(&r, TE_STYLE, FALSE, 0, dpi);
        MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(l);
        mmi->ptMinTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    if (m == WM_SIZE) {
        if (g_te == h) te_layout(h);
        return 0;
    }
    if (m == WM_DPICHANGED) {
        if (g_te != h) return DefWindowProcW(h, m, w, l);
        const UINT dpi = HIWORD(w);
        const RECT* sug = reinterpret_cast<const RECT*>(l);
        SetWindowPos(h, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (dpi != g_dpi) te_rebuild_for_dpi(h, dpi);
        else te_layout(h);
        return 0;
    }
    if (m == WM_DRAWITEM) {
        auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(l);
        const bool win = di && di->CtlID >= TE_WIN0 && di->CtlID < UINT(TE_WIN0 + TE_WIN_N);
        if (di && ((di->CtlID >= TE_COLOR0 && di->CtlID < TE_COLOR0 + TE_COLOR_N) || win)) {
            const std::string& hex = win ? te_cur_const().*(TE_WIN_COLORS[size_t(di->CtlID - TE_WIN0)].field)
                                         : te_cur_const().*(TE_COLORS[size_t(di->CtlID - TE_COLOR0)].field);
            int r = 0, g = 0, b = 0;
            // 値は settings と同じ #RRGGBB にそろえてある。設定の画面の色が空なら「Windows に合わせる」
            // 空 (Windowsに合わせる) は、いまの設定の画面の入力欄の色で描く (灰色だと押せないように見えた・ダークなのに白かった)
            if (hex.empty()) { const COLORREF f = g_dark ? DARK_CTRL_BG : GetSysColor(COLOR_WINDOW); r = GetRValue(f); g = GetGValue(f); b = GetBValue(f); }
            else theme_parse_color(hex, r, g, b);
            RECT rc = di->rcItem;
            HBRUSH br = CreateSolidBrush(RGB(r, g, b));
            FillRect(di->hDC, &rc, br);
            DeleteObject(br);
            SetBkMode(di->hDC, TRANSPARENT);
            const int lum = (r * 299 + g * 587 + b * 114) / 1000;
            SetTextColor(di->hDC, lum > 150 ? RGB(0x1C, 0x1C, 0x1E) : RGB(0xFF, 0xFF, 0xFF));
            HGDIOBJ oldf = SelectObject(di->hDC, g_font);
            const std::wstring sw = hex.empty() ? std::wstring(T(369)) : W8(hex);
            RECT tr = rc;
            DrawTextW(di->hDC, sw.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
            SelectObject(di->hDC, oldf);
            HPEN pen = CreatePen(PS_SOLID, 1, (di->itemState & ODS_FOCUS) ? RGB(0, 120, 215) : RGB(0x80, 0x80, 0x80));
            HGDIOBJ op = SelectObject(di->hDC, pen);
            HGDIOBJ ob = SelectObject(di->hDC, GetStockObject(NULL_BRUSH));
            Rectangle(di->hDC, rc.left, rc.top, rc.right, rc.bottom);
            SelectObject(di->hDC, ob);
            SelectObject(di->hDC, op);
            DeleteObject(pen);
            if (di->itemState & ODS_FOCUS) {
                RECT fr = rc;
                InflateRect(&fr, -2, -2);
                DrawFocusRect(di->hDC, &fr);
            }
            return TRUE;
        }
    }
    if (m == WM_COMMAND) {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id >= TE_COLOR0 && id < TE_COLOR0 + TE_COLOR_N && code == BN_CLICKED) te_choose_color(h, id - TE_COLOR0);
        else if (id >= TE_WIN0 && id < TE_WIN0 + TE_WIN_N && code == BN_CLICKED) te_choose_win_color(h, id - TE_WIN0);
        else if (id == TE_WIN_RESET && code == BN_CLICKED) {
            ThemeSet& ts = te_cur();
            for (int i = 0; i < TE_WIN_N; i++) (ts.*(TE_WIN_COLORS[i].field)).clear();
            te_refresh_controls(h);
        }
        else if ((id == TE_LIGHT || id == TE_DARK) && code == BN_CLICKED) {
            g_te_set = id == TE_DARK ? 1 : 0;
            te_refresh_controls(h);
        }
        else if (id == TE_FONT && code == BN_CLICKED) te_choose_font(h);
        else if ((id == TE_RADIUS || id == TE_SPACING || id == TE_SCALE || id == TE_OPACITY) && code == EN_CHANGE) te_apply_numeric(h);
        else if (id == TE_RESET && code == BN_CLICKED) {
            if (g_te_set == 1) g_te_theme.dark = theme_default_dark();
            else g_te_theme.light = theme_default_light();
            te_refresh_controls(h);
        }
        else if (id == TE_SAVE && code == BN_CLICKED) te_save(h);
        else if ((id == TE_CLOSE && code == BN_CLICKED) || id == IDCANCEL) DestroyWindow(h);
        else if (id == TE_EXPORT && code == BN_CLICKED) te_export(h);
        else if (id == TE_IMPORT && code == BN_CLICKED) te_import(h);
        return 0;
    }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) {
        if (g_te == h) {
            g_te = nullptr;
            g_te_preview = nullptr;
            if (g_te_owner && IsWindow(g_te_owner)) {
                EnableWindow(g_te_owner, TRUE);
                SetForegroundWindow(g_te_owner);
            }
            g_te_owner = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void open_theme_editor() {
    if (g_te) { SetForegroundWindow(g_te); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = te_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"ShuntiImeTheme";
        RegisterClassExW(&wc);
        reg = true;
    }
    // 開いた時は、いま実際に使っている見た目から始める。自分の見た目 (custom) を使っていない時は
    // 前に保存した値ではなく既定 (いつもの候補の窓と同じ色) を出す
    g_te_theme = g_s.theme == "custom" ? g_s.theme_custom : ThemeCustom{};
    g_te_set = (g_s.theme == "dark" || ((g_s.theme == "auto" || g_s.theme == "custom") && os_apps_dark())) ? 1 : 0;
    RECT r = {0, 0, S(TE_CONTENT_W), S(TE_CONTENT_H)};
    AdjustWindowRectExForDpi(&r, TE_STYLE, FALSE, 0, g_dpi);
    g_te_owner = g_adv ? g_adv : g_wnd;
    g_te = CreateWindowExW(WS_EX_CONTROLPARENT, L"ShuntiImeTheme", T(323), TE_STYLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                           g_te_owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_te) return;
    if (GetDpiForWindow(g_te) != g_dpi) use_dpi(GetDpiForWindow(g_te));
    te_build_controls(g_te);
    apply_window_theme(g_te);
    EnableWindow(g_te_owner, FALSE);
    ShowWindow(g_te, SW_SHOW);
    SetForegroundWindow(g_te);
}

void open_advanced() {
    if (g_adv) { SetForegroundWindow(g_adv); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = adv_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"ShuntiImeAdvanced";
        RegisterClassExW(&wc);
        reg = true;
    }
    g_adv_content_h = ADV_RIGHT_BOTTOM + 45;
    RECT r = {0, 0, S(960), S(g_adv_content_h)};
    AdjustWindowRectExForDpi(&r, ADV_STYLE, FALSE, 0, g_dpi);
    g_adv = CreateWindowExW(0, L"ShuntiImeAdvanced", T(48), ADV_STYLE,
                            CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_adv) return;   // 窓を作れなかった: 設定の窓を使えないままにしない
    if (GetDpiForWindow(g_adv) != g_dpi) use_dpi(GetDpiForWindow(g_adv));
    g_adv_scroll = {};
    g_adv_scroll.hwnd = g_adv;
    HWND keep = g_wnd;
    g_wnd = g_adv;
    create_advanced_controls();
    g_wnd = keep;
    apply_window_theme(g_adv);
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_adv, SW_SHOW);
}

void rebuild_advanced_for_dpi(UINT dpi) {
    destroy_children(g_adv);
    use_dpi(dpi);
    g_lgroup = g_lthumb_label = g_lother = g_alist = g_agroup = g_rlist = nullptr;
    g_adv_scroll = {};
    g_adv_scroll.hwnd = g_adv;
    HWND keep = g_wnd;
    g_wnd = g_adv;
    create_advanced_controls();
    g_wnd = keep;
    apply_window_theme(g_adv);
}

// 「学習をリセット」は無くした (2026-11-06 ユーザー)。全部消すのは、期間の「全期間」で「左の期間の学習を消去」

// AI学習のチェック 1 つ (2026-11-06 ユーザー: 同意と「使う」を 1 つに)。AI学習は確定した文の記録から育てるので、
// 入れるときに記録の同意を聞き、記録 (learn_log) と AI学習 (ai_learn) を一緒に入れる。
// 切るときは、保存した文と AI学習で育てた中身を消すかを聞く
void toggle_ai_learn() {
    const bool on = checked(ID_AILEARN);
    if (on) {
        if (!g_s.learn_log && MessageBoxW(g_wnd, T(180), T(178), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
            check(ID_AILEARN, false);
            return;
        }
        g_s.learn_log = true;
    } else {
        const int r = MessageBoxW(g_wnd, T(181), T(179), MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
        if (r == IDCANCEL) {
            check(ID_AILEARN, true);
            return;
        }
        if (r == IDYES) {
            recent_drop(g_dir, "C");
            forget_ai_learn(g_dir);   // どのモデルの分も
        }
        g_s.learn_log = false;
    }
    // 確認の窓を閉じると設定の窓がもう一度前に出て、そのとき設定を読み直してチェックを描き直す (WM_ACTIVATE)。
    // 押したチェックが元に戻り、もう一度押さないと切り替わらなかった (ユーザー 2026-11-06) ので、選んだ値に入れ直してから保存する
    check(ID_AILEARN, on);
    save();   // ai_learn はチェックから読む
}

// 選んだ期間の始まり (秒)。全期間なら 0。選べなければ -1
long long span_since() {
    static const long long SPANS[] = {600, 3600, 6 * 3600, 24 * 3600, 7 * 24 * 3600, 30 * 24 * 3600};
    const int i = selected(ID_RECENT_SPAN);
    const int n = int(sizeof(SPANS) / sizeof(SPANS[0]));
    if (i == n) return 0;   // 全期間
    if (i < 0 || i > n) return -1;
    const long long now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return now - SPANS[i];
}

// 選んだ期間の学習を消す (覚えた変換を元に戻し、保存した文も消す)。全期間なら学習を全部消す。
// どちらも AI学習で育てた重みは残す (消すのは AI学習を外すときだけ。ユーザー 2026-11-06)
void forget_recent_learning() {
    const long long since = span_since();
    if (since < 0) return;
    if (since == 0) {
        if (MessageBoxW(g_wnd, T(92), T(174), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return;
        forget_all(g_dir);
        MessageBoxW(g_wnd, T(94), L"shunti IME", MB_ICONINFORMATION);
        return;
    }
    if (MessageBoxW(g_wnd, T(175), T(174), MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    const int n = forget_recent(g_dir, since);
    const std::wstring msg = n > 0 ? std::to_wstring(n) + T(176) : std::wstring(T(177));
    MessageBoxW(g_wnd, msg.c_str(), L"shunti IME", MB_ICONINFORMATION);
}

// 選んだ期間の AI用データ (AI学習のために保存した確定した文) だけを消す。覚えた変換と AI学習の重みはそのまま
void cut_recent_log() {
    const long long since = span_since();
    if (since < 0) return;
    if (MessageBoxW(g_wnd, T(219), T(218), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return;
    const int n = recent_cut(g_dir, since);
    const std::wstring msg = n > 0 ? std::to_wstring(n) + T(220) : std::wstring(T(221));
    MessageBoxW(g_wnd, msg.c_str(), L"shunti IME", MB_ICONINFORMATION);
}

void show_settings();

// ---------------- 設定・辞書・学習の書き出しと読み込み (core/backup.h、12/29 #105 の案) ----------------
// 窓口は「書き出す…」「読み込む…」の 1 組。書き出すときに入れる分類をチェックで選ぶ (設定だけなら人に渡せる)
enum { ID_EXPORT = 1900, ID_IMPORT, BK_PART0 = 1910, BK_SAVE = 1920 };
HWND g_bk = nullptr;
const unsigned BK_PARTS[] = {BACKUP_SETTINGS, BACKUP_DICT, BACKUP_LEARN, BACKUP_AI, BACKUP_APPS};
const int BK_LABEL[] = {401, 402, 403, 404, 405};

void bk_save() {
    unsigned parts = 0;
    for (int i = 0; i < 5; i++) if (IsDlgButtonChecked(g_bk, BK_PART0 + i) == BST_CHECKED) parts |= BK_PARTS[i];
    if (!parts) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t path[MAX_PATH];
    swprintf_s(path, parts == BACKUP_SETTINGS ? L"shunti-IME-settings-%04d%02d%02d" : L"shunti-IME-%04d%02d%02d", t.wYear, t.wMonth, t.wDay);
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = g_bk;
    of.lpstrFilter = L"JSON (*.json)\0*.json\0";
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = L"json";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&of)) return;
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    const std::string b = make_backup(g_dir, parts);
    const bool ok = !b.empty() && write_file_atomic(path, b);
    SetCursor(old);
    MessageBoxW(g_bk, T(ok ? 407 : 408), T(417), ok ? MB_ICONINFORMATION : MB_ICONWARNING);
    if (ok) DestroyWindow(g_bk);
}

LRESULT CALLBACK bk_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_COMMAND) {
        const int id = LOWORD(w);
        if (id == IDCANCEL) DestroyWindow(h);
        else if (id == BK_SAVE) bk_save();
        else if (id >= BK_PART0 && id < BK_PART0 + 5) {
            bool any = false;
            for (int i = 0; i < 5; i++) any |= IsDlgButtonChecked(h, BK_PART0 + i) == BST_CHECKED;
            EnableWindow(GetDlgItem(h, BK_SAVE), any);
        }
        return 0;
    }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { EnableWindow(g_wnd, TRUE); SetForegroundWindow(g_wnd); g_bk = nullptr; return 0; }
    return DefWindowProcW(h, m, w, l);
}

void open_export() {
    if (g_bk) { SetForegroundWindow(g_bk); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = bk_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"ShuntiImeExport";
        RegisterClassExW(&wc);
        reg = true;
    }
    RECT r = {0, 0, S(400), S(250)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, g_dpi);
    g_bk = CreateWindowExW(0, L"ShuntiImeExport", T(417), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_bk) return;
    HWND keep = g_wnd;
    g_wnd = g_bk;
    make(L"STATIC", T(400), 0, 10, 10, 380, 36, 0);
    for (int i = 0; i < 5; i++) {
        make(L"BUTTON", T(BK_LABEL[i]), BS_AUTOCHECKBOX | WS_TABSTOP, 20, 52 + i * 28, 370, 22, BK_PART0 + i);
        if (BK_PARTS[i] != BACKUP_APPS) CheckDlgButton(g_bk, BK_PART0 + i, BST_CHECKED);
    }
    make(L"BUTTON", T(406), BS_DEFPUSHBUTTON | WS_TABSTOP, 270, 210, 120, 28, BK_SAVE);
    g_wnd = keep;
    apply_window_theme(g_bk);
    EnableWindow(g_wnd, FALSE);
    ShowWindow(g_bk, SW_SHOW);
}

void do_import() {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = g_wnd;
    of.lpstrFilter = L"JSON (*.json)\0*.json\0";
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return;
    std::string b;
    if (!read_file(path, b)) { MessageBoxW(g_wnd, T(410), T(409), MB_ICONWARNING); return; }
    // 何が置き換わるかを先に見せる (中身はまだ確かめていない。確かめるのは restore_backup)
    std::wstring what;
    for (int i = 0; i < 5; i++)
        if (b.find(std::string("\"") + backup_part_name(BK_PARTS[i]) + "\"") != std::string::npos) what += std::wstring(L"・") + T(BK_LABEL[i]) + L"\n";
    if (what.empty()) { MessageBoxW(g_wnd, T(410), T(409), MB_ICONWARNING); return; }
    if (MessageBoxW(g_wnd, (std::wstring(T(411)) + L"\n\n" + what + L"\n" + T(412)).c_str(), T(409), MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) return;
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    const RestoreError e = restore_backup(g_dir, b);
    SetCursor(old);
    load_settings(g_dir / L"settings.json", g_s);
    if (refresh_window_colors()) apply_window_theme(g_wnd);
    show_settings();
    if (e == RestoreError::None)
        MessageBoxW(g_wnd, (std::wstring(T(413)) + L"\n" + (g_dir / BACKUP_BEFORE).wstring()).c_str(), T(409), MB_ICONINFORMATION);
    else
        MessageBoxW(g_wnd, T(e == RestoreError::WriteFailed ? 414 : 410), T(409), MB_ICONWARNING);
}

void build() {
    int y = 8;
    group(T(32), y, 89);
    make(L"STATIC", T(101), 0, 24, y + 27, 170, 20, 0);
    combo(200, y + 23, 250, ID_MODEL, {T(102), T(103), T(189), T(231), T(232)});
    make(L"STATIC", T(280), 0, 24, y + 56, 170, 20, 0);
    combo(200, y + 52, 250, ID_DICT, {T(281), T(282)});   // 辞書 (2026-11-19。クリーン (PureXS2) のモデルはいつもクリーン辞書)
    y += 97;

    group(T(50), y, 512);
    make(L"STATIC", T(104), 0, 24, y + 27, 170, 20, 0);
    combo(200, y + 23, 120, ID_PUNCT, {T(105), T(106), T(107), T(108)});
    make(L"STATIC", T(112), 0, 24, y + 56, 170, 20, 0);
    combo(200, y + 52, 120, ID_LIVEDISPLAY, {T(191), T(192), T(193)});
    make(L"BUTTON", T(109), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 79, 430, 22, ID_SPACE);
    make(L"BUTTON", T(110), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 104, 430, 22, ID_DIGITS);
    make(L"BUTTON", T(111), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 129, 430, 22, ID_LIVE);
    make(L"BUTTON", T(113), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 154, 430, 22, ID_LIVECOMMIT);
    make(L"BUTTON", T(159), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 179, 430, 22, ID_CANDTREE);
    make(L"BUTTON", T(160), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 204, 430, 22, ID_SPACELIT);
    make(L"BUTTON", T(161), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 229, 430, 22, ID_LATIN);
    make(L"BUTTON", T(163), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 254, 430, 22, ID_CAPS);
    make(L"BUTTON", T(165), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 279, 430, 22, ID_TYPO);
    make(L"BUTTON", T(194), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 304, 430, 22, ID_PUNCTCOMMIT);
    make(L"BUTTON", T(216), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 329, 280, 22, ID_CLIPHIST);
    make(L"BUTTON", T(373), BS_PUSHBUTTON | WS_TABSTOP, 310, y + 327, 140, 25, ID_CLIPRULES);   // クリップボードの書き換え (12/26)
    make(L"BUTTON", T(284), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 354, 430, 22, ID_REPHRASE);
    make(L"BUTTON", T(285), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 379, 430, 22, ID_PROOF);
    make(L"BUTTON", T(399), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 404, 200, 22, ID_VOICEON);   // 音声入力を使う (12/28)
    make(L"BUTTON", T(303), BS_AUTOCHECKBOX | WS_TABSTOP, 230, y + 404, 224, 22, ID_VOICEAUTO);   // 声の入力: 無音で自動確定 (12/09)
    make(L"STATIC", T(361), 0, 24, y + 432, 170, 20, 0);
    combo(200, y + 428, 250, ID_VOICEHOLD, {T(362), T(363)});
    make(L"BUTTON", T(305), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 456, 280, 22, ID_VOICELEARN);   // 声の入力の学習 (β、12/09)
    make(L"BUTTON", T(306), BS_PUSHBUTTON | WS_TABSTOP, 310, y + 454, 140, 25, ID_VOICERESET);
    make(L"BUTTON", T(308), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 483, 430, 22, ID_MODETIP);   // かな・英数の切り替えの表示 (12/10)
    y += 520;

    // ユーザー辞書は「辞書の管理」の窓にまとめた (登録・ファイルから登録・パック。2026-11-18 ユーザー)
    group(T(13), y, 60);
    make(L"BUTTON", T(252), BS_PUSHBUTTON | WS_TABSTOP, 24, y + 22, 190, 25, ID_DICTMGR);
    make(L"BUTTON", T(292), BS_PUSHBUTTON | WS_TABSTOP, 224, y + 22, 190, 25, ID_SUPPRESSED);   // 削除した候補 (12/09)
    y += 68;

    // 学習: AI学習と読みの推し量りのチェック、消去 (期間を選んで消す・全部消す) をひとまとめに (2026-11-06 ユーザー)
    group(T(187), y, 140);
    make(L"BUTTON", T(195), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 22, 430, 22, ID_AILEARN);
    make(L"BUTTON", T(320), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 47, 430, 22, ID_LEARNUNK);   // 未知語を覚える (既定はオン)
    make(L"BUTTON", T(312), BS_AUTOCHECKBOX | WS_TABSTOP, 24, y + 72, 430, 22, ID_INFERREAD);   // 読みを推し量って覚える (既定はオン)
    combo(24, y + 105, 90, ID_RECENT_SPAN, {T(168), T(169), T(170), T(171), T(172), T(173), T(217)});
    select(ID_RECENT_SPAN, 1);
    make(L"BUTTON", T(174), BS_PUSHBUTTON | WS_TABSTOP, 120, y + 104, 165, 25, ID_RECENT_FORGET);
    make(L"BUTTON", T(218), BS_PUSHBUTTON | WS_TABSTOP, 291, y + 104, 165, 25, ID_LOG_CUT);
    y += 148;
    make(L"BUTTON", T(124), BS_PUSHBUTTON | WS_TABSTOP, 10, y, 120, 25, ID_ADVANCED);
    make(L"BUTTON", T(125), BS_PUSHBUTTON | WS_TABSTOP, 138, y, 120, 25, ID_UPDATE);
    y += 35;
    make(L"BUTTON", T(415), BS_PUSHBUTTON | WS_TABSTOP, 10, y, 140, 25, ID_EXPORT);   // 設定を書き出す… (12/29)
    make(L"BUTTON", T(416), BS_PUSHBUTTON | WS_TABSTOP, 158, y, 140, 25, ID_IMPORT);   // 設定を読み込む…
    y += 35;

    std::wstring about = std::wstring(L"shunti IME ") + VERSION;
#ifdef SHUNTI_INPUT_LOG
    about += T(126);
#endif
    make(L"STATIC", about.c_str(), 0, 14, y + 6, 200, 36, 0);
    make(L"BUTTON", T(127), BS_PUSHBUTTON | WS_TABSTOP, 222, y, 80, 25, ID_LICENSE);
    make(L"BUTTON", L"GitHub", BS_PUSHBUTTON | WS_TABSTOP, 308, y, 76, 25, ID_GITHUB);
    g_main_last_y = y;
    g_main_last_h = 25;
    make(L"BUTTON", T(71), BS_DEFPUSHBUTTON | WS_TABSTOP, 390, y, 80, 25, IDCANCEL);

    show_settings();
}

// g_s を画面のチェックと選択に出す
void show_settings() {
    g_loading = true;
    select(ID_PUNCT, g_s.punct);
    {
        const auto it = std::find(g_models.begin(), g_models.end(), g_s.model);
        select(ID_MODEL, it == g_models.end() ? 1 : int(it - g_models.begin()));
    }
    select(ID_DICT, g_s.dict == "clean" || g_s.model == "pure" ? 1 : 0);
    EnableWindow(GetDlgItem(g_wnd, ID_DICT), g_s.model != "pure");   // PureXS2 はクリーン辞書と組
    check(ID_SPACE, g_s.space_fullwidth);
    check(ID_DIGITS, g_s.digits_fullwidth);
    check(ID_LIVE, g_s.live);
    select(ID_LIVEDISPLAY, !g_s.live_display ? 0 : g_s.live_wait ? 1 : 2);
    check(ID_CANDTREE, g_s.cand_tree);
    check(ID_REPHRASE, g_s.rephrase);
    check(ID_PROOF, g_s.proofread);
    check(ID_SPACELIT, g_s.space_literal);
    check(ID_LATIN, g_s.latin_auto);
    check(ID_CAPS, g_s.caps_alpha);
    check(ID_TYPO, g_s.typo_fix);
    check(ID_PUNCTCOMMIT, g_s.punct_commit);
    check(ID_CLIPHIST, g_s.clip_history);
    check(ID_VOICEON, g_s.voice_enabled);
    check(ID_VOICEAUTO, g_s.voice_auto_commit);
    select(ID_VOICEHOLD, g_s.voice_hold_mode == "toggle" ? 1 : 0);
    check(ID_MODETIP, g_s.mode_tip);
    check(ID_LEARNUNK, g_s.learn_unknown_words);
    check(ID_INFERREAD, g_s.infer_readings);
    EnableWindow(GetDlgItem(g_wnd, ID_INFERREAD), g_s.learn_unknown_words);
    check(ID_VOICELEARN, g_s.voice_learn);
    check(ID_AILEARN, g_s.ai_learn && g_s.learn_log);
    check(ID_LIVECOMMIT, g_s.live_commit);
    g_loading = false;
}

void fit_main_window() {
    fit_scroll_window(g_wnd, g_main_scroll, scaled(MAIN_CONTENT_W, g_dpi), main_content_h(g_dpi), MAIN_STYLE);
}

void rebuild_main_for_dpi(UINT dpi) {
    destroy_children(g_wnd);
    use_dpi(dpi);
    g_main_scroll = {};
    build();
    fit_main_window();
    apply_window_theme(g_wnd);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT dark = 0;
    if (dark_proc_message(h, m, w, l, dark)) return dark;
    if (m == WM_VSCROLL) { scroll_vscroll(h, g_main_scroll, w); return 0; }
    if (m == WM_MOUSEWHEEL) { scroll_wheel(h, g_main_scroll, w); return 0; }
    switch (m) {
        case WM_GETMINMAXINFO:
            apply_min_size(h, reinterpret_cast<MINMAXINFO*>(l), MAIN_CONTENT_W, MAIN_STYLE);
            return 0;
        case WM_SIZE:
            refresh_scroll(h, g_main_scroll);
            return 0;
        case WM_DPICHANGED: {
            if (g_wnd != h) return DefWindowProcW(h, m, w, l);
            const UINT dpi = HIWORD(w);
            const RECT* sug = reinterpret_cast<const RECT*>(l);
            SetWindowPos(h, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (dpi != g_dpi) rebuild_main_for_dpi(dpi);
            else fit_main_window();
            return 0;
        }
        case WM_APP + 8: {
            std::unique_ptr<shunti::update::Latest> latest(reinterpret_cast<shunti::update::Latest*>(l));
            show_update(*latest, false);
            return 0;
        }
        case WM_APP + 7:
        check_update(false);
        return 0;
    case WM_COMMAND: {
            int id = LOWORD(w), code = HIWORD(w);
            if ((id == ID_PUNCT || id == ID_MODEL || id == ID_DICT || id == ID_LIVEDISPLAY || id == ID_VOICEHOLD) && code == CBN_SELCHANGE) { save(); if (id == ID_MODEL) show_settings(); }
            else if (id == IDCANCEL) DestroyWindow(h);   // 「閉じる」と Esc
            else if (((id >= ID_SPACE && id <= ID_LIVECOMMIT) || id == ID_CANDTREE || id == ID_SPACELIT || id == ID_LATIN || id == ID_CAPS || id == ID_TYPO || id == ID_PUNCTCOMMIT || id == ID_CLIPHIST || id == ID_VOICEAUTO || id == ID_VOICEON || id == ID_MODETIP || id == ID_INFERREAD || id == ID_LEARNUNK || id == ID_VOICELEARN || id == ID_REPHRASE || id == ID_PROOF) && code == BN_CLICKED) {
                save();
                if (id == ID_LEARNUNK) EnableWindow(GetDlgItem(g_wnd, ID_INFERREAD), g_s.learn_unknown_words);
            }
            else if (id == ID_AILEARN && code == BN_CLICKED) toggle_ai_learn();
            else if (id == ID_DICTMGR) open_dict_manager();
            else if (id == ID_SUPPRESSED) open_suppressed();
            else if (id == ID_CLIPRULES) open_clip_rules();
            else if (id == ID_VOICERESET) {   // 声の学習を消す (声の窓は次の録音で読み直す)
                if (MessageBoxW(h, T(307), T(306), MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
                    std::error_code ec;
                    std::filesystem::remove(g_dir / L"voice_learn.tsv", ec);
                }
            }
            else if (id == ID_ADVANCED) open_advanced();
            else if (id == ID_UPDATE) check_update(true);
            else if (id == ID_EXPORT) open_export();
            else if (id == ID_IMPORT) do_import();
            else if (id == ID_RECENT_FORGET) forget_recent_learning();
            else if (id == ID_LOG_CUT) cut_recent_log();
            else if (id == ID_LICENSE) {
                wchar_t exe[MAX_PATH];
                GetModuleFileNameW(nullptr, exe, MAX_PATH);
                std::wstring lic = (fs::path(exe).parent_path() / L"LICENSE.txt").wstring();
                ShellExecuteW(h, L"open", L"notepad.exe", lic.c_str(), nullptr, SW_SHOWNORMAL);
            } else if (id == ID_GITHUB) {
                ShellExecuteW(h, L"open", L"https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next", nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }
        case WM_ACTIVATE:
            // 開いている間に IME 側 (内緒・モデルの切り替えのショートカット) や別の設定の画面が書いた分を読み直す。
            // 読み直さないと、次にチェックを押したとき古い値でまとめて書き戻していた (切り替えが効かない・戻る)
            if (LOWORD(w) != WA_INACTIVE) {
                load_settings(g_dir / L"settings.json", g_s);
                if (refresh_window_colors()) apply_window_theme(h);   // 色が変わっていたら塗り直す
                show_settings();
            }
            return DefWindowProcW(h, m, w, l);
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(h, m, w, l);
    }
}

}  // namespace

// 更新の後に 1 度だけ、確定した文を残してよいかを聞く (install.ps1 が --consent で呼ぶ。起動したときにも見る)
void ask_consent() {
    if (g_s.consent_asked) return;
    g_s.consent_asked = true;
    if (!g_s.learn_log)
        g_s.learn_log = MessageBoxW(nullptr, T(180), T(178), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES;
    if (g_s.learn_log) g_s.ai_learn = true;   // 同意 = AI学習を使う (チェック 1 つ)
    save_settings(g_dir / L"settings.json", g_s);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_dark = os_apps_dark();
    // ショートカットキー「単語を登録」: --register 読み 単語。登録の小さな窓だけを出す (設定の窓を開いたままでも使える)
    std::vector<std::wstring> args;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        args.assign(argv, argv + argc);
        LocalFree(argv);
    }
    const bool reg_word = args.size() >= 2 && args[1] == L"--register";
    // ショートカットキー「ユーザー辞書を開く」: --dict なら起動後にユーザー辞書の欄に移る
    const bool open_dict = cmd && wcsstr(cmd, L"--dict") != nullptr;
    // 2 つ目は開かずに、開いている窓を前に出す
    HANDLE once = reg_word ? nullptr : CreateMutexW(nullptr, TRUE, L"ShuntiImeSettings");
    if (!reg_word && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(L"ShuntiImeSettings", nullptr)) SetForegroundWindow(other);
        return 0;
    }
    INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_HOTKEY_CLASS};
    InitCommonControlsEx(&icc);

    PWSTR app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &app))) g_dir = fs::path(app) / L"shunti IME";
    CoTaskMemFree(app);
    std::error_code ec;
    fs::create_directories(g_dir, ec);
    load_settings(g_dir / L"settings.json", g_s);
    refresh_window_colors();
    if (reg_word) {
        UserDict words(g_dir / L"userdict.json");
        g_dict = &words;
        return run_register_word(args.size() > 2 ? args[2] : L"", args.size() > 3 ? args[3] : L"");
    }
    {   // 前の版が AI学習のために残した確定した文 (C 行) を、更新のあと 1 度だけ消す (AI学習がオフでも。IME 側と同じ印)
        std::error_code mc;
        if (!fs::exists(g_dir / L"commit_log_removed", mc)) {
            recent_drop(g_dir, "C");
            std::ofstream(g_dir / L"commit_log_removed").put('1');
        }
    }
    ask_consent();
    if (cmd && wcsstr(cmd, L"--consent")) return 0;
    UserDict dict(g_dir / L"userdict.json");
    g_dict = &dict;

    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);   // ダイアログの既定の色
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"ShuntiImeSettings";
    RegisterClassExW(&wc);

    g_dpi = GetDpiForSystem();
    RECT rc = {0, 0, S(480), S(816)};
    AdjustWindowRectExForDpi(&rc, MAIN_STYLE, FALSE, 0, g_dpi);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, T(129), MAIN_STYLE,
                            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    use_dpi(GetDpiForWindow(g_wnd));
    build();
    g_main_scroll = {};
    fit_main_window();
    apply_window_theme(g_wnd);
    ShowWindow(g_wnd, show);
    PostMessageW(g_wnd, WM_APP + 7, 0, 0);   // 開いた後に更新を確かめる (1 日 1 回まで)
    if (open_dict) open_dict_manager();   // ショートカット「ユーザー辞書を開く」: 辞書の管理の新規登録の読みの欄へ

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (g_te && IsDialogMessageW(g_te, &msg)) continue;   // 見た目の編集の窓の Tab・Enter
        if (g_dm && IsDialogMessageW(g_dm, &msg)) continue;   // 辞書の管理の窓の Tab・Enter
        if (!IsDialogMessageW(g_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CloseHandle(once);
    return 0;
}
