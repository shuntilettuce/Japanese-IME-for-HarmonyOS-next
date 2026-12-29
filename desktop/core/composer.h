// PC 版の入力の状態と操作 (Windows の TSF・Linux の Fcitx5 から同じものを使う)。
//
// ハードウェアキーボードで打つ PC の IME の決まり (MS-IME・Google 日本語入力と同じ操作):
//   ローマ字で打つ → 空白 (変換キー) で AI 変換 → 文節ごとに直す (←→ で文節を選び、Shift+←→ で伸び縮み、
//   空白・↓ で候補を選ぶ) → Enter で確定。F6〜F10 でひらがな・カタカナ・半角カナ・全角英数・半角英数。
//   無変換キーは押すたびに カタカナ → 半角カタカナ → ひらがな。
// 変換は文全体を一度にモデルに通し (左の文脈 = 入力欄のカーソルの左)、その 1 位を品詞で文節に分ける。
// 文節の候補は、その文節の自立語を、左の文節までを文脈にして変換し、付属語をつないだもの。
// 学習は、変換のあとで自分で選び直した文節だけを覚える (手を入れなかった文節は、文脈で決まる AI の結果に任せる)。
//
// スマホ版 (Android・HarmonyOS) と同じ動き:
//   打っている間も AI 変換を回し、候補の窓に出しておく (↓・Tab で選び始める)。
//   リアルタイム確定: 長く打つと、前の方で 2 回続けて同じ変換になった所 (または句読点の後ろ) までを確定する
//   (末尾の KEEP 字は残す)。確定した分は文脈としてモデルに渡すので、後ろの変換の質は落ちない。
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "converter.h"
#include "unknown_words.h"
#include "flow.h"
#include "homophones.h"
#include "rephrase.h"
#include "romaji.h"
#include "store.h"
#include "text.h"

