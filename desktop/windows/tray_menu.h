// タスクバーのアイコン (Zori-chan) の右クリックのメニューを出す位置。
// クリックした点はタスクバーの中なので、そこにメニューの端を合わせると、端の項目 (「設定」) がタスクバーに重なって選べない。
// タスクバーの外側の縁にそろえて出す
#pragma once
#include <windows.h>

#include <algorithm>

namespace shunti {
namespace win {

// 座標を画面の本当の画素で扱う間だけ、このスレッドの DPI の扱いを切り替える。
// IME は開いているアプリの中で動くので、そのままだとアプリごとに座標の数え方が違い、拡大した画面で位置がずれる
class RealPixels {
public:
    RealPixels() {
        old_ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!old_) old_ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);   // V2 が無い古い Windows 10
    }
    ~RealPixels() { if (old_) SetThreadDpiAwarenessContext(old_); }
    RealPixels(const RealPixels&) = delete;
    RealPixels& operator=(const RealPixels&) = delete;

private:
    DPI_AWARENESS_CONTEXT old_;
};

// p にタスクバー (2 枚目以降の画面のものも) があれば、その四角を bar に入れる
inline bool taskbar_at(POINT p, RECT* bar) {
    HWND w = WindowFromPoint(p);
    if (w) w = GetAncestor(w, GA_ROOT);
    wchar_t name[64] = {};
    if (!w || !GetClassNameW(w, name, 64)) return false;
    if (lstrcmpW(name, L"Shell_TrayWnd") && lstrcmpW(name, L"Shell_SecondaryTrayWnd")) return false;
    return GetWindowRect(w, bar) && bar->right > bar->left && bar->bottom > bar->top;
}

struct MenuSpot {
    POINT at;
    UINT align;   // TPM_～ALIGN
};

// p を押したときにメニューを出す点。bar = タスクバー (空なら、押した点の上に出す)、screen = その画面の全体
inline MenuSpot menu_spot(POINT p, const RECT& bar, const RECT& screen) {
    p.x = std::max(screen.left, std::min(p.x, screen.right - 1));
    p.y = std::max(screen.top, std::min(p.y, screen.bottom - 1));
    if (bar.right <= bar.left || bar.bottom <= bar.top) return {p, TPM_LEFTALIGN | TPM_BOTTOMALIGN};
    if (bar.right - bar.left >= bar.bottom - bar.top) {   // 下か上のタスクバー
        if (bar.top + bar.bottom >= screen.top + screen.bottom) return {{p.x, bar.top}, TPM_LEFTALIGN | TPM_BOTTOMALIGN};
        return {{p.x, bar.bottom}, TPM_LEFTALIGN | TPM_TOPALIGN};
    }
    if (bar.left + bar.right >= screen.left + screen.right) return {{bar.left, p.y}, TPM_RIGHTALIGN | TPM_BOTTOMALIGN};   // 右
    return {{bar.right, p.y}, TPM_LEFTALIGN | TPM_BOTTOMALIGN};   // 左
}

// メニューを出すための見えない窓 (この IME を動かしているスレッドのもの。TrackPopupMenu は同じスレッドの窓が要る)。
// RealPixels の間に作るので、この窓の座標も本当の画素になる
inline HWND menu_owner(HINSTANCE inst) {
    static thread_local HWND h = nullptr;
    if (!h || !IsWindow(h))
        h = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    return h;
}

// メニューを出して、選んだ項目の番号を返す (選ばなければ 0)。p = Windows が知らせてきた、押した点
inline int track_tray_menu(HMENU menu, POINT p, HINSTANCE inst) {
    const RealPixels real;
    RECT bar = {};
    if (!taskbar_at(p, &bar)) {
        // 知らせてきた点がタスクバーの外: マウスがタスクバーの上にあれば、そちらを信じる
        POINT mouse;
        if (GetCursorPos(&mouse) && taskbar_at(mouse, &bar)) p = mouse;
    }
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    const MenuSpot spot = menu_spot(p, bar, mi.rcMonitor);
    TPMPARAMS avoid = {sizeof(avoid), bar};
    const HWND owner = menu_owner(inst);
    // メニューの大きさは持ち主の窓のある画面の拡大率で決まるので、同じ画面へ移しておく
    SetWindowPos(owner, nullptr, spot.at.x, spot.at.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetForegroundWindow(owner);   // こうしないと、外をクリックしてもメニューが閉じない
    const bool upright = bar.bottom - bar.top > bar.right - bar.left;
    const int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | spot.align | (upright ? TPM_HORIZONTAL : TPM_VERTICAL),
                                     spot.at.x, spot.at.y, owner, bar.right > bar.left ? &avoid : nullptr);
    PostMessageW(owner, WM_NULL, 0, 0);
    return cmd;
}

}  // namespace win
}  // namespace shunti
