// クリップボードの書き換え (2026-12-26 ユーザー)。コピーした瞬間に、URL の追跡用の部分を剥がす・埋め込みの直る
// サイトに替える・YouTube の再生リストを外すなど。決まりは 2 種類:
//   用意した規則: 1 つずつオン・オフ・削除できる (削除は removed に残し、まとめて戻せる)
//   自分の規則: 辞書の登録のように足す。題名と説明を付けられる。置き換え・〇〇以降を消す・URL の項目を消す・サイトを置き換える・URL だけ残す
// 画面では両方を 1 つの「規則」の一覧に並べる
// 保存は clip_rules.json (UTF-8)。OS ごとの画面とクリップボードの読み書きは各版で。ここは文字列の変換だけ
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace shunti {
namespace cliprules {

// テンプレートの一覧 (画面に出す順)。group は画面の見出し
struct Template {
    const char* id;
    const char* group;
    const char* title;   // 題名 (一覧と知らせに出す)
    const char* desc;    // 説明 (\n で改行)
    bool def;   // 初めの値
};
const std::vector<Template>& templates();

enum class Kind { Replace = 0, CutAfter = 1, RemoveParam = 2, Host = 3, UrlOnly = 4 };
const char* kind_label(Kind k);

struct UserRule {
    bool on = true;
    Kind kind = Kind::Replace;
    std::string site;   // 空 = どこでも。ある = この名前で終わるサイトの URL だけ (x.com なら mobile.x.com も)
    // URL だけ残す: 文の中にこのサイトの URL が 1 つだけあれば、宣伝文を落として URL だけにする (find は使わない)
    std::string find;   // 置き換え: 探す文字列 / 以降を消す: 目印 / 項目を消す: 項目の名前 (末尾の * で前方一致、, で複数) / サイト: 元のサイト
    std::string repl;   // 置き換え: 置き換える文字列 / サイト: 新しいサイト (ほかは使わない)
    std::string title;  // 題名 (空なら種類と中身から作る)
    std::string desc;   // 説明 (改行してよい)
    std::string name() const;   // 一覧と知らせに出す名前
};

struct Rules {
    bool enabled = true;   // コピーした瞬間に書き換える
    bool notify = true;    // 書き換えたら知らせる
    std::vector<std::pair<std::string, bool>> on;   // テンプレートのオン・オフ (無い物は初めの値)
    std::vector<std::string> removed;   // 削除した用意した規則の id
    std::vector<UserRule> rules;

    bool is_removed(const std::string& id) const;
    void remove_template(const std::string& id);
    void restore_templates();

    bool is_on(const std::string& id) const;
    void set_on(const std::string& id, bool v);
    bool load(const std::filesystem::path& p);   // 無い・読めないときは初めの値のまま false
    bool save(const std::filesystem::path& p) const;

    // 書き換えた結果 (変わらなければ text のまま)。applied に効いた決まりの名前 (知らせに出す)
    std::string apply(const std::string& text, std::vector<std::string>* applied = nullptr) const;
};

}  // namespace cliprules
}  // namespace shunti