namespace shunti {

enum class Key {
    Char, Space, Enter, Backspace, Delete, Escape, Left, Right, Up, Down, Home, End, Tab, PageUp, PageDown,
    F6, F7, F8, F9, F10, Henkan, Muhenkan, Eisu,
    CommitSeg,   // 部分確定 (キーではなく機能。ショートカットキーから来る)
};

struct KeyEvent {
    Key key = Key::Char;
    char16_t ch = 0;     // Key::Char のときの字 (キーボードの配列に従って打たれた字)
    bool shift = false, ctrl = false, alt = false;
    bool raw = false;    // かなにせず打ったまま入れる (テンキー)
};

enum class SpanKind { Input, Converted, Focused, Corrected };   // Corrected = ライブ変換で打ち間違いを直した所
struct Span { int start, len; SpanKind kind; };

// 入力中の文字の見せ方と候補の窓
struct View {
    u16 text;
    std::vector<Span> spans;
    // 打ったままの読み (入力中はいつも)。typed_fixed = 打ち間違いを直した変換を見せている
    u16 typed;
    bool typed_fixed = false;
    std::vector<bool> typed_mark;
    std::vector<float> typed_heat;   // typed の字ごとの熱 (ライブ変換で表記・区切りが変わった回数を、時間で冷ましたもの。12/15)   // typed の字ごとに、打ち間違いの直しで直した字か
    int caret = 0;
    int anchor = 0;               // 候補の窓をこの字の下に出す
    bool cand_open = false;
    std::vector<u16> cands;
    std::vector<u16> cand_notes;  // 候補ごとに右に薄く添える種類 (もしかして・絵文字・日付 …。空なら無し)
    std::vector<bool> cand_inferred;   // 候補ごとに、推し量った読みで覚えた表記か (小さな点で示す)
    int cand_sel = -1;            // 選んでいる候補 (-1 = まだ選んでいない。打っている間の候補)
    u16 notice;                   // 新語追加の確認の本文 (候補の窓の下か、カーソルの近くに出す)
    uint32_t notice_id = 0;       // 知らせが新しくなったときだけ出すための番号
    u16 notice_reading;           // 確認中の新語の読み (編集の初期値)
    u16 notice_surface;           // 確認中の新語の表記 (編集の初期値)
    // 提案 (打っている間だけ。候補の窓の上の行に出す)。sugg = 見せる形、sugg_text = 確定する文 (固定した前の方込み)
    std::vector<u16> sugg, sugg_text;
    std::vector<int> sugg_kinds;
    int sugg_sel = -1;            // 提案の列で選んでいるもの (-1 = 提案の列に入っていない)
    // 文の流れの続き (確定した後、何も打っていないときだけ。Tab で 1 つ目を入れる)
    std::vector<u16> post;
    // 候補の木 (変換中だけ。候補の窓の上の帯)。tree_rs〜tree_re = 選んでいる文節の読みの区間 (木の読みの位置)
    std::vector<TreeNode> tree;
    int tree_rs = -1, tree_re = -1;
    int cand_short = 0;
    std::vector<float> cand_scores;   // 候補ごとの木の強さ (-1 = 分からない)
    int cand_fork = -1;               // 別の区切りの候補の番号 (-1 = 無し)           // 候補の木: 選ぶ位置が cand_short 未満のあいだは先頭の cand_short 個だけ出す (0 = 全部)
};

// 入力の記録 (デバッグ用のビルドだけが受け取って書く。HarmonyOS 版 InputLog.ets と同じ種別とキー)。
//   commit = 変換して確定 (r 読み・s 表記・c 候補・i 選んだ番号・b 左の文脈・g 文節)
//   bseg   = 文節を選び直した (r・s・c・i)
//   auto   = リアルタイム確定で前の方を確定した (r・s・c = そのときの変換の候補・b)
//   raw    = かなのまま確定した / cancel = 変換をやめてかなに戻した (s = 出ていた変換) / clear = 入力を捨てた
struct LogEvent {
    const char* kind = "";
    u16 reading, surface, ctx;
    std::vector<u16> cands;
    int index = -1;
    std::vector<u16> segs;      // 文節の表記 (commit のとき)
    std::string extra;          // x (補足)
};

struct ComposerOptions {
    bool live = true;          // 打っている間も AI 変換して候補の窓に出す
    bool live_commit = true;   // 長い入力の前の方を固定する (保留: 入力欄には確定せず、変換した形で見せて文節で直せる)
    bool live_display = false; // ライブ変換: 入力中の文字を、空白を押す前から AI の 1 位で見せる (Enter でそのまま確定)
    bool live_wait = false;    // ライブ変換を打つ手が止まってから行う (チラつきを抑える。flush_live を呼ぶ側がタイマーを持つ)
    bool always_cands = true;  // 変換中は候補の窓をいつも出す
    bool cand_tree = false;     // 変換中は候補の窓の上に候補の木 (文節の強さ・つながり・迷う区切り) を出す
    bool follow = true;         // 文節を選び直したら、後ろのまだ選んでいない文節を新しい左の文脈で変換し直す
    bool space_fullwidth = true;   // 何も打っていないときの空白を全角に (Shift で逆)
    // 空白キーで変換しない (ユーザー 2026-10-23「半角全角キーを押さなくていい IME」): 打っている間の空白は空白として読みに入れ、
    // 変換は途切れない (git push・今日は いい天気)。変換はライブ変換で見せ、文節に分ける変換は変換キーか Shift+空白。
    // 空白の幅は前後の字で決める (前後どちらかが半角の英数字なら半角、両側とも全角なら全角。settle_spaces)
    bool space_literal = false;
    bool punct_commit = false;  // 句読点で確定: 読みの終わりに 、。！？ を打ったら、句読点を添えて見えている形で確定する
    bool typo_keys = true;      // 物理キーの打ち直しで打ち間違いを直す (配列なしの QWERTY のローマ字も。2026-11-15)
    bool caps_alpha = false;    // 大文字で打ち始めたら、そこから英字のまま (オフ = 既定: 大文字の字だけ英字で、小文字はローマ字に戻る。英字は変換が判断する。2026-11-11)
    int punct = 0;                 // 句読点: 0 = 、。 1 = ，． 2 = 、． 3 = ，。
    bool digits_fullwidth = false; // 数字を全角で入れる
    u16 half_symbols;              // 半角で入れる記号 (詳細設定)
    int numpad = 0;                // テンキー: 0 = 半角、1 = 数字の設定に合わせる、2 = 全角、3 = 直接入力 (打っていないときは半角で即確定)
    bool private_mode = false;     // 学習・文の流れ・提案の学習を残さない
    bool learn_log = false;        // 確定した文を手元に残す (設定で同意した人だけ)
    bool secure_field = false;     // パスワードの欄 (確定した文を残さない)
    size_t ctx_max = 40;           // 左の文脈 (確定した文) をモデルに見せる字数 (詳細設定「文脈を読む字数」の左)
    bool rephrase = true;          // 言い換え: 変換中の文節の候補の最後に、自立語を類義語に替えたものを足す (2026-11-28)
    bool proofread = true;         // 校正: 打っている間の候補に、二重敬語・慣用句の誤り・重言を直した文を足す (2026-11-28)
    size_t rctx_max = 80;          // 後ろの文脈 (固定した前の方を直すときの、後で打った文) の字数
    bool infer_readings = true;    // 読みを推し量って覚える (消した読み・消した文の続きから推し量る)
    bool learn_unknown_words = true;   // 未知語を覚える (組み立てた未知語・推し量った読み・新語追加・準候補)
};

class Composer {
public:
    static inline int PAGE = 9;         // 候補の窓の 1 ページの数 (1〜9 で選ぶ。詳細設定で 5〜9)
    static constexpr size_t KEEP = 8;        // 前の方を固定するとき、固定せずに残す末尾の字数の最小 (スマホ版と同じ)
    static constexpr size_t KEEP_MAX = 32;   // 速い PC で残す字数の上限 (モデルが学んだ読みの長さ)

