// 変換エンジン (engine.cpp) の窓口。差別語の候補を弾き、長すぎる読みは分けて変換し、1 位の候補を文節に分ける。
#pragma once
#include <cstddef>
#include <atomic>
#include <filesystem>
#include <thread>
#include <vector>

#include "store.h"
#include "text.h"

struct kkc_engine;

namespace shunti {

// 1 位の候補の語 (読み・表記・品詞の左右 ID)
struct Word { u16 reading, surface; int lid = 0, rid = 0; bool pass = false; };
// 文節 (自立語 + 付属語)。head_r・head_s = 自立語 (と接頭) の読みと表記の長さ。残りが付属語
struct Phrase { u16 reading, surface; size_t head_r = 0, head_s = 0; };

// 候補の木 (候補の窓の上の帯に出す)。上位の経路の点数を確率にして、1 位の語ごとの強さ・隣との結びつき・
// 同じ読みの区間の別の表記・区切り方で迷う所 (別の区切りの道) を出す
struct TreeWord {
    u16 surface;
    int rs = 0, re = 0;   // 読みの区間
    float s = 1;          // この語の強さ (この語を通る経路の確率の和)
    float link = 1;       // 前の語との結びつき (前の語を通る経路のうち、この語も通るものの割合)
    std::vector<std::pair<u16, float>> alts;   // 同じ読みの区間の別の表記 (強い順)
};
struct TreeNode {
    std::vector<TreeWord> main;   // 1 位の道
    std::vector<TreeWord> fork;   // 区切り方で迷う所: 別の区切りの道 (空なら迷っていない)
    float p = 1;                  // 1 位の区切りの確率 (fork があるとき)
};
// paths = 上位の経路 (コスト, 語)。cuts = 1 位の文節の終わりの位置 (読み)。語はこの位置で文節にまとめる
std::vector<TreeNode> build_tree(const std::vector<std::pair<double, std::vector<TreeWord>>>& paths, const std::vector<int>& cuts);

struct Conversion {
    std::vector<TreeNode> tree;  // 候補の木 (分からなければ空)
    std::vector<u16> cands;      // 候補 (よい順)
    std::vector<Word> words;     // cands[0] の語の区切り (分からなければ空)
    std::vector<std::vector<TreeWord>> paths;   // 上位の経路の語 (候補を選んだときに、1 位と違う語を学習する)
    // 提案 (set_suggest がオンのとき): 打ち間違いの直し・日付・住所・英単語・絵文字・顔文字・かっこ など、候補に混ぜないもの
    std::vector<u16> sugg;
    std::vector<int> sugg_kinds;   // engine.h の KKC_SUGGEST_*
};

class Converter {
public:
    Converter() = default;
    ~Converter();
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;

    // 辞書とモデル (呼び出し側がメモリに写したもの。閉じるまで持っておく)。idx = 辞書の索引 (kkc_index_save の形、無ければ nullptr)。
    // 索引があれば、辞書を全部なめて作る表を作らずに済む (開くのが 0.7 秒 -> 0.03 秒、アプリごとのメモリが 13MB 減る)
    bool open(const void* lex, size_t lex_size, const void* model, size_t model_size, int threads,
              const void* idx = nullptr, size_t idx_size = 0);
    bool ok() const { return e_ != nullptr; }
    // 今のエンジンが索引から指した中身 (0 なら索引を使わず作った)。save_index = 索引をファイルに書く (別の名前に書いてから置き換える)
    int index_used() const;
    // 直前の変換の時間の内訳 (ms、kkc_last_times と同じ。計測用 tests/perf_probe)
    void last_times(double* t5) const;
    void set_typo_cache(bool on);
    void set_typo_ins(const char* s);   // 試験用: 1 打の抜けで入れる字 (12/06)   // 試験用: 打ち間違いの窓の控えを使うか (既定は使う。12/06)
    bool save_index(const std::filesystem::path& path) const;
    // 索引を外す前に呼ぶ (裏で学ぶエンジンを開くときに使わないように)
    void forget_index() { idx_ = nullptr; idx_size_ = 0; }

