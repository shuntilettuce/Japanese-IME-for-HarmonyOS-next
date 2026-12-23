#include "unknown_words.h"

#include <algorithm>
#include <cmath>
#include <system_error>

#include "json.h"
#include "store.h"

namespace shunti {
namespace {

// 読みに使えるひらがな (長音の ー も含む)。
bool is_hiragana(char16_t c) {
    return (c >= 0x3041 && c <= 0x309F) || c == 0x30FC;
}

bool all_hiragana(const u16& s) {
    if (s.empty()) return false;
    return std::all_of(s.begin(), s.end(), is_hiragana);
}

// 表記に使える漢字・カタカナ・々。ひらがなは送り仮名や助詞なので含めない。
bool is_content(char16_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x30A1 && c <= 0x30FC) || c == 0x3005;
}

bool content_only(const u16& s) {
    if (s.empty()) return false;
    return std::all_of(s.begin(), s.end(), is_content);
}

bool valid_surface(const u16& s) {
    return s.size() >= UnknownWordLearner::MIN_SURFACE_LEN && s.size() <= UnknownWordLearner::MAX_SURFACE_LEN && content_only(s);
}

bool valid_reading(const u16& s) {
    return s.size() >= 2 && s.size() <= 16 && all_hiragana(s);
}

}  // namespace

// 保存ファイルの更新を確認して読み直す。壊れていたら keep_broken で退避する。
void UnknownWordLearner::refresh() {
    if (!enabled() || dirty_) return;
    std::error_code ec;
    const bool exists = std::filesystem::exists(file_, ec);
    if (ec) return;
    if (!exists) {
        if (!loaded_ || !entries_.empty()) {
            entries_.clear();
            version_++;
        }
        loaded_ = true;
        stamp_ = {};
        return;
    }
    std::error_code tec;
    const std::filesystem::file_time_type t = std::filesystem::last_write_time(file_, tec);
    if (tec) return;
    if (loaded_ && t == stamp_) return;
    std::string data;
    if (!read_file(file_, data)) return;
    loaded_ = true;
    stamp_ = t;
    entries_.clear();
    version_++;
    json::Value v;
    if (!json::Parser(data).parse(v) || v.type != json::Value::Object) {
        keep_broken(file_);
        return;
    }
    for (const auto& kv : v.obj) {
        if (kv.second.type != json::Value::Object) continue;
        Entry e{from_utf8(kv.first), {}};
        for (const auto& sv : kv.second.obj) {
            Surface s{from_utf8(sv.first), 0, false};
            if (sv.second.type == json::Value::Number) {
                const double n = sv.second.num;
                s.count = n >= 2147483647.0 ? 2147483647 : n <= -2147483648.0 ? -2147483648 : int(n);
            } else if (sv.second.type == json::Value::Object) {
                if (const json::Value* c = sv.second.get("count"); c && c->type == json::Value::Number) {
                    const double n = c->num;
                    s.count = n >= 2147483647.0 ? 2147483647 : n <= -2147483648.0 ? -2147483648 : int(n);
                }
                if (const json::Value* inf = sv.second.get("inferred"); inf && inf->type == json::Value::Bool) s.inferred = inf->b;
            } else {
                continue;
            }
            e.surfaces.push_back(std::move(s));
        }
        entries_.push_back(std::move(e));
    }
}

// 変更があれば JSON を組み立てて atomic に書く。
bool UnknownWordLearner::save() {
    if (!enabled() || !loaded_ || !dirty_) return false;
    std::string out = "{";
    for (size_t i = 0; i < entries_.size(); i++) {
        if (i) out += ",";
        out += json::quote(to_utf8(entries_[i].reading)) + ":{";
        for (size_t j = 0; j < entries_[i].surfaces.size(); j++) {
            if (j) out += ",";
            const Surface& sf = entries_[i].surfaces[j];
            out += json::quote(to_utf8(sf.word)) + ":";
            if (sf.inferred)
                out += "{\"count\":" + std::to_string(sf.count) + ",\"inferred\":true}";
            else
                out += std::to_string(sf.count);
        }
        out += "}";
    }
    out += "}";
    if (!write_file_atomic(file_, out)) return false;
    dirty_ = false;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(file_, ec);
    stamp_ = ec ? std::filesystem::file_time_type{} : t;
    return true;
}

UnknownWordLearner::Entry* UnknownWordLearner::find_entry(const u16& reading) {
    for (auto& e : entries_) if (e.reading == reading) return &e;
    return nullptr;
}

const UnknownWordLearner::Entry* UnknownWordLearner::find_entry(const u16& reading) const {
    for (const auto& e : entries_) if (e.reading == reading) return &e;
    return nullptr;
}

