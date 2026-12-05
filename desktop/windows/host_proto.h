// アプリの中の DLL と常駐のプロセス (shunti_host.exe) のやりとりの決まり (12/06)。
// 名前付きパイプで、1 つの要求に 1 つの応答。どちらも [u32 長さ][中身]。中身の形は core/composer_wire.h の Writer・Reader。
// 要求: u8 命令、続けて命令ごとの引数。状態を変える命令は、引数の前に「手元の文脈」(左の文・配列の打鍵の単位・設定) を付ける。
// 応答: u8 0 (成功)、続けて 戻り値 (b・str) と、組み立ての状態の写し (状態・待ち・取り消し・打ったキー・確定した文・見せ方)。
#pragma once
#include <windows.h>

#include <string>

namespace shunti {
namespace win {
namespace host {

// やりとりの形を変えたら上げる (古い常駐プロセスと混ざらないように、パイプの名前にも入る)
constexpr int PROTO = 1;

enum Op : uint8_t {
    Hello = 1,         // アプリの名前 → 組み立てを 1 つ作る
    Press,             // KeyEvent
    Passthrough,       // KeyEvent
    TypeKana,          // str
    SelectCandidate,   // i32
    SelectSuggestion,  // i32
    SelectPost,        // i32
    Finish,
    Cancel,
    FlushLive,
    UndoCommit,
    StartReconvert,    // str 読み, str 元の文
    ResetHistory,
    ClearRecent,
    RomajiReading,     // str → 戻り値 str
    ReadingOf,         // str → 戻り値 str
    SetRomaji,         // b 拡張, b 元の表を空に, u32 数, (str 綴り, str かな)...
    WriteUserFile,     // str 名前 (settings.json・app_open.tsv だけ), bytes 中身
    LogSimple,         // bytes 種類, bytes 補足 (デバッグ用のビルドの入力の記録)
    Sync,              // 手元の文脈と設定だけ送る
};

// パイプの名前: ログインしているセッションごと
inline std::wstring pipe_name() {
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"\\\\.\\pipe\\shunti-ime-host-v" + std::to_wstring(PROTO) + L"-" + std::to_wstring(sid);
}
inline const wchar_t* host_mutex() { return L"Local\\shunti-ime-host-v1"; }

}  // namespace host
}  // namespace win
}  // namespace shunti