    // ctx = 左の文脈 (確定済みの文)、kana = 読み
    Conversion convert(const u16& ctx, const u16& kana, int max);
    // 後ろの文脈 (カーソルの後ろ・後で打った文)。直後の 1 回の convert にだけ効く。has_right_ctx = モデルが使えるか
    void set_right_ctx(const u16& text);
    // 打ったキーの並びと、読みの i 字目がキーの何打目までで決まったか (英字の語・ローマ字の打ち間違いの直しに使う)。直後の 1 回の convert にだけ効く
    void set_keys(const u16& keys, const std::vector<int32_t>& span_end, size_t reading_len);
    // 読みの打ち直し (キー配列の打ち間違い: 物理キーの 1 打を直して同じ配列で読みにしたもの)。直後の 1 回の convert にだけ効き、
    // 打ち間違いの直しをローマ字の打ち直しの代わりにこれで作る (空でも、ローマ字の打ち直しを止める)
    void set_alt_readings(const std::vector<u16>& alts, size_t reading_len);
    bool has_right_ctx() const;
    // 提案を候補に混ぜず Conversion::sugg に分けて出すか (設定「提案を分けて表示する」)
    void set_suggest(bool on);
    // ローマ字の打ち間違いの直し (既定オン)。bias = 打ち間違いの辺の点数から引く値 (0 = 学習どおり、大きいほど控えめ。typo_bias_of)
    void set_typo(bool on, float bias = 0.f);
    void set_latin(bool on);   // 英字の打ち分け (既定オン)
    void set_latin_mid2(bool on) { mid2_ = on; }   // M5 の世代のモデル: 英字の語の後ろのキーを読み直す辺 (次の open で効く)
    // M5 の個人化 (版 6 のモデルのときだけ効く)。書き方の対の表 (TSV)・表記ごとの使う人の印
    bool personal() const;
    void set_variants(const std::string& tsv_utf8);
    void set_marks(const std::vector<std::pair<u16, int>>& marks);
    // 個人の学習の印・書き方の癖を入れずに変換する (未知語の既知判定用。HarmonyOS の canProduce と同じ)
    Conversion convert_plain(const u16& ctx, const u16& kana, int max);
    // 書き方の癖 (style.h): 文の種類の判定器・書き方の記録。オフのときは 1 位を入れ替えない
    bool set_register(const std::string& bin) { return style_.set_register(bin); }
    void set_style_counts(const std::unordered_map<u16, StyleModel::Count>& counts) { style_.set_counts(counts); }
    void set_restyle(bool on) { restyle_ = on; }
    std::array<float, 2> style_weight(const u16& ctx) const { return style_.weight_of(ctx); }
    bool is_variant(const u16& surface) const;
    bool same_variant_group(const u16& a, const u16& b) const;
    // 直前の変換で、打ち間違いの直しの道の直した所 (読みの区間の (始め, 終わり))
    std::vector<std::pair<int, int>> typo_spans() const;
    // 確定した文 (読み, 表記) の中の、書き方の対の表にある語 (書き方の記録に数える)
    std::vector<u16> path_variants(const u16& reading, const u16& text) const;
    // 確定した文になる経路のうちコストのいちばん低いものの語 (読み・表記・品詞)。経路が無ければ空
    std::vector<Word> path_pos(const u16& reading, const u16& text) const;
    // 読みがちょうど reading の辞書の語 (よく使う順)
    std::vector<u16> words_of(const u16& reading, int max) const;
    u16 latin_word(const u16& key) const;
    std::vector<u16> readings_of(const u16& text) const;   // 表記の読みの候補を辞書から推し量る (再変換)。先頭がいちばん安い道。読めない漢字があれば空
    bool has_word(const u16& reading, const u16& surface) const;   // 読み・表記の語が辞書にあるか   // 綴り (小文字) の辞書の英字の語の表記 (無ければ空)
    // 予測: 読みが prefix で始まる辞書の語
    std::vector<u16> complete(const u16& prefix, int max, int max_extra = 6);
    // ユーザー辞書の語を網に入れ直す (前の分は消す)
    int set_user_words(const std::vector<UserDict::Form>& forms, int bonus = 800);
    // AI学習 (設定、既定オフ): 確定した文から、変換の点に上乗せする小さいモデルを育てる (engine.h の kkc_romance_*)。
    // path = 育てた中身の保存先 (空ならオフ)。ほかの窓 (別のプロセス) が書き換えたら、次に使うときに読み直す。
    // オンにしたとき、まだ学んでいない確定した文の記録 (recent_learn.tsv) があれば、裏でまとめて学ぶ
    void set_ai_learn(const std::filesystem::path& path);
    // 確定した文 (左の文脈 ctx・読み・表記) から 1 歩学ぶ。返り値 = 学ぶ前の損失 (学ばなかったら負)。オフなら何もしない
    float ai_learn(const u16& ctx, const u16& reading, const u16& text);
    const std::filesystem::path& ai_file() const { return ai_path_; }   // 今のモデルの保存先 (試験用)
    bool ai_busy() const { return ai_busy_; }   // 記録からまとめて学んでいる最中
    void ai_wait();                             // まとめて学ぶのが終わるまで待つ (試験用)
    int ai_bulk_learned() const { return ai_bulk_learned_; }   // 最後にまとめて学んだ件数

private:
    void ai_sync();   // 保存した中身がほかで書き換わった・消されたら合わせる
    void ai_save();
    void ai_start_bulk();
    void ai_stop_bulk();
    // 返り値 false = 読みが長すぎる
    bool convert_once(const u16& ctx, const u16& kana, int max, Conversion& out);