// 読みの上限に達したとき、最も弱い表記の回数が少ない読みを追い出す。
void UnknownWordLearner::evict_weakest() {
    if (entries_.empty()) return;
    size_t victim = 0;
    int weakest = 0;
    for (size_t i = 0; i < entries_.size(); i++) {
        int best = 0;
        for (const auto& s : entries_[i].surfaces) best = std::max(best, s.count);
        if (i == 0 || best < weakest) {
            victim = i;
            weakest = best;
        }
    }
    entries_.erase(entries_.begin() + long(victim));
}

// 読みと表記の回数を増やす。読みが無ければ作り、上限なら弱い読みを追い出す。
// 表記が上限に達している読みでは、新しい表記を足さずに捨てる。
void UnknownWordLearner::bump(const u16& reading, const u16& surface, int add, bool inferred) {
    Entry* e = find_entry(reading);
    if (!e) {
        if (entries_.size() >= MAX_KEYS) evict_weakest();
        entries_.push_back({reading, {}});
        e = &entries_.back();
    }
    for (auto& s : e->surfaces) {
        if (s.word != surface) continue;
        s.count += add;
        if (inferred) s.inferred = true;
        dirty_ = true;
        return;
    }
    if (e->surfaces.size() >= MAX_SURFACES_PER_KEY) return;
    e->surfaces.push_back({surface, add, inferred});
    dirty_ = true;
}

// しきい値に届いた表記を回数が多い順に返す。
std::vector<u16> UnknownWordLearner::candidates(const u16& reading) {
    refresh();
    std::vector<std::pair<u16, int>> ranked;
    if (const Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.count >= LEARN_THRESHOLD) ranked.push_back({s.word, s.count});
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<u16> out;
    out.reserve(ranked.size());
    for (auto& x : ranked) out.push_back(x.first);
    return out;
}

// まだしきい値に届いていない表記を回数が多い順に返す。
std::vector<u16> UnknownWordLearner::quasi_candidates(const u16& reading) {
    refresh();
    std::vector<std::pair<u16, int>> ranked;
    if (const Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.count > 0 && s.count < LEARN_THRESHOLD) ranked.push_back({s.word, s.count});
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<u16> out;
    out.reserve(ranked.size());
    for (auto& x : ranked) out.push_back(x.first);
    return out;
}

int UnknownWordLearner::count(const u16& reading, const u16& surface) {
    refresh();
    if (const Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.word == surface) return s.count;
    return 0;
}

bool UnknownWordLearner::is_quasi(const u16& reading, const u16& surface) {
    const int c = count(reading, surface);
    return c > 0 && c < LEARN_THRESHOLD;
}

bool UnknownWordLearner::is_inferred(const u16& reading, const u16& surface) {
    refresh();
    if (const Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.word == surface) return s.inferred;
    return false;
}

std::vector<bool> UnknownWordLearner::inferred_flags(const u16& reading, const std::vector<u16>& surfaces) {
    refresh();
    std::vector<bool> out(surfaces.size(), false);
    const Entry* e = find_entry(reading);
    if (!e) return out;
    for (size_t i = 0; i < surfaces.size(); i++)
        for (const auto& s : e->surfaces)
            if (s.word == surfaces[i]) { out[i] = s.inferred; break; }
    return out;
}

void UnknownWordLearner::clear_run() {
    run_readings_.clear();
    run_surfaces_.clear();
    run_truncated_ = false;
    run_started_ok_ = false;
}

// 積み上がった run を判定する。組み立てでなければ捨て、読みと表記の形を確かめる。
// 既知語なら通常の学習へ回し、未知語なら回数を増やして通知する。
void UnknownWordLearner::flush(const KnownFn& known) {
    const bool assembled = run_surfaces_.size() >= 2 || run_truncated_;
    if (!assembled || run_surfaces_.empty()) {
        clear_run();
        return;
    }
    u16 reading, surface;
    for (const auto& r : run_readings_) reading += r;
    for (const auto& s : run_surfaces_) surface += s;
    const bool run_ok = run_started_ok_;
    const uint64_t run_commit = run_commit_;
    const std::chrono::steady_clock::time_point run_started = run_started_;
    clear_run();
    if (!valid_reading(reading) || !valid_surface(surface)) return;
    if (known && known(reading, surface)) {
        if (on_known_assembly) on_known_assembly(reading, surface);
        abandoned_reading_.clear();
        deleted_tail_.clear();
        return;
    }
    // 消した読み (A) と、文の途中で消した残りの読み (B) から推し量る。
    const bool exact = !abandoned_reading_.empty() && reading == abandoned_reading_;
    bool inferred = false;
    u16 inferred_reading;
    if (infer && exact) {
        inferred = true;
        inferred_reading = abandoned_reading_;
    } else if (infer && run_ok && !abandoned_reading_.empty()) {
        // 断片の読みが違うとき (カタカナの打ち方・切り詰めなど) は、表記の長さ・60 秒・
        // 間に別の確定が無いことを確かめて推し量る。
        const size_t n = abandoned_reading_.size();
        if (run_commit == abandoned_commit_ && run_started >= abandoned_at_ &&
            run_started - abandoned_at_ <= std::chrono::seconds(60) && n >= surface.size() && n <= surface.size() * 4) {
            inferred = true;
            inferred_reading = abandoned_reading_;
        }
    }
    if (infer && !inferred && !deleted_tail_.empty() && deleted_tail_.size() >= reading.size() &&
        deleted_tail_.compare(0, reading.size(), reading) == 0) {
        // 厳密な先頭一致だけ (変換器での確かめは確かな方法が無いのでしない)。短い方から見て
        // 結合した読みがそのまま残りの先頭に当たる。
        inferred = true;
        inferred_reading = reading;
    }
    const bool confirmed = exact;
    abandoned_reading_.clear();
    deleted_tail_.clear();
    bump(reading, surface, 1);
    if (inferred) {
        bump(inferred_reading, surface, 1, true);
        if (on_inferred) on_inferred(inferred_reading, surface);
    }
    if (on_learn) on_learn(reading, surface, confirmed);
}