    Composer(Converter* conv, Learning* learning, UserDict* dict, std::filesystem::path unknown_words = {});

    ComposerOptions options;
    // 入力の記録を受け取る (空なら何もしない。リリース用のビルドでは空のまま)
    std::function<void(const LogEvent&)> on_log;
    // キー配列の打ち間違いの直し (2026-11-15)。呼ぶ側 (text_service) が、今の読みを打った打鍵の単位ごとの出した字 (orig) と、
    // そのうち 1 か所を直した並び (alts、Layout::typo_variants) を返す。letters = 字をローマ字に流す配列 (false = かなのまま)。
    // 返せない (配列を使っていない・記録が合わない) ときは false で、今までどおりローマ字の打ち直しで直す
    struct LayoutTypo {
        std::vector<u16> orig;
        std::vector<std::vector<u16>> alts;
        bool letters = true;
        bool qwerty = false;   // 配列を使っていない: 打ったキーの並びを QWERTY のローマ字の単位にする (組み立てが作る)
    };
    std::function<bool(LayoutTypo&)> layout_typo;
    const u16& raw_keys() const { return raw_; }    // 打ったキーの並び (ローマ字の配列で、読み替えないキーを打ったとき)
    bool raw_keys_valid() const { return raw_valid_; }

    // 入力欄のカーソルの左の文 (変換の文脈)。読めない入力欄では空を返してよい (そのときはこれまでに確定した文を使う)
    // M5: 書き方の記録と、入力しているアプリ (実行ファイル名など。書き方をアプリごとに数える)
    void set_style_log(StyleLog* s) { style_ = s; }
    // 言い換えと校正の表 (rephrase.h)。無ければ使わない
    void set_rephrase(const Synonyms* syn, const Proofreader* proof) { syn_ = syn; proof_ = proof; }
    void set_homophones(const Homophones* h) { homo_ = h; }   // 取り違えやすい同じ読みの語の表 (kkc_homophones.tsv)
    void set_app(const std::string& app) { app_ = app; }
    void set_context_provider(std::function<u16()> f) { context_ = std::move(f); }
    // 入力欄が変わったとき: これまでに確定した文 (文脈の代わり) を忘れる
    void reset_history();
    // 確定の取り消し (Ctrl+Backspace、Google 日本語入力と同じ): 確定した直後だけ、その (表記, 読み)。無ければ表記が空
    const std::pair<u16, u16>& undoable() const { return last_commit_; }
    // 確定の取り消し: 入力欄から表記を消したあとで呼ぶ。読みに戻して変換し直す (変換中にする)
    bool undo_commit();
    // 選んだ英字 (日本語をローマ字で打ったもの) の読み。ローマ字として読めなければ空
    u16 romaji_reading(const u16& text) const;
    // 再変換: 文を読みに戻せるか (読みが分からなければ空)。かなだけの文はそのまま、漢字まじりはこれまで確定した記録、
    // 無ければユーザー辞書と変換の辞書から推し量る
    u16 reading_of(const u16& text) const;
    // 再変換を始める (読みを入れて変換した状態にする)。始めたら true。original = 置き換えた元の文 (Esc で戻す)。
    // keep_original = 漢字のある元の文なら、元の表記のまま見せて候補の先頭にする
    bool start_reconvert(const u16& reading, const u16& original = u16(), bool keep_original = true);
    // ローマ字の表に足す (詳細設定の「ローマ字の表」)
    void add_romaji(const u16& key, const u16& kana) { romaji_.add_pair(key, kana); }
    void reset_romaji() { romaji_ = Romaji(); }   // 足した綴りを外して元の表に
    void set_romaji_extended(bool on) { romaji_.set_extended(on); }
    void clear_romaji_table() { romaji_.clear_table(); }   // 元の表を空に (gACT10。Romaji::clear_table)   // 拡張ローマ字 (AZIK など。Romaji::set_extended)
    void clear_recent() { recent_.clear(); reading_memo_ = {}; }      // 再変換のために覚えた (表記, 読み) を消す (プライベートにしたとき)
    // 文の流れの予測 (無ければ使わない)。確定した文字を覚え、確定の後に続きを view().post に出す
    SentenceFlow* flow = nullptr;
    // 何も打っていないときに、こちらで扱わずアプリへ渡したキー (Backspace・Enter・矢印など)。文の流れに知らせる
    void passthrough(const KeyEvent& ev);

