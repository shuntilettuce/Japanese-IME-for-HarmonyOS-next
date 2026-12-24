// アプリの中の DLL と常駐のプロセス (shunti_host.exe) のやりとりの決まり (12/06)。
// 名前付きパイプで、1 つの要求に 1 つの応答。どちらも [u32 長さ][中身]。中身の形は core/composer_wire.h の Writer・Reader。
// 要求: u8 命令、続けて命令ごとの引数。状態を変える命令は、引数の前に「手元の文脈」(左の文・配列の打鍵の単位・設定) を付ける。
// 応答: u8 0 (成功)、続けて 戻り値 (b・str) と、組み立ての状態の写し (状態・待ち・取り消し・打ったキー・確定した文・見せ方)。
// パイプの名前は版を含めない (shunti-ime-host-<sid>)。下の Hello で DLL と常駐が話す版を決める。
// すでに入っている古い DLL 用に、版つきの名前 (legacy_pipe_name) のパイプも待ち、その版の形で話す。
#pragma once
#include <windows.h>

#include <string>

namespace shunti {
namespace win {
namespace host {

// ルール: やりとりの形を変えたら PROTO を上げ、常駐は前の版 (MIN_PROTO 以降) も話せるままにする。
// (when you change the wire, bump PROTO and keep the previous version working in the host)
constexpr int PROTO = 3;
constexpr int MIN_PROTO = 1;   // 常駐が話せる一番古い版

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
    ConfirmInferred,   // 新語追加の確認: そのまま覚える
    CancelInferred,    // 新語追加の確認: 覚えずに捨てる
    EditInferred,      // 新語追加の確認: str 読み, str 表記 で覚える
};

// 版の合意: DLL が話せる [dll_min, dll_max] と常駐が話せる [host_min, host_max] の、
// 一番大きい共通の版を返す。共通が無ければ 0。
inline int agree_version(int dll_min, int dll_max, int host_min, int host_max) {
    const int lo = dll_min > host_min ? dll_min : host_min;
    const int hi = dll_max < host_max ? dll_max : host_max;
    return lo <= hi ? hi : 0;
}
// 版を含めないパイプの Hello の形:
//   要求: u8 Hello, u32 DLL の版, u32 DLL が話せる一番古い版, bytes アプリの名前
//   応答: u8 0 (合意) / 1 (合意できない), u32 常駐の版, u32 常駐が話せる一番古い版, u32 一番新しい版, u32 決めた版 (0 = 無し)
//   合意したときだけ、続けて u8 0・戻り値・状態の写し (決めた版の形) を返す。
// 版つきの名前のパイプ (legacy_pipe_name) は今までの形のまま (Hello の u32 は版 1 つだけ、応答に版の欄は無い)。

// パイプの名前: ログインしているセッションごと。版を含めない (変えても同じ名前でつながる)
inline std::wstring pipe_name() {
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"\\\\.\\pipe\\shunti-ime-host-" + std::to_wstring(sid);
}

// 版つきの名前のパイプ (すでに入っている古い DLL がつなぐ)。中身はその版 (proto) の形だけで話す
inline std::wstring legacy_pipe_name(int proto) {
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"\\\\.\\pipe\\shunti-ime-host-v" + std::to_wstring(proto) + L"-" + std::to_wstring(sid);
}

// 常駐は版を含まない名前で 1 つ (古い版つきの名前の常駐が動いていても、新しい版は並んで動ける)
inline const wchar_t* host_mutex() { return L"Local\\shunti-ime-host"; }

}  // namespace host
}  // namespace win
}  // namespace shunti