// 末尾の表記が漢字などだけでなければ単語の境界とみなし、そこまでを flush して
// 末尾の断片は捨てる。
void UnknownWordLearner::settle_tail(const KnownFn& known) {
    if (run_surfaces_.empty()) return;
    if (content_only(run_surfaces_.back())) return;
    run_surfaces_.pop_back();
    run_readings_.pop_back();
    flush(known);
}

// 確定した 1 断片を run に積む。空の断片は境界として flush する。
void UnknownWordLearner::observe(const u16& reading, const u16& surface, const KnownFn& known) {
    refresh();
    if (reading.empty() || surface.empty()) {
        flush(known);
        return;
    }
    settle_tail(known);
    if (run_surfaces_.empty()) {
        run_started_ = now ? now() : std::chrono::steady_clock::now();
        run_commit_ = commit_seq_;
        run_started_ok_ = true;
    }
    run_readings_.push_back(reading);
    run_surfaces_.push_back(surface);
    if (run_surfaces_.size() > MAX_RUN_FRAGMENTS) clear_run();
}

// 準候補をタップして確定したとき、run を経由せずに回数を 1 つ進める。
void UnknownWordLearner::confirm_quasi(const u16& reading, const u16& surface) {
    refresh();
    bump(reading, surface, 1);
}

// 変換せず消した読みを覚える。読みとして不正なら消す。
void UnknownWordLearner::note_abandoned_reading(const u16& reading) {
    if (!infer || !valid_reading(reading)) {
        abandoned_reading_.clear();
        return;
    }
    abandoned_reading_ = reading;
    abandoned_at_ = now ? now() : std::chrono::steady_clock::now();
    abandoned_commit_ = commit_seq_;
}

// 文の途中で確定した前の分を除いた、消した残りの読み。厳密な先頭一致にだけ使う。
void UnknownWordLearner::note_deleted_tail(const u16& reading) {
    if (!infer || reading.size() < 2 || reading.size() > 128 || !all_hiragana(reading)) {
        deleted_tail_.clear();
        return;
    }
    deleted_tail_ = reading;
}

void UnknownWordLearner::note_commit() {
    commit_seq_++;
}

// 確定済みの末尾を 1 字削る。末尾が全部ひらがななら対応が崩れるので false を返し、
// run は残す (呼び出し側が abandon_run する)。末尾の断片が 1 字なら run 全体を捨てる。
bool UnknownWordLearner::truncate() {
    if (run_surfaces_.empty()) return false;
    if (all_hiragana(run_surfaces_.back())) return false;
    if (run_surfaces_.back().size() <= 1) {
        clear_run();
        return false;
    }
    run_surfaces_.back().pop_back();
    run_truncated_ = true;
    return true;
}

// 組み立て途中の run を学習せずに捨てる。
void UnknownWordLearner::abandon_run() {
    clear_run();
}

// 明示的な run の境界。末尾を判定してから flush する。
void UnknownWordLearner::end_run(const KnownFn& known) {
    refresh();
    settle_tail(known);
    flush(known);
}

// 読みから表記を消す。読みに表記が残らなければ読みごと消す。
bool UnknownWordLearner::forget(const u16& reading, const u16& surface) {
    refresh();
    Entry* e = find_entry(reading);
    if (!e) return false;
    auto it = std::find_if(e->surfaces.begin(), e->surfaces.end(), [&](const auto& s) { return s.word == surface; });
    if (it == e->surfaces.end()) return false;
    e->surfaces.erase(it);
    dirty_ = true;
    version_++;
    if (e->surfaces.empty()) entries_.erase(entries_.begin() + (e - entries_.data()));
    return true;
}

u16 inferred_notice(const u16& surface, const u16& reading) {
    return u"「" + surface + u"」を「" + reading + u"」で覚えました (候補から消すと忘れます)";
}

}  // namespace shunti