    // このキーをこちらで扱うか (状態は変えない。TSF の OnTestKeyDown 用)
    bool will_handle(const KeyEvent& ev) const;
    static bool will_handle_for(int state, bool post_empty, const KeyEvent& ev);
    int state_code() const { return int(state_); }   // 0 = 何も打っていない、1 = 入力中、2 = 変換中 (別のプロセスに写すため)
    // キーを扱う。扱ったら true。確定する文は take_commit で、入力中の見せ方は view で受け取る
    bool press(const KeyEvent& ev);
    u16 take_commit() { u16 c; c.swap(commit_); return c; }
    const View& view() const { return view_; }
    // 固定せずに AI 変換に渡す末尾の字数 (calibrate で決めた値。テスト・記録用)
    size_t keep() const { return keep_; }
    void set_keep(size_t n) { keep_ = n; calibrated_ = true; }
    bool calibrated() const { return calibrated_; }
    // 遅さの計測 (12/06): 打っている間の変換の段階ごとの時間 (ms) を渡す。PC 版のデバッグ用のビルドだけが受ける
    std::function<void(const char*, double)> perf_hook;
    // 未知語学習の記録 (デバッグ用のビルドだけ)。what = 何をしたか、extra = 補足
    using UnkTraceFn = std::function<void(const char* what, const u16& reading, const u16& surface, const std::string& extra)>;
    UnkTraceFn unk_trace;
    void set_unk_trace(UnkTraceFn f) {
        unk_trace = std::move(f);
        unknown_.trace = unk_trace ? UnknownWordLearner::TraceFn([this](const char* what, const u16& r, const u16& s, const std::string& extra) {
            if (unk_trace) unk_trace(what, r, s, extra);
        }) : UnknownWordLearner::TraceFn();
    }
    bool composing() const { return state_ != State::Idle; }
    bool converting() const { return state_ == State::Convert; }
    bool pending_unconverted() const {
        return state_ == State::Input && frozen_.empty() && restore_.empty() && (!kana_.empty() || !romaji_.pending().empty());
    }
    // かなを直接入れる (かな入力の配列: JIS かな・NICOLA・薙刀式)。゛ ゜ は前のかなに合わせる (か + ゛ -> が)
    void type_kana(const u16& s);

