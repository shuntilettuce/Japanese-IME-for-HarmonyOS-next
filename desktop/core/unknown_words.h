#pragma once
// 未知語学習 (UnknownWordLearner): 辞書の変換では作れない語を、ユーザーが断片を
// 組み立てて何度も確定したときに覚え、次からは読み全体の変換候補として出す。
// 保存形式は reading -> surface -> 組み立て回数 (推し量った読みは inferred と level 付き) の JSON。
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "text.h"

namespace shunti {

// 推し量った読みの確度。HIGH = 組み立てた断片の読みをつないだものと一致する。
// MID = 断片の表記の辞書の読みで区切れて、合わない字が全体で 1 字まで (score = 合った字 / 全体の字)。
// LOW = 長さと時間の手がかりだけが合った (推し量った読みでは学習せず、準候補にだけ出す)。
enum class Confidence { None, Low, Mid, High };

class UnknownWordLearner {
public:
    // 候補として出すまでに必要な組み立て回数。2 回組み立てたら 3 回目の入力から候補に出る。
    static constexpr int LEARN_THRESHOLD = 2;
    // 表記は漢字・カタカナ・々のみ、1〜12 字。読みはひらがなのみ、2〜16 字。
    static constexpr size_t MAX_SURFACE_LEN = 12;
    static constexpr size_t MIN_SURFACE_LEN = 1;
    // 1 回の組み立てとしてつなげる断片の上限。超えたら文として捨てる。
    static constexpr size_t MAX_RUN_FRAGMENTS = 8;
    // 保存する読みの上限と、1 読みあたりの表記の上限。
    static constexpr size_t MAX_KEYS = 2000;
    static constexpr size_t MAX_SURFACES_PER_KEY = 4;

    // 変換器がすでに作れるかを返す。作れる語は未知語として数えない。
    using KnownFn = std::function<bool(const u16&, const u16&)>;
    // 既知語を組み立てたときの通知。通常の学習へ回す。
    using KnownAssemblyFn = std::function<void(const u16&, const u16&)>;
    // 未知語として数えたときの通知。confirmed は変換せず消した読みと一致したか (入力ログ用)。
    using LearnedFn = std::function<void(const u16&, const u16&, bool)>;
    // 推し量った読み (消した読み・消した文の続き) の提案ができたときの通知 (読み, 表記)。
    // HIGH/MID はここでは覚えず pending に残す。confirm_inferred で初めて覚える。
    using InferredFn = std::function<void(const u16&, const u16&)>;
    // 辞書の照合 (読み, 表記)。MID の区切り照合に使う。変換器の has_word を渡す。
    using DictFn = std::function<bool(const u16&, const u16&)>;
    // デバッグ用の記録 (Windows のデバッグビルドだけが受け取る)。what = 何をしたか、extra = 補足。
    using TraceFn = std::function<void(const char* what, const u16& reading, const u16& surface, const std::string& extra)>;

    explicit UnknownWordLearner(std::filesystem::path file = {}) : file_(std::move(file)) {
        now = [] { return std::chrono::steady_clock::now(); };
    }

    // ファイルが空なら無効。保存先は reading -> surface -> 回数の JSON。
    bool enabled() const { return !file_.empty(); }
    const std::filesystem::path& file() const { return file_; }
    uint64_t version() const { return version_; }
    size_t reading_count() const { return entries_.size(); }

    KnownAssemblyFn on_known_assembly;
    LearnedFn on_learn;
    InferredFn on_inferred;
    TraceFn trace;
    // MID の照合に使う辞書引き。空なら HIGH とカタカナのひらがな形だけを照合する。
    DictFn has_word;
    // 未知語として覚えた (読み, 表記) をユーザー辞書へ登録する通知 (未知語パック)。
    // しきい値に届いたとき・新語追加を確認したとき・読み込み時に学習済みの語を移すときに呼ぶ。
    using RegisterFn = std::function<void(const std::vector<std::pair<u16, u16>>&)>;
    RegisterFn on_register;
    // 未知語を覚えるか (設定)。オフなら組み立ての観察・学習・提案・候補出しをしない (保存は残す)。
    bool learn = true;
    // 読みを推し量って覚えるか (設定)。オフなら A・B の推し量りをしない。
    bool infer = true;
    // 時刻 (試験で 60 秒を進めるため差し替えられる)
    std::function<std::chrono::steady_clock::time_point()> now;

    // ファイルが変わっていれば読み直す。保存待ちの変更がある間は読まない。
    void refresh();
    // 変更があれば保存する。保存できたら true。
    bool save();

    // 読みに一致する学習済みの表記 (回数が多い順)。
    std::vector<u16> candidates(const u16& reading);
    // まだしきい値に届いていない準候補 (回数が多い順)。
    std::vector<u16> quasi_candidates(const u16& reading);
    int count(const u16& reading, const u16& surface);
    bool is_quasi(const u16& reading, const u16& surface);
    bool is_inferred(const u16& reading, const u16& surface);
    // 保存している確度 (推し量った読みで記録したもの。無ければ None)。
    Confidence level(const u16& reading, const u16& surface);
    // 候補の並びに合わせて、推し量った読みで覚えた表記かを返す (まとめて 1 回だけ読み直す)。
    std::vector<bool> inferred_flags(const u16& reading, const std::vector<u16>& surfaces);

