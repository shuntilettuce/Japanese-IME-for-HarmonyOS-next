// 学習とユーザー辞書 (Android 版 Learning.kt・UserDict.kt と同じ決まり・同じ形の JSON ファイル)。
// PC では IME がアプリごとのプロセスに読み込まれるので、どちらも使う前にファイルが変わっていないかを見て、
// 変わっていれば読み直す (別のアプリで学習・登録した分を取り込む)。保存は一時ファイルに書いてから置き換える。
#pragma once
#include <array>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

#include "style.h"
#include "text.h"

namespace shunti {

// 最近の学習の控え (recent_learn.tsv)。時間を指定して学習を消すために、学習のたびに 1 行足す。
// 時刻 (秒)・種類 (L 学習 / H 候補を消した / S 書き方 / F 文の流れ / C 確定した文)・元に戻すのに要る値。256MB を超えたら古い半分を捨てる
void recent_add(const std::filesystem::path& dir, const std::vector<std::string>& fields);
// 種類 kind の行だけ控えから消す
void recent_drop(const std::filesystem::path& dir, const std::string& kind);
// 時刻が since (秒) 以降の、種類が kinds の行を、学習を元に戻さずに控えから消す。既定は C (AI学習のために保存した文 =
// 設定の「AI用データ」)。覚えた変換と AI学習の重みは残る。返り値 = 消した行数
int recent_cut(const std::filesystem::path& dir, long long since, const std::string& kinds = "C");
constexpr const wchar_t* RECENT_FILE = L"recent_learn.tsv";

class Learning {
public:
    explicit Learning(std::filesystem::path file) : file_(std::move(file)) {}