    // 候補の窓の index 番目をマウスで選んだ
    void select_candidate(int index);
    // 新語追加の確認: そのまま覚える / 編集した (読み, 表記) で覚える / 覚えずに捨てる
    bool confirm_inferred();
    bool edit_inferred(const u16& reading, const u16& surface);
    void cancel_inferred();
    // 提案の index 番目を選んだ (マウス、または Shift+Enter で 0 番目)。打ったとおりの変換ではないので学習しない
    void select_suggestion(int index);
    // 文の流れの続き (view().post) の index 番目を入れた (マウス)
    void select_post(int index);
    // 入力中のものをいま見えているまま確定する (入力欄を離れたときなど)。確定した文は take_commit で
    void finish();
    // 入力中のものを捨てる
    void cancel();
    bool live_waiting() const { return live_pending_; }   // 手が止まるのを待っている変換がある
    bool flush_live();                                    // 待っていた変換を行う。行ったら true

private:
    enum class State { Idle, Input, Convert };
    std::vector<u16> post_;   // 文の流れの続き (view().post)
    // 1 位の語の並び (p の分を at から取り、at を進める)
    static std::vector<Word> take_words(const std::vector<Word>& words, size_t& at, const Phrase& p);
    struct Seg {
        u16 reading, surface;
        u16 tail_r, tail_s;      // 付属語の読みと表記 (候補は自立語だけを変換して、これをつなぐ)
        std::vector<u16> cands;
        bool loaded = false;
        int sel = 0;
        bool changed = false;    // 変換のあとで選び直した (確定したときに学習する)
        int limit = 0;           // 読み込んだ候補の数の上限 (最後のページに来たら増やして続きを読む)
        int tree_k = 0;          // 候補の木: 先頭の木の候補の数 (窓は選ぶ位置がこれ未満のあいだこれだけ出す)
        std::vector<float> scores;   // 候補の木の強さ (cands と同じ並び。分からなければ -1)
        // 候補の木の二股: cands[fork_idx] = 別の区切りの文 (区間の頭の文節だけが持つ)。選ぶと区間の文節を 1 つにまとめ、
        // 離れると元に戻す (merged = まとめた後ろの文節、own_* = まとめる前の自分の読みと付属語)
        int fork_idx = -1;
        std::vector<Seg> merged;
        u16 own_reading, own_tail_r, own_tail_s;
        std::vector<Word> words;  // この文節の語 (変換した直後のもの)。固定した所との境目をつなぎ直すときに使う
        std::vector<u16> rephr;   // 候補のうち言い換え (右に「言い換え」と添える・学習しない)
        // この文節の候補に入れた提案・日付 (focus のとき global に写す。選んでも学習しない)
        std::vector<u16> sugg, sugg_typo, sugg_set, date_cands, quasi;
        std::vector<int> sugg_kinds;
        std::vector<std::pair<u16, u16>> proof_notes;
        u16 typo_top;
    };

