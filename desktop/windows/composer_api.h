// TextService から見た組み立て (Composer) の窓口 (12/06)。
//   RemoteComposer: 常駐のプロセス (shunti_host.exe) の Composer にパイプで頼む。変換エンジン・学習・ユーザー辞書は常駐のプロセスが持つ
//   LocalComposer:  このプロセスの中の Composer (常駐のプロセスにつながらないときの予備。今までと同じ動き)
// ストア形式のアプリ (Claude のデスクトップアプリなど) の中では、AppData への書き込みが Windows にリダイレクトされ、
// アプリ専用の写しに分かれる。常駐のプロセスに書かせれば本物に届く。予備の LocalComposer は、ストア形式のアプリの中では
// 学習を書かない (プライベートと同じ扱い)。
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../core/composer.h"
#include "../core/layout.h"
#include "globals.h"

namespace shunti {
namespace win {

class ComposerApi {
public:
    virtual ~ComposerApi() = default;
    ComposerOptions options;   // TextService が設定から書く。操作のたびに Composer に渡す

    // 手元の文脈 (操作のたびに渡す)
    std::function<u16()> left_ctx;              // 入力欄のカーソルの左の文
    const Layout* layout = nullptr;             // キー配列 (無ければ nullptr。LocalComposer が打ち間違いの直しに使う)
    std::string layout_name;                    // 同じ配列の名前 (RemoteComposer は常駐のプロセスで読み込む)
    const std::vector<std::string>* layout_units = nullptr;   // 配列で打った打鍵の単位
    const bool* layout_units_ok = nullptr;

    virtual bool remote() const = 0;
    // 状態 (RemoteComposer は直前の応答の写し)
    virtual bool composing() const = 0;
    virtual bool converting() const = 0;
    virtual bool pending_unconverted() const = 0;
    virtual bool live_waiting() const = 0;
    virtual const View& view() const = 0;
    virtual const std::pair<u16, u16>& undoable() const = 0;
    virtual const u16& raw_keys() const = 0;
    virtual bool raw_keys_valid() const = 0;
    virtual bool will_handle(const KeyEvent& ev) const = 0;

    // 操作
    virtual bool press(const KeyEvent& ev) = 0;
    virtual void passthrough(const KeyEvent& ev) = 0;
    virtual void type_kana(const u16& s) = 0;
    virtual void select_candidate(int index) = 0;
    virtual void select_suggestion(int index) = 0;
    virtual void select_post(int index) = 0;
    virtual void finish() = 0;
    virtual void cancel() = 0;
    virtual bool confirm_inferred() = 0;
    virtual void cancel_inferred() = 0;
    virtual bool edit_inferred(const u16& reading, const u16& surface) = 0;
    virtual bool flush_live() = 0;
    virtual bool undo_commit() = 0;
    virtual bool start_reconvert(const u16& reading, const u16& original) = 0;
    virtual void reset_history() = 0;
    virtual void clear_recent() = 0;
    virtual u16 take_commit() = 0;
    virtual u16 romaji_reading(const u16& text) = 0;
    virtual u16 reading_of(const u16& text) = 0;
    // ローマ字の表を作り直す: 元の表 (clear_base なら空) → 拡張 (AZIK など) → pairs の綴りを足す
    virtual void set_romaji(bool extended, bool clear_base, const std::vector<std::pair<u16, u16>>& pairs) = 0;
    // デバッグ用のビルドの入力の記録 (種類だけの行)
    virtual void log_simple(const char* kind, const std::string& extra) = 0;
};

// 配列の打ち間違いの直しの材料 (Composer::layout_typo)。TextService の前の layout_typo と同じ決まり。常駐のプロセスでも使う
bool fill_layout_typo(const Layout* layout, const std::vector<std::string>& units, bool units_ok, const u16& raw, bool raw_valid,
                      Composer::LayoutTypo& lt);

// 設定のフォルダのファイル (settings.json・app_open.tsv) を書く。ストア形式のアプリの中からは常駐のプロセスに書かせる
// (自分で書くとアプリ専用の写しにリダイレクトされる)。常駐のプロセスにつながらなければ書かない
bool save_user_file(const std::wstring& name, const std::string& data);

// 常駐のプロセスにつなぐ。つながらなければ、ストア形式のアプリ・管理者・サンドボックスの外なら起動して待つ。
// それでもだめなら LocalComposer を返す
std::unique_ptr<ComposerApi> make_composer(const std::string& app);

}  // namespace win
}  // namespace shunti