    // record の前の値 (確定の取り消し・時間を指定した消去で元に戻す)
    struct Undo { u16 reading, surface; int count = 0, day = 0; bool hidden = false; u16 left; int add = 0; u16 evicted; int evicted_count = 0;
        // record の前の文脈の表と品詞の表 (snap のときだけ)。文脈の表は 8 個を超えると古い文脈を捨て、品詞は上書きするので、
        // 引き算では戻らなかった (Muse 依頼 19: 取り消しで品詞の票が残る 90 件・古い文脈の票が消える 261 件。2026-11-13)
        bool snap = false; std::vector<std::pair<u16, std::vector<std::pair<u16, int>>>> ctx; std::vector<std::pair<u16, int>> pos; };   // hidden: 消した操作を戻す。left・add: 文脈の表に足した分。evicted: 枠から押し出した表記
    // 手で選び直した表記を覚えて、すぐ保存する。2 回分に数える (実機の入力ログの時刻順の評価は MELTYPE_NOTES。ユーザー 2026-10-30)
    // left = 左の文脈 (語の学習を文脈ごとに数える。top が見る)
    // lid = 選んだときの文の中での頭の語の品詞 (左 ID、-1 = 分からない)。品詞ごとに分けて数える (2026-11-06)
    Undo record(const u16& reading, const u16& surface, int add = 2, const u16& left = u16(), int lid = -1);
    // 選び直さずに確定した表記。すでに学習のある読みでだけ 1 回分足す (選び直した表記が 1 位を奪い続けないように)
    Undo confirm(const u16& reading, const u16& surface, const u16& left = u16(), int lid = -1);
    // 確定した文 (読み・表記・左の文脈) を控えに足す。「学習を始める」で同意したときだけ呼ぶ
    void note_commit(const u16& reading, const u16& surface, const u16& ctx);
    // 控えの順に元の値へ戻す。消した (回数 -1 の) 表記は、hidden の控えでだけ戻す
    void restore(const std::vector<Undo>& us);
    // その読みでその表記を選んだ記録を消す
    void forget(const u16& reading, const u16& surface);
    // 間違いだった表記の票を n 減らす (確定した直後に消して、同じ読みで別の表記を確定した。ユーザー 2026-11-06)。
    // 票の無い表記 (モデルが 1 位にしただけ) は何もしない。0 以下になったら数えない。返り値は restore で戻す控え
    Undo demote(const u16& reading, const u16& surface, const u16& left = u16(), int n = 2);
    // その読みではその表記を候補に出さない (Ctrl+Delete。MS-IME と同じ。回数 -1 として覚える。選び直すと戻る)
    void hide(const u16& reading, const u16& surface, bool keep_recent = true);
    bool hidden(const u16& reading, const u16& surface);
    // 12/09 削除した候補の一覧 (設定アプリ): 消した (読み, 表記)。読みが空 = 読みに関係なく、その表記を含む候補を出さない
    std::vector<std::pair<u16, u16>> hidden_list();
    void unhide(const u16& reading, const u16& surface);   // 戻す
    void unhide_all();
    // 設定アプリで自分で足す。reading が空なら読みに関係なく隠す。足せなければ理由 (UTF-8)
    std::string hide_manual(const u16& reading, const u16& surface);
    // 選んだことのある表記を回数の多い順に前へ (他の並びはそのまま)
    std::vector<u16> apply_order(const u16& reading, const std::vector<u16>& cands);
    // 予測: 読みが prefix で始まる、より長い読みで選んだ表記 (選んだ回数の多い順)
    std::vector<u16> completions(const u16& prefix, size_t max);
    // その読みで選んだ (表記, 回数)。回数 -1 は候補に出さない表記
    std::vector<std::pair<u16, int>> counts(const u16& reading);
    // 文節の読みの表記を置き換える学習。同じ左の文脈で選んだ (SAME_CTX_MIN 回分、別の表記の票を引く)、または
    // ANY_CTX_MIN 回分選んでいてこの文脈に別の表記の票が無く、その読みでほかの表記がほとんど選ばれていない (1/4 以下) 表記のうち、
    // いちばん多く選んだもの (無ければ空)
    // lid >= 0 なら、その品詞の仲間 (pos_group) の表記だけで決める (か を助詞の所で 化 に置き換えない)
    u16 top(const u16& reading, const u16& left = u16(), int lid = -1);
    // min 回以上選んだ (読み, 表記, 回数)。変換の網に候補として入れる (AI が文脈で選ぶ。ブログの報告 2026-10-21)
    // ほかの表記の票は同じ品詞の仲間の中で比べる。lid = その表記の品詞 (分からなければ -1)
    struct Strong { u16 reading, surface; int count; int lid = -1; };
    std::vector<Strong> strong(int min);
    // 表記の品詞 (記録に無ければ resolver に聞く。resolver も無ければ -1)
    int lid_of(const u16& reading, const u16& surface);
    // 記録に品詞の無い (前の版の) 表記の品詞を決める関数 (読みと表記だけで網をたどる)。Composer が付ける
    void set_lid_resolver(std::function<int(const u16&, const u16&)> f) { resolver_ = std::move(f); }
    uint64_t version() { refresh(); return version_; }   // 覚えた中身が変わるたびに増える
    void clear();
    // かなを数えていなかった頃の学習の直し: kana_first が真の短い読みは、漢字の回数を 0 に下げて順位を AI に戻す
    // (かなの回数を足すと、文脈を見ずにかなに固定してしまう)。手で 1 回選べば戻る。直した読みの数を返す
    int release_kana(const std::function<bool(const u16&)>& kana_first);

    // M5 の「使う人の印」: 表記ごとの (回数の段階 1〜6 × 時期 0〜3) を 1 + (c-1)*4 + r にしたもの (学習の網 kkcnative2 と同じ)。
    // 表記は文節の末尾の同じかな (を・が) を外した自立語 (なにを → 何を は 何)。回数が 0 以下 (候補に出さない) の表記は入れない
    std::vector<std::pair<u16, int>> marks();
    // その読みを最後に選んだ日 (1970-01-01 からの日数。分からなければ 0)。M5 の「使う人の印」の時期に使う
    int last_day(const u16& reading);
    static int today();