    kkc_engine* e_ = nullptr;
    std::vector<UserDict::Form> user_;   // 最後に入れたユーザー辞書の語 (モデルを替えて開き直したときに入れ直す)
    int user_bonus_ = 800;
    bool suggest_ = true;
    bool latin_ = true;
    bool mid2_ = false;
    bool typo_ = true;
    float typo_bias_ = 0.f;
    std::string variants_;   // モデルを替えて開き直したときに入れ直す
    std::vector<std::pair<u16, int>> marks_;   // 最後に入れた学習の印 (convert_plain で外して戻す)
    void apply_marks(const std::vector<std::pair<u16, int>>& marks);
    StyleModel style_;
    bool restyle_ = false;
    std::filesystem::path ai_base_;   // 渡された保存先 (…/ai_learn.bin)
    std::filesystem::path ai_path_;   // 今のモデルの保存先 (…/ai_learn_<モデルの印>.bin。2026-11-06)
    std::filesystem::file_time_type ai_seen_{};   // 最後に読んだか書いたときの保存先の時刻 (無ければ既定値)
    bool ai_ready_ = false;   // 今のエンジンに ai_path_ のオン・オフを入れた
    long long ai_until_ = 0, ai_bytes_ = 0;   // 保存した中身が学んだ記録の時刻・そのときの記録の大きさ
    std::thread ai_bulk_;
    std::atomic<bool> ai_stop_{false}, ai_busy_{false};
    std::atomic<int> ai_bulk_learned_{0};
    const void* lex_ = nullptr;     // 開いた辞書とモデル (裏で学ぶエンジンを開く)
    size_t lex_size_ = 0;
    const void* model_ = nullptr;
    size_t model_size_ = 0;
    const void* idx_ = nullptr;     // 辞書の索引 (無ければ nullptr)
    size_t idx_size_ = 0;
};

// 語をつないで差別語になった候補か (HarmonyOS 版 AiConverter.SLURS と同じ)
bool is_slur(const u16& s);

// 1 位の候補の語を文節にまとめる (付属語は前の語に、接頭の後ろの語はその接頭に、続く英数字はひとまとまりに)
std::vector<Phrase> group_phrases(const std::vector<Word>& words);

}  // namespace shunti