    void start_input();
    void insert(const u16& t);
    void flush_romaji();
    void type_char(char16_t c, bool raw = false);
    bool press_input(const KeyEvent& ev);
    bool press_convert(const KeyEvent& ev);
    void sync_user_dict();
    void sync_personal();
    void convert_all();
    void enter_single(const u16& surface, std::vector<u16> cands, int sel);
    std::vector<Word> split_compounds(const std::vector<Word>& words) const;
    std::vector<Seg> convert_phrases(const u16& ctx, const u16& reading, std::vector<u16>* whole);
    u16 left_context(size_t seg) const;
    void drop_hidden(const u16& reading, Conversion& c);
    void fix_homophones(const u16& ctx, Conversion& c);
    void replace_hidden(size_t from);   // 消した候補が 1 位の文節を次の候補に替える
    void load_cands(size_t i);
    void load_more(size_t i);   // 最後のページに来た: 候補の続き (変換の上位をもっと + その読みの辞書の語を全部) を足す
    void resize_focus(int delta);
    bool fork_merge(size_t i);     // 候補の木の二股: 文節 i から区間の終わりまでを 1 つにまとめる
    void fork_unmerge(size_t i);   // まとめたのを元の文節に戻す
    static void drop_cand(Seg& s, size_t at);   // 候補を 1 つ外す (候補の木の数・強さ・二股の位置も合わせる)
    bool has_latin_word(const u16& raw) const;
    void simulate_raw(u16& sim, std::vector<int32_t>& span) const;
    u16 live_key_now() const;
    bool delete_last_char();   // 読みの最後の 1 字を消してキーの並びもその字の分縮める (Backspace)
    bool undo_last_key();   // 最後に打ったキーを抜いてローマ字を打ち直す (Backspace)   // 打ったキーを Romaji に通し直した読みと字ごとのキーの数   // 打ったキーの中に英字の語 (大文字の混ざる辞書の語・ユーザーの語) の綴りがあるか
    void follow_after(size_t i);   // 選び直した文節の後ろを、新しい左の文脈で変換し直す
    void transform(Key f);
    u16 alpha_source(const u16& reading) const;
    void back_to_input();
    void show_original(const u16& reading, const u16& original);   // 再変換の始まりを元の表記にする
    bool cancel_reconvert();
    void after_pick(int old);
    bool quiet() const { return options.private_mode || options.secure_field; }   // 打った文を何も残さない
    std::vector<u16> abbrev_words(const u16& reading) const;
    bool is_completion(const u16& reading, const u16& surface) const;
    void commit_all();
    void commit_front(size_t n);   // 部分確定: 先頭の n 個の文節だけ確定し、残りは変換中のまま続ける
    void commit_text(const u16& t);
    void to_idle();
    void log(LogEvent e);
    void update_live();
    bool live_commit(const Conversion& c);
    bool writable(const u16& reading, const u16& surface) const;
    void commit_shown();
    void commit_at_punct();
    char16_t punct_char(char16_t c) const;
    char16_t punct_after_digit(char16_t c, const u16& before) const;
    bool line_head_ = true;   // 入力を行の先頭で始めた (番号の 1. を半角のままにする)
    bool unknown_eligible(const u16& reading, const u16& surface) const;
    void unknown_observe_segment(const u16& reading, const u16& surface);
    void unknown_observe_frozen();
    void unknown_observe_tail(const u16& reading, const u16& surface);
    void unknown_save();
    void unknown_end_run();
    void unknown_abandon_run();
    void unknown_sync();
    void unknown_note_commit();
    void unknown_note_abandoned();
    void unknown_note_deleted_tail();
    void clear_notice();
    void dismiss_inferred();
    bool unknown_known(const u16& reading, const u16& surface);
    size_t froze_r_ = 0, froze_s_ = 0;   // 直前の live_commit で固定した読みの長さ・1 位の表記の長さ
    bool tail_after_freeze(Conversion& c) const;   // 固定した後の残りを、固定前の変換の後ろから作る (変換し直さない)
    u16 frozen_reading() const;
    u16 frozen_surface() const;
    u16 conv_ctx() const;
    void prime_keys(const u16& reading);
    void prime_alts(const u16& reading);   // キー配列の打ち間違いの直し (layout_typo) の読みの打ち直しを変換に渡す   // 打ったキーの並びを変換に渡す (読みが打ったキーから作れるときだけ)
    bool unfreeze_last();
    void calibrate();
    bool live_shown() const;
    bool live_stale() const;
    void after_input(bool typed);
    void rebuild_view();

    Converter* conv_;
    Learning* learning_;
    UnknownWordLearner unknown_;
    UserDict* dict_;
    std::function<u16()> context_;