    // 読みは 2 万まで (以前は 500 で、普段使いだとすぐ押し出されて学習が消えていた。2026-10-24 ユーザーの指摘)。
    // あふれたら、回数が少なく長く使っていない読みから捨てる
    static constexpr size_t MAX_READINGS = 20000;
    static constexpr size_t MAX_SURFACES = 5;
    static constexpr int TOP_MIN_COUNT = 2;      // この回数から先頭へ (手で 1 度選べば届く)
    static constexpr int SAME_CTX_MIN = 2;       // 手で 1 度
    static constexpr int ANY_CTX_MIN = 6;        // 手で 3 度
    static constexpr size_t CTX_CHARS = 2;       // 文脈として覚える左の字数
    static constexpr size_t MAX_CONTEXTS = 8;    // 読みごとに覚える文脈の数 (古いものから捨てる)

private:
    using Counts = std::vector<std::pair<u16, int>>;
    struct Entry { u16 reading; Counts counts; int day = 0; std::vector<std::pair<u16, Counts>> ctx; Counts pos; };   // pos: 表記 -> 品詞の左 ID   // ctx: 左の文脈 -> (表記, 回数)
    static u16 left_key(const u16& left);
    static void note(Entry& e, const u16& key, const u16& surface, int add);
    static void drop_ctx(Entry& e, const u16& surface);
    void refresh();
    void save();
    void reindex();
    Entry* find(const u16& reading);
    int lid_in(const Entry& e, const u16& surface);
    std::function<int(const u16&, const u16&)> resolver_;
    std::unordered_map<u16, size_t> idx_;   // 読み -> entries_ の位置

    std::filesystem::path file_;
    std::filesystem::file_time_type stamp_{};
    bool loaded_ = false;
    std::vector<Entry> entries_;
    uint64_t version_ = 0;
};

// 書き方の記録 (style.json)。かなでも漢字でも書ける語 (書き方の対の表にある表記) を、確定したときの文の種類 (丁寧・崩れの重み) と一緒に数える。
// 書き方の癖 (style.h) が使う。2026-10-28 からアプリごとには分けない (古い形はアプリの合計を読み込む)
class StyleLog {
public:
    explicit StyleLog(std::filesystem::path file) : file_(std::move(file)) {}
    void record(const u16& surface, const std::array<float, 2>& w);
    void unrecord(const std::vector<std::pair<u16, std::array<float, 2>>>& items);   // record を取り消す
    const std::unordered_map<u16, StyleModel::Count>& counts() { refresh(); return m_; }
    uint64_t version() { refresh(); return version_; }
    void clear();
    static constexpr size_t MAX_SURFACES = 20000;

private:
    void refresh();
    void save();
    std::filesystem::path file_;
    std::filesystem::file_time_type stamp_{};
    bool loaded_ = false;
    std::unordered_map<u16, StyleModel::Count> m_;
    uint64_t version_ = 0;
};

// 英字の語の綴り (英字・数字を小文字に、間の空白は除く)。英字・数字・空白以外を含めば空
u16 latin_key(const u16& w);

class UserDict {
public:
    // pack: 入れたパックの名前 (UTF-8)。空 = 未収録 (パックに入っていない語)。JSON の "k" (無ければ未収録。Android 版は読まない)
    struct Entry { u16 reading, word; std::string pos = "noun", group, pack; };
    enum class Format { MsIme, Csv, Mozc };   // 書き出しの形: MS-IME の一覧 (UTF-16)・CSV (UTF-8)・Google 日本語入力 / Mozc (UTF-8 の TSV)
    // 変換の網に入れる形: 読み・表記と、品詞を写す代表語の同じ形
    // whole = 読み全体が一致したときだけ (短縮よみ)。bonus = 代表語より下げるコスト (-1 は Converter の既定)
    struct Form { u16 reading, surface, tmpl_reading, tmpl_surface; bool whole = false; int bonus = -1; int lid = -1; };   // lid >= 0: 辞書のその品詞の項目としてだけ置く (学習した語)

    explicit UserDict(std::filesystem::path file) : file_(std::move(file)) {}

