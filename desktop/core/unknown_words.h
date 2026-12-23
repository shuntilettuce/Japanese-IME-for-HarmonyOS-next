#pragma once
// 未知語学習 (UnknownWordLearner): 辞書の変換では作れない語を、ユーザーが断片を
// 組み立てて何度も確定したときに覚え、次からは読み全体の変換候補として出す。
// 保存形式は reading -> surface -> 組み立て回数の JSON。
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "text.h"

namespace shunti {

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

    explicit UnknownWordLearner(std::filesystem::path file = {}) : file_(std::move(file)) {}

    // ファイルが空なら無効。保存先は reading -> surface -> 回数の JSON。
    bool enabled() const { return !file_.empty(); }
    const std::filesystem::path& file() const { return file_; }
    uint64_t version() const { return version_; }
    size_t reading_count() const { return entries_.size(); }

    KnownAssemblyFn on_known_assembly;
    LearnedFn on_learn;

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

    // 確定した 1 断片を run に積む。次の確定か end_run で、つながった読みと表記を判定する。
    void observe(const u16& reading, const u16& surface, const KnownFn& known);
    // 準候補をタップして確定したとき、run を経由せずに回数を 1 つ進める。
    void confirm_quasi(const u16& reading, const u16& surface);
    // 変換せずに消した読みを 1 回だけ覚える。次に同じ読みを組み立てたら confirmed を立てる。
    void note_abandoned_reading(const u16& reading);
    u16 abandoned_reading() const { return abandoned_reading_; }
    // 確定済みの末尾を 1 字削る。末尾が全部ひらがななら false (呼び出し側は abandon_run)。
    // 末尾の断片が 1 字なら run 全体を捨てて false。
    bool truncate();
    void abandon_run();
    void end_run(const KnownFn& known);
    // 読みから表記を消す。空になった読みも消す。
    bool forget(const u16& reading, const u16& surface);

private:
    struct Entry {
        u16 reading;
        std::vector<std::pair<u16, int>> surfaces;
    };

    struct Ranked {
        u16 surface;
        int count;
        bool operator<(const Ranked& o) const { return count < o.count; }
    };

    Entry* find_entry(const u16& reading);
    const Entry* find_entry(const u16& reading) const;
    void bump(const u16& reading, const u16& surface, int add);
    void evict_weakest();
    void settle_tail(const KnownFn& known);
    void flush(const KnownFn& known);
    void clear_run();

    std::vector<Entry> entries_;
    // 現在の run。断片の読みと表記を並行に持ち、末尾の表記が漢字などだけで確定したら flush する。
    std::vector<u16> run_readings_;
    std::vector<u16> run_surfaces_;
    // 末尾を backspace で削ったか。1 断片でも組み立てとして扱う。
    bool run_truncated_ = false;
    // 変換せず消した読み。次の flush で一度だけ使う。
    u16 abandoned_reading_;
    std::filesystem::path file_;
    std::filesystem::file_time_type stamp_{};
    bool loaded_ = false;
    bool dirty_ = false;
    uint64_t version_ = 0;
};

}  // namespace shunti