    State state_ = State::Idle;
    u16 ctx_;          // 左の文脈 (入力を始めたときのカーソルの左 + その後にリアルタイム確定した分)
    u16 history_;      // これまでに確定した文 (入力欄の文が読めないときの文脈)
    std::vector<Learning::Undo> new_learn_, last_learn_;   // 確定で覚えたことの控え (確定の取り消しで戻す)
    std::vector<std::pair<u16, std::array<float, 2>>> last_style_;
    std::pair<u16, u16> last_commit_;   // 直前の確定 (表記, 読み)。確定の取り消しのため (次のキーで忘れる)
    // 確定した直後に全部消して、10 秒以内に同じ読みで別の表記を確定したら、前の表記は間違いだった (ユーザー 2026-11-06。
    // 入力ログで 23 件中 22 件が 10 秒以内)。同じ表記を打ち直したときは何もしない
    struct Retype { u16 reading, surface, left; int chars = 0; bool erased = false; std::chrono::steady_clock::time_point at; } retype_;
    std::vector<std::pair<u16, u16>> recent_;   // 最近確定した (表記, 読み)。再変換で読みに戻すため (200 件まで)
    mutable std::pair<u16, u16> reading_memo_;  // 直前に推し量った (表記, 読み)
    u16 commit_;
    View view_;

    // 入力 (かな)
    u16 kana_;
    u16 composing_watermark_;
    size_t caret_ = 0;
    Romaji romaji_;
    u16 raw_;               // 打ったキーそのまま (英字に戻すとき用。途中を直したら使えない)
    bool raw_valid_ = true;
    bool alpha_run_ = false;   // 大文字で始めた英字の続き (かなにしない)

    // 打っている間の変換
    u16 live_key_;                       // live_cands_ を作ったときの文脈と読み
    u16 live_read_;                      // live_top_ を作ったときの読み (待っている間はここまでを変換した形で見せる)
    bool live_pending_ = false;
    std::vector<u16> live_cands_;
    std::vector<u16> live_quasi_;
    std::vector<std::vector<TreeWord>> live_paths_;   // 打っている間の変換の経路 (kana_ の全体を変換したときだけ)
    std::vector<u16> live_sugg_;          // 提案 (Conversion::sugg。打っている間の変換のもの)
    std::vector<int> live_sugg_kinds_;
    u16 typo_top_;
    std::vector<std::pair<int, int>> typo_spans_;   // 直した所の読みの区間 (kana_ の位置。打った綴りの帯で直したキーだけ色を変える)
    std::vector<u16> live_pred_;          // 打っている間の候補に足した予測 (読みの続く語)。Tab はここから選ぶ
    u16 live_phrase_;                     // 打っている間の候補の先頭に足した決まり文句
    u16 restore_;                         // 再変換で置き換えた元の文
    std::vector<u16> after_emoji_;        // 1 位の文の語に当たる絵文字・顔文字 (確定の後の続き Tab の窓に)                        // 1 位にした打ち間違いの直し (“ ” で囲んで見せる)
    std::vector<u16> sugg_typo_;          // そのうち打ち間違いの直し (“ ” で囲んで見せる)
    u16 sugg_note(const u16& x) const;   // 候補の右に添える種類 (もしかして・絵文字 …)
    const Synonyms* syn_ = nullptr;
    const Proofreader* proof_ = nullptr;
    const Homophones* homo_ = nullptr;
    std::vector<std::pair<u16, u16>> proof_notes_;   // 校正の候補と理由 (打っている間の候補)
    std::vector<u16> sugg_set_;           // 候補に混ぜた提案 (✦ を付けて見せる・学習しない)
    std::vector<u16> date_cands_;         // 日付・時刻の候補 (学習しない。sugg_note で日付と添える)
    void confirm_learned(const u16& reading, const u16& surface, const u16& left, int lid = -1,
                         const std::vector<u16>* extra_sugg = nullptr);   // 選び直さずに確定した表記を学習に足す
    u16 confirm_frozen();   // 固定した文節も数える。返り値はその後ろの左の文脈
    void apply_learned_words(Conversion& c, const u16& ctx);         // 文の語を学習で置き換える (Conversion は変換の結果)
    void learn_picked_words(const u16& picked);                      // 打っている間の候補を選んだ: 1 位と違う語を数える
    void confirm_live(const u16& top);                              // ライブ変換の確定: 文全体と文節を学習に足す
    void add_datetime(const u16& reading, std::vector<u16>& list, const u16& suffix = u16(), bool mark_existing = false);
    void stow_sugg(Seg& s);
    void activate_sugg(const Seg& s);
    void clear_sugg();
    void sort_sugg_flow();
    void mix_sugg_cands(const u16& reading, std::vector<u16>& cands);
    void add_proof_fixes(std::vector<u16>& cands);
    void append_seg_sugg(const Conversion& c, const u16& suffix, bool clear_first);
    void add_latin_hint(const u16& reading, const u16& typed, const u16& suffix, std::vector<u16>& cands,
                        std::vector<u16>& fixed_extras, bool keep_first);
    int sugg_focus_ = -1;                 // 提案の列で選んでいるもの (Shift+↓ / Shift+Tab で入る。-1 = 入っていない)
    u16 live_top_;                       // 打っている間の変換そのものの 1 位 (予測・決まり文句を足す前)。ライブ変換で見せる
    std::map<size_t, u16> prev_segs_;    // 前回の 1 位の (語の区切りの読みの位置 -> そこまでの表記)
    // 固定した前の方 (保留)。入力欄には確定せず、変換した形で入力中の頭に見せる。変換 (空白) すると頭の文節になり、選び直せる。
    // 変換するのは残りの kana_ だけ (文脈は ctx_ + 固定した表記)。長い文でも変換が重くならず、モデルの読みの長さにも収まる
    std::vector<Seg> frozen_;
    // 固定せずに AI 変換に渡す末尾の字数。最初に打ったときに変換の速さを測って決める (calibrate): 速い PC ほど長く渡す
    size_t keep_ = KEEP;
    bool calibrated_ = false;