    struct Pending {
        bool active = false;
        u16 reading;
        u16 surface;
        Confidence level = Confidence::None;
    };

    // 確定待ちの推し量った読み (HIGH/MID)。無ければ active = false。
    const Pending& pending_inferred() const { return pending_; }
    bool has_pending_inferred() const { return pending_.active; }
    // 提案をそのまま覚える / 編集後の (読み, 表記) で覚える。pending が無ければ false。
    bool confirm_inferred();
    bool confirm_inferred(const u16& reading, const u16& surface);
    // 提案を捨てる (推し量った読みでは学習しない)。
    void cancel_inferred();

    // 確定した 1 断片を run に積む。次の確定か end_run で、つながった読みと表記を判定する。
    void observe(const u16& reading, const u16& surface, const KnownFn& known);
    // 準候補をタップして確定したとき、run を経由せずに回数を 1 つ進める。
    void confirm_quasi(const u16& reading, const u16& surface);
    // 組み立て中の run が、消して諦めた読みとちょうど一致しているか (次の入力を始める前に判定する)。
    bool run_matches_abandoned() const;
    // 変換せずに消した読みを 1 回だけ覚える。次に同じ読みを組み立てたら confirmed を立てる。
    void note_abandoned_reading(const u16& reading);
    u16 abandoned_reading() const { return abandoned_reading_; }
    // 文の途中で前を確定したあと、残りを消した読み (確定した前の分は除いて渡す)。
    void note_deleted_tail(const u16& reading);
    u16 deleted_tail() const { return deleted_tail_; }
    // 確定が起きた (読みを推し量る条件の「間に別の確定が無い」を数える)。
    void note_commit();
    // 確定済みの末尾を 1 字削る。末尾が全部ひらがななら false (呼び出し側は abandon_run)。
    // 末尾の断片が 1 字なら run 全体を捨てて false。
    bool truncate();
    void abandon_run();
    void end_run(const KnownFn& known);
    // 読みから表記を消す。空になった読みも消す。
    bool forget(const u16& reading, const u16& surface);
    // 期間を選んで消すときの控え (recent_add の "U"): 足した回数と、足す前の確度の印
    struct Undo { u16 reading, surface; int add = 0; bool inferred = false; int level = 0; };
    // 控えの順 (新しい順に渡す) に、足した分を引く。無くなった表記は消す。途中で消した語は戻さない
    void unrecord(const std::vector<Undo>& us);

private:
    struct Surface {
        u16 word;
        int count = 0;
        bool inferred = false;
        Confidence level = Confidence::None;
    };

    struct Entry {
        u16 reading;
        std::vector<Surface> surfaces;
    };

    struct Ranked {
        u16 surface;
        int count;
        bool operator<(const Ranked& o) const { return count < o.count; }
    };

    Entry* find_entry(const u16& reading);
    const Entry* find_entry(const u16& reading) const;
    void bump(const u16& reading, const u16& surface, int add, bool inferred = false, Confidence level = Confidence::None);
    // LOW の推し量りは学習せず、準候補としてだけ覚えかける (回数は 1 のまま増やさない)。
    void offer_quasi(const u16& reading, const u16& surface, Confidence level);
    void note_recent(const u16& reading, const u16& surface, int add, bool inferred, Confidence level);
    void evict_weakest();
    void settle_tail(const KnownFn& known);
    void flush(const KnownFn& known);
    void clear_run();
    int count_now(const u16& reading, const u16& surface) const;
    void register_word(const u16& reading, const u16& surface);
    void migrate_learned();

    std::vector<Entry> entries_;
    Pending pending_;
    // 現在の run。断片の読みと表記を並行に持ち、末尾の表記が漢字などだけで確定したら flush する。
    std::vector<u16> run_readings_;
    std::vector<u16> run_surfaces_;
    // 末尾を backspace で削ったか。1 断片でも組み立てとして扱う。
    bool run_truncated_ = false;
    // 変換せず消した読み。次の flush で一度だけ使う。
    u16 abandoned_reading_;
    std::chrono::steady_clock::time_point abandoned_at_{};
    uint64_t abandoned_commit_ = 0;
    // 文の途中で消した残りの読み (確定した前の分を除く)。次の組み立てで一度だけ使う。
    u16 deleted_tail_;
    std::chrono::steady_clock::time_point deleted_at_{};
    // 確定の回数。消した読みのあとに別の確定が無かったかを見る。
    uint64_t commit_seq_ = 0;
    // 組み立てが始まったときの時刻と確定の回数。
    std::chrono::steady_clock::time_point run_started_{};
    uint64_t run_commit_ = 0;
    bool run_started_ok_ = false;
    std::filesystem::path file_;
    std::filesystem::file_time_type stamp_{};
    bool loaded_ = false;
    bool dirty_ = false;
    bool migrated_ = false;
    uint64_t version_ = 0;
};

// 未知語学習で覚えた語を入れるユーザー辞書のパック名
inline constexpr const char UNKNOWN_WORD_PACK[] = "未知語";

// 推し量った読みの確認に出す文言 (「X」を「よみ」で覚えますか)。
u16 inferred_notice(const u16& surface, const u16& reading);

}  // namespace shunti
