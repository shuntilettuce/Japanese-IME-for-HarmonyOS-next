// クリップボードの書き換え (2026-12-26 ユーザー)。コピーした瞬間に、URL の追跡用の部分を剥がす・埋め込みの直る
// サイトに替える・YouTube の再生リストを外すなど。
// 規則は 1 つの並び (rules)。用意した規則も自分で足した規則も同じ形 (種類・サイト・探す・置き換え・題名・説明) で持ち、
// 上から順に働く。用意した規則は id を持ち、削除しても「戻す」で元の位置に戻せる。
// 種類「専用の処理」は形で書けない用意した規則 (Amazon の商品番号など) で、id ごとの処理が動く。題名と説明だけ直せる。
// 保存は clip_rules.json (UTF-8、version 2)。古い形 (templates・removed・rules) も読める。
// OS ごとの画面とクリップボードの読み書きは各版で。ここは文字列の変換だけ
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace shunti {
namespace cliprules {

enum class Kind { Replace = 0, CutAfter = 1, RemoveParam = 2, Host = 3, UrlOnly = 4, Special = 5 };
const int KIND_USER_N = 5;   // 自分で選べる種類の数 (専用の処理は選べない)
const char* kind_label(Kind k);

struct Rule {
    std::string id;     // 用意した規則の id (自分で足した規則は空)
    bool on = true;
    Kind kind = Kind::Replace;
    // サイト: 空 = どこでも。, で複数。それぞれ、その名前で終わるサイトの URL だけ (x.com なら mobile.x.com も)
    std::string site;
    // 探す: 置き換え = 探す文字列 / 以降を消す = 目印 / 項目を消す = 項目の名前 (, で複数、末尾の * で前方一致) / サイトを置き換え = 元のサイト (, で複数)
    std::string find;
    std::string repl;   // 置き換え = 置き換える文字列 / サイトを置き換え = 新しいサイト
    std::string title;  // 題名 (空なら種類と中身から作る)
    std::string desc;   // 説明 (改行してよい)
    std::string name() const;   // 一覧と知らせに出す名前
    bool builtin() const { return !id.empty(); }
};
using UserRule = Rule;

// 用意した規則 (初めの並びの順)。group は画面の見出し
struct Template {
    const char* id;
    const char* group;
    const char* title;
    const char* desc;   // \n で改行
    Kind kind;
    const char* site;
    const char* find;
    const char* repl;
    bool def;   // 初めにオンか
};
const std::vector<Template>& templates();
Rule from_template(const Template& t);

struct Rules {
    bool enabled = true;   // コピーした瞬間に書き換える
    bool notify = true;    // 書き換えたら知らせる
    std::vector<Rule> rules;

    Rules();   // 用意した規則を初めの並びで入れる
    bool has(const std::string& id) const;
    bool missing_templates() const;   // 削除した用意した規則があるか
    void restore_templates();         // 削除した用意した規則を元の位置に戻す
    bool load(const std::filesystem::path& p);   // 無い・読めないときは初めの値のまま false
    bool save(const std::filesystem::path& p) const;

    // 書き換えた結果 (変わらなければ text のまま)。applied に効いた規則の名前 (知らせに出す)
    std::string apply(const std::string& text, std::vector<std::string>* applied = nullptr) const;
};

}  // namespace cliprules
}  // namespace shunti