    // 変換
    std::vector<Seg> segs_;
    std::vector<std::pair<u16, u16>> base_;   // 空白で変換した直後の文節 (読み, 表記)。選び直しを元に戻したら後ろも元に (follow_after)
    std::vector<u16> whole_;   // 文全体の候補 (文節が 1 つのとき、その候補に使う)
    std::vector<u16> first_cands_;   // 変換したときの文全体の候補 (記録用)
    std::vector<TreeNode> tree_;     // 直前のスペースの変換の候補の木 (convert_phrases が最後の変換のものを入れる)
    std::vector<TreeNode> last_tree_;
    uint64_t learn_version_ = 0;     // 変換の網に入れた学習の版 (sync_user_dict)
    StyleLog* style_ = nullptr;      // M5: 書き方の記録 (無ければ数えない)
    std::string app_;                // 入力しているアプリ (書き方の記録をアプリごとに分ける)
    u16 notice_;                     // 推し量って覚えたときの知らせの文言 (View に写す)
    uint32_t notice_id_ = 0;
    uint64_t marks_learn_ = 0, marks_style_ = 0;   // 変換に渡した印の元の版
    std::string marks_app_;
    bool marks_on_ = false;
    int tree_off_ = 0;               // 木の読みの位置 0 が kana_ のどこか (固定した前の方の読みの長さ)
    // ふりがなの熱 (12/15): ライブ変換の 1 位の語が、前の変換から表記か区切りが変わった読みの字に熱を足す。打つたびに冷ます
    std::vector<float> heat_;
    std::vector<Word> heat_prev_;
    int heat_quiet_ = 0;   // Backspace の後、この回数の変換は熱を足さない (打ち間違いの打ち直しで変換が変わるのは迷いではない)
    void heat_update(const Conversion& c);
    std::vector<Word> live_words_;   // 直前の打っている間の変換の 1 位の語の区切り (固定オフのとき、前の方を使い回す)
    std::vector<int> pred_tab_;      // Tab で予測の候補に入ったとき、候補の中の予測の位置 (Tab はこの中だけを回る)
    std::string first_via_;          // どうやって変換を始めたか (space・live・fkey。記録用)
    size_t focus_ = 0;
    bool cand_open_ = false;
    uint32_t dict_version_ = 0;   // 変換の網に入れたユーザー辞書の版
    Key last_f_ = Key::Char;      // 続けて押した F9・F10・無変換 (押すたびに形を回す)
    int f_cycle_ = 0;
};

// 読み reading とその表記 surf で、挨拶の「今日は」をかな書きに直す (きょうは を打っていないときだけ。スマホ版と同じ)
u16 greeting_fix(const u16& reading, const u16& surf);

}  // namespace shunti
