// 声の入力の長押し (12/25): 常駐のプロセス (shunti_host.exe) がキーボード全体を見て長押しを数え、
// 今フォーカスのあるアプリの IME (shunti_ime.dll) の受け取り窓に知らせる。IME の中で数えるだけでは、
// Ctrl だけを押した通知が来ないアプリ (Claude のデスクトップアプリなど) で長押しが反応しなかった。
// IME はフォーカスを受けたとき・キーを受けたときに、自分の受け取り窓をこの共有メモリに書く。
#pragma once
#include <windows.h>

#include <cstdint>

namespace shunti {
namespace voice_target {

constexpr const wchar_t* kMapName = L"Local\\shunti_voice_target";
constexpr UINT kMsgHold = WM_APP + 70;   // wParam: 1 = 長押しが始まった、0 = 離した
// タスクバーのメニューの「声の入力」: メニューを開いた時点で入力欄からフォーカスが外れるので、最後の入力欄の IME に頼む
constexpr UINT kMsgMenu = WM_APP + 71;

struct Target {
    uint64_t inbox = 0;   // IME の受け取り窓 (HWND)
    uint32_t pid = 0;     // その IME が入っているアプリのプロセス
    uint32_t seq = 0;
    uint64_t root = 0;    // その入力欄のトップの窓 (前に戻すため)
};

inline Target* view() {
    static Target* p = [] () -> Target* {
        HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Target), kMapName);
        if (!m) return nullptr;
        return static_cast<Target*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Target)));
    }();
    return p;
}

inline void publish(HWND inbox, HWND root = nullptr) {
    Target* t = view();
    if (!t || !inbox) return;
    if (root) t->root = uint64_t(uintptr_t(root));
    else if (t->inbox != uint64_t(uintptr_t(inbox))) t->root = 0;
    t->inbox = uint64_t(uintptr_t(inbox));
    t->pid = GetCurrentProcessId();
    t->seq++;
}

inline void withdraw(HWND inbox) {
    Target* t = view();
    if (t && t->inbox == uint64_t(uintptr_t(inbox))) { t->inbox = 0; t->pid = 0; t->seq++; }
}

}  // namespace voice_target
}  // namespace shunti
