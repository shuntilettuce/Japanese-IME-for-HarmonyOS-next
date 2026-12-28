// 辞書の同期 (core/dict_sync.h) の Windows の部分。常駐のプロセス (shunti_host.exe) が自動で、設定の画面がボタンで同期する。
// アプリの中の DLL は、同期ファイルには触らない (打っている間に Drive の読み込みを待たせない)。
#pragma once
#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <utility>

#include "../core/dict_sync.h"

namespace shunti {
namespace win {
namespace dict_sync_win {

// 常駐のプロセスと設定の画面が同時に同期しないように
struct Lock {
    HANDLE h = CreateMutexW(nullptr, FALSE, L"Local\\shunti_dict_sync");
    bool ok = false;
    explicit Lock(DWORD wait_ms) {
        const DWORD r = h ? WaitForSingleObject(h, wait_ms) : WAIT_FAILED;
        ok = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
    }
    ~Lock() {
        if (ok) ReleaseMutex(h);
        if (h) CloseHandle(h);
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

// 同期して、結果を残す (record = false なら残さない: 選ぼうとしているファイルを試すとき)
inline dict_sync::Result run(const std::filesystem::path& dir, const dict_sync::Options& op, DWORD wait_ms, bool record = true) {
    dict_sync::Result r;
    Lock lock(wait_ms);
    if (lock.ok) r = dict_sync::sync(op);
    else r.code = dict_sync::Code::Busy;
    if (record) dict_sync::save_status(dir, r);
    return r;
}

// 常駐のプロセスのスレッド。5 秒ごとに辞書と同期ファイルの大きさと時刻だけを見て、変わって落ち着いたら同期する。
// 変わっていなくても 10 分に 1 回は同期し、失敗したら 1 分おきにやり直す。locked = 辞書を書き換える間だけ、変換を待たせる
inline void loop(const std::filesystem::path& dir, const std::function<void(const std::function<void()>&)>& locked) {
    namespace fs = std::filesystem;
    constexpr ULONGLONG TICK = 5000, FULL = 10 * 60 * 1000, RETRY = 60 * 1000, REPAIR = 30 * 60 * 1000;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);   // Drive のドライブが無いときに、Windows の知らせの窓を出さない
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    auto sig_of = [](const fs::path& p) {
        std::error_code ec;
        const auto n = fs::file_size(p, ec);
        if (ec) return std::string("-");
        const auto t = fs::last_write_time(p, ec);
        return std::to_string(n) + ":" + std::to_string(ec ? 0 : t.time_since_epoch().count());
    };
    std::string prev, done;
    ULONGLONG at = 0, broken = 0;
    bool failed = false;
    for (;; Sleep(DWORD(TICK))) {
        const dict_sync::Config c = dict_sync::load_config(dir);
        if (c.file.empty()) { done.clear(); broken = 0; continue; }
        dict_sync::Options op = dict_sync::options_for(dir, c);
        const std::string cf = c.file + (c.auto_words ? "\n1" : "\n0");
        auto sig_now = [&] { return cf + "\n" + sig_of(op.dict) + "\n" + sig_of(op.file); };
        const std::string sig = sig_now();
        const bool settled = sig == prev;
        prev = sig;
        const ULONGLONG now = GetTickCount64();
        const bool due = failed ? now - at >= RETRY : (sig != done && settled) || now - at >= FULL || done.empty();
        if (!due) continue;
        op.locked = [&](const std::function<void()>& write) {   // 待たせている間は、優先度を下げたままにしない
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
            locked(write);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        };
        // 壊れたまま 30 分たったら、書いている途中ではない。この PC の控えから作り直す (ほかの端末の分は、その端末が次の同期で足す)
        op.repair = broken && now - broken >= REPAIR;
        const dict_sync::Result r = run(dir, op, 0);
        failed = r.code != dict_sync::Code::Ok;
        if (r.code != dict_sync::Code::FileBroken) broken = 0;
        else if (!broken) broken = now;
        at = now;
        done = prev = sig_now();
    }
}

}  // namespace dict_sync_win
}  // namespace win
}  // namespace shunti