    // ファイルが変わっていれば読み直す。変わったら true
    bool refresh();
    const std::vector<Entry>& entries() const { return entries_; }
    // 追加の辞書 (userdict.json と同じ場所の userdict.d フォルダの *.json。読むだけで、登録・編集では書き換えない。issue #86)
    const std::vector<Entry>& extra_entries() const { return extras_; }
    // 追加の辞書のフォルダ
    std::filesystem::path extra_dir() const { return file_.parent_path() / "userdict.d"; }
    std::vector<u16> lookup(const u16& reading) const;
    // 登録。うまく登録できなければ理由 (UTF-8)。できたら空
    // trim_surface = false なら、表記の前後の空白を残す (読みは前後を除く)
    std::string add(const u16& reading, const u16& word, const std::string& pos, const std::string& group, const std::string& pack = "", bool trim_surface = true);
    // 登録した語 (old_reading, old_word) を、並びの場所はそのままで書き換える。できなければ理由 (UTF-8) を返し、元の語を残す
    std::string update(const u16& old_reading, const u16& old_word, const u16& reading, const u16& word, const std::string& pos, const std::string& group, const std::string& pack,
                       bool trim_surface = true);
    void remove(const u16& reading, const u16& word);
    // まとめて消す (読み, 表記)。消した数。保存は 1 回だけ
    int remove_many(const std::vector<std::pair<u16, u16>>& items);
    // まとめて登録 (MS-IME の一覧の出力の形 / CSV / Mozc の TSV / ATOK の単語ファイル)。pack に入れる (空なら未収録)。(登録できた数, できなかった行の説明)
    std::pair<int, std::vector<std::string>> import_text(const u16& text, const std::string& pack = "", bool trim_surface = true);
    // MS-IME・Mozc・ATOK の品詞名から内部の品詞
    static std::pair<std::string, std::string> pos_from_label(const u16& label);
    // 書き出し (MS-IME の「一覧の出力」と同じ形: 読み<TAB>語句<TAB>品詞)
    u16 export_text() const;
    // 書き出し (ファイルにそのまま書くバイト列)。pack が null なら全部、空文字なら未収録だけ、それ以外はそのパックだけ。n に書いた語の数
    std::string export_bytes(Format f, const std::string* pack, int* n = nullptr) const;
    // パックの名前 (出てくる順。未収録は含まない)
    std::vector<std::string> packs() const;
    // 同じ (読み, 表記) がまだ無ければ、指定のパックにまとめて足す (1 回だけ保存)。足した数
    int add_missing(const std::vector<std::pair<u16, u16>>& items, const std::string& pack, const std::string& pos = "noun");
    // 指定のパックにある (読み, 表記) を消す。消したら true
    bool remove_from_pack(const u16& reading, const u16& word, const std::string& pack);
    // 語 (読み, 表記) をパックへ移す (空なら未収録へ)。移した数
    int move_to_pack(const std::vector<std::pair<u16, u16>>& items, const std::string& pack);
    // パックの名前を変える (同じ名前のパックがあれば 1 つにまとまる)
    void rename_pack(const std::string& from, const std::string& to);
    // パックを無くす。with_words なら中の語も消し、そうでなければ未収録に戻す。対象の語の数
    int remove_pack(const std::string& name, bool with_words);
    std::vector<Form> engine_forms() const;
    // 英字の語 (表記が英字・数字・間の空白だけ): (小文字・空白なしの綴り, 表記)
    // 版ごとに作り直して持っておく (打つたびに全部の語を見ないように。2026-11-18 10 万語の辞書)
    const std::vector<std::pair<u16, u16>>& latin_words() const;
    // 綴り (小文字・空白なし) が key の英字の語の表記。無ければ空
    u16 latin_find(const u16& key) const;
    // 変わるたびに増える
    uint32_t version() const { return version_; }

private:
    void save();
    // 読み・表記をそろえて形を確かめる。よければ空を返して out に入れる (重なりは見ない)
    std::string make_entry(const u16& reading, const u16& word, const std::string& pos, const std::string& group, const std::string& pack, Entry& out,
                           bool trim_surface = true) const;
    void build_latin() const;
    // 追加の辞書が変わっていれば読み直す。変わったら true
    bool refresh_extras();
    template <class F> void each(F f) const { for (auto& e : entries_) f(e); for (auto& e : extras_) f(e); }

    std::filesystem::path file_;
    std::filesystem::file_time_type stamp_{};
    bool loaded_ = false;
    std::vector<Entry> entries_;
    std::vector<Entry> extras_;
    std::string extras_sig_;
    bool extras_checked_ = false;
    std::chrono::steady_clock::time_point extras_at_{};   // 追加の辞書のファイル名・大きさ・時刻をつないだ物 (変わったかを見る)
    uint32_t version_ = 0;
    mutable bool latin_ok_ = false;
    mutable uint32_t latin_ver_ = 0;
    mutable std::vector<std::pair<u16, u16>> latin_;
    mutable std::unordered_map<u16, u16> latin_map_;
};

// ファイルを読む・書く (書くときは一時ファイルから置き換える)
bool read_file(const std::filesystem::path& p, std::string& out);
void keep_broken(const std::filesystem::path& p);
bool write_file_atomic(const std::filesystem::path& p, const std::string& data);

}  // namespace shunti
