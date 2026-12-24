// ===========================================================================
//  ★ デバッグ用のビルドだけ・入力の記録 / DEBUG-BUILD-ONLY INPUT LOG ★
// ===========================================================================
// 変換の精度と学習の効き具合を、このパソコンの持ち主が実際に打った入力から測るための記録
// (HarmonyOS 版 InputLog.ets と同じ種別とキーの JSONL。shuntllim の評価のスクリプトがそのまま読む)。
//
// SHUNTI_INPUT_LOG を定義してビルドしたとき (desktop\windows\build.bat debug → desktop\build\dist_debug) だけ中身が入る。
// 定義しないリリース用のビルド (build.bat → dist、配る zip) では、下の関数はすべて何もしない空の inline になる。
//
// 記録する: 変換して確定 (読み・表記・候補・選んだ番号・左の文脈・文節)、文節の選び直し、リアルタイム確定、
//           かなのまま確定・変換の取り消し、入力欄の切り替え、確定したあとの Backspace (消した事実だけ)、
//           入力中の打鍵 (押したキーと、押した後の入力中の文字列。打ち間違いと打ち直しの跡 = 誤字訂正の教材)、
//           候補を消した操作・確定の取り消し、
//           全部の行に打っているアプリの名前 ("a"。チャットと文書で口調を分けるため)
// 記録しない: パスワードの欄 (入力の範囲が IS_PASSWORD など) の中身
// 置き場所: %APPDATA%\shunti IME\debug_input_log.jsonl だけ。送信は一切しない。
// ミスの記録: 同じ所の debug_mistakes.jsonl に、ミスらしいものだけを小さく書く (1 位以外の選択・文節の選び直し・取り消し・
//           確定してすぐ消して打ち直したもの)。変換の弱点を探すときは、全部の記録ではなくこちらを読む (input_log.cpp)
// ★ 記録は実際に打った文そのもの。git に入れない (*.jsonl は .gitignore 済み)。チャットには集計だけを出す。
// ===========================================================================
#pragma once
#include <chrono>
#include <string>

#include "../core/composer.h"

namespace shunti {
namespace win {

#ifdef SHUNTI_INPUT_LOG
constexpr bool INPUT_LOG_ENABLED = true;
void input_log(const LogEvent& e);
void input_log_simple(const char* kind, const std::string& extra = "");
void input_log_unk(const char* what, const u16& reading, const u16& surface, const std::string& extra = "");
void input_log_key(const std::string& key, const u16& shown);   // 入力中の 1 打鍵
// 遅さの計測 (12/06): 操作の種類と時間 (ms) だけを %APPDATA%\shunti IME\debug_perf.log に。打った中身は書かない
void perf_log(const char* op, double ms);
// 記録に付けるアプリの名前を、このスレッドだけ差し替える (常駐のプロセスが、頼んできたアプリの名前で書くため)。nullptr で戻す
void set_log_app(const std::string* name);
#else
constexpr bool INPUT_LOG_ENABLED = false;
inline void input_log(const LogEvent&) {}
inline void input_log_simple(const char*, const std::string& = "") {}
inline void input_log_unk(const char*, const u16&, const u16&, const std::string& = "") {}
inline void input_log_key(const std::string&, const u16&) {}
inline void perf_log(const char*, double) {}
inline void set_log_app(const std::string*) {}
#endif

// 遅さの計測: 範囲の時間が min_ms 以上なら perf_log に書く (デバッグ用のビルドだけ。12/06)
struct PerfScope {
    const char* op;
    double min_ms;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    PerfScope(const char* o, double m = 10) : op(o), min_ms(m) {}
    ~PerfScope() {
        if (!INPUT_LOG_ENABLED) return;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms >= min_ms) perf_log(op, ms);
    }
};

}  // namespace win
}  // namespace shunti
