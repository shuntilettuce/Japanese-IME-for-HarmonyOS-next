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

Confidence parse_level(const std::string& s) {
    if (s == "high") return Confidence::High;
    if (s == "mid") return Confidence::Mid;
    if (s == "low") return Confidence::Low;
    return Confidence::None;
}

const char* level_name(Confidence c) {
    switch (c) {
        case Confidence::High: return "high";
        case Confidence::Mid: return "mid";
        case Confidence::Low: return "low";
        case Confidence::None: break;
    }
    return "";
}

// カタカナだけの表記 (長音 ー を含む)。辞書に無くてもひらがな形を読みとして照合する。
bool all_katakana(const u16& s) {
    if (s.empty()) return false;
    for (char16_t c : s)
        if (!(is_kata(c) || c == 0x30FC)) return false;
    return true;
}

// 断片の表記 surface が読み segment を持つか。辞書引きに加えて、カタカナはひらがな形にも当てる。
bool piece_has_reading(const u16& surface, const u16& segment, const UnknownWordLearner::DictFn& has_word) {
    if (surface.empty() || segment.empty()) return false;
    if (has_word && has_word(segment, surface)) return true;
    return all_katakana(surface) && segment == to_hiragana(surface);
}

// target を断片の表記の辞書の読みで順に区切れるときの、合った字の数 (全部の断片が要る)。
// 合わない字は全体で何字か飛ばせる (MID は target の字数 - 1 以上合えばよい)。
// 断片の中の 1 字を落としても辞書の読みに当たるなら、その 1 字も合わない字として数える。
int best_matched_kana(const u16& target, const std::vector<u16>& surfaces, const UnknownWordLearner::DictFn& has_word) {
    const int L = int(target.size()), k = int(surfaces.size());
    if (L <= 0 || k <= 0) return -1;
    const int NEG = -1000000;
    std::vector<std::vector<int>> dp(size_t(k + 1), std::vector<int>(size_t(L + 1), NEG));
    dp[0][0] = 0;
    for (int i = 0; i <= k; i++) {
        for (int p = 0; p <= L; p++) {
            const int cur = dp[size_t(i)][size_t(p)];
            if (cur == NEG) continue;
            if (p < L && dp[size_t(i)][size_t(p + 1)] < cur) dp[size_t(i)][size_t(p + 1)] = cur;
            if (i >= k) continue;
            const u16& surface = surfaces[size_t(i)];
            for (int q = p + 1; q <= L; q++) {
                const u16 seg = target.substr(size_t(p), size_t(q - p));
                int& exact = dp[size_t(i + 1)][size_t(q)];
                if (piece_has_reading(surface, seg, has_word) && exact < cur + int(seg.size())) exact = cur + int(seg.size());
                if (seg.size() < 2) continue;
                for (size_t j = 0; j < seg.size(); j++) {
                    const u16 shorter = seg.substr(0, j) + seg.substr(j + 1);
                    if (shorter.empty() || !piece_has_reading(surface, shorter, has_word)) continue;
                    if (exact < cur + int(shorter.size())) exact = cur + int(shorter.size());
                }
            }
        }
    }
    return dp[size_t(k)][size_t(L)];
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
            migrated_ = false;
            version_++;
        }
        loaded_ = true;
        stamp_ = {};
        migrate_learned();
        return;
    }
    std::error_code tec;
    const std::filesystem::file_time_type t = std::filesystem::last_write_time(file_, tec);
    if (tec) return;
    if (loaded_ && t == stamp_) {
        migrate_learned();
        return;
    }
    std::string data;
    if (!read_file(file_, data)) return;
    loaded_ = true;
    stamp_ = t;
    entries_.clear();
    migrated_ = false;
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
            Surface s{from_utf8(sv.first), 0, false, Confidence::None};
            if (sv.second.type == json::Value::Number) {
                const double n = sv.second.num;
                s.count = n >= 2147483647.0 ? 2147483647 : n <= -2147483648.0 ? -2147483648 : int(n);
            } else if (sv.second.type == json::Value::Object) {
                if (const json::Value* c = sv.second.get("count"); c && c->type == json::Value::Number) {
                    const double n = c->num;
                    s.count = n >= 2147483647.0 ? 2147483647 : n <= -2147483648.0 ? -2147483648 : int(n);
                }
                if (const json::Value* inf = sv.second.get("inferred"); inf && inf->type == json::Value::Bool) s.inferred = inf->b;
                if (const json::Value* lv = sv.second.get("level"); lv && lv->type == json::Value::String) s.level = parse_level(lv->str);
                else if (s.inferred) s.level = Confidence::High;   // 前の版の inferred は確度なしで学習済み
            } else {
                continue;
            }
            e.surfaces.push_back(std::move(s));
        }
        entries_.push_back(std::move(e));
    }
    migrate_learned();
}

// 学習済み (しきい値に届いた、または推し量った読みを確認した) 語を、ユーザー辞書へ一度だけ知らせる。
void UnknownWordLearner::migrate_learned() {
    if (migrated_ || !learn || !on_register) return;
    std::vector<std::pair<u16, u16>> learned;
    for (auto& e : entries_)
        for (auto& s : e.surfaces)
            if (s.count >= LEARN_THRESHOLD || s.inferred) learned.push_back({e.reading, s.word});
    migrated_ = true;
    if (!learned.empty()) on_register(learned);
}

int UnknownWordLearner::count_now(const u16& reading, const u16& surface) const {
    if (const Entry* e = find_entry(reading))
        for (auto& s : e->surfaces)
            if (s.word == surface) return s.count;
    return 0;
}

void UnknownWordLearner::register_word(const u16& reading, const u16& surface) {
    if (!learn || !on_register) return;
    on_register({{reading, surface}});
}

// 変更があれば JSON を組み立てて atomic に書く。
bool UnknownWordLearner::save() {
    const auto path_text = [&] { return to_utf8(file_.u16string()); };
    if (!enabled()) {
        if (trace) trace("save", u16(), u16(), "ok=0 reason=disabled");
        return false;
    }
    if (!loaded_) {
        if (trace) trace("save", u16(), u16(), "ok=0 reason=not_loaded path=" + path_text());
        return false;
    }
    if (!dirty_) {
        if (trace) trace("save", u16(), u16(), "ok=0 reason=not_dirty path=" + path_text());
        return false;
    }
    std::string out = "{";
    for (size_t i = 0; i < entries_.size(); i++) {
        if (i) out += ",";
        out += json::quote(to_utf8(entries_[i].reading)) + ":{";
        for (size_t j = 0; j < entries_[i].surfaces.size(); j++) {
            if (j) out += ",";
            const Surface& sf = entries_[i].surfaces[j];
            out += json::quote(to_utf8(sf.word)) + ":";
            if (sf.inferred || sf.level != Confidence::None) {
                out += "{\"count\":" + std::to_string(sf.count);
                if (sf.inferred) out += ",\"inferred\":true";
                if (sf.level != Confidence::None) out += std::string(",\"level\":\"") + level_name(sf.level) + "\"";
                out += "}";
            } else {
                out += std::to_string(sf.count);
            }
        }
        out += "}";
    }
    out += "}";
    if (!write_file_atomic(file_, out)) {
        if (trace) trace("save", u16(), u16(), "ok=0 reason=write_failed path=" + path_text());
        return false;
    }
    dirty_ = false;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(file_, ec);
    stamp_ = ec ? std::filesystem::file_time_type{} : t;
    if (trace) trace("save", u16(), u16(), "ok=1 path=" + path_text() + " entries=" + std::to_string(entries_.size()));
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

// 足した分を「最近の学習の控え」に残す (inferred・level は足す前の値)
void UnknownWordLearner::note_recent(const u16& reading, const u16& surface, int add, bool inferred, Confidence level) {
    if (!enabled()) return;
    recent_add(file_.parent_path(), {"U", to_utf8(reading), to_utf8(surface), std::to_string(add), inferred ? "1" : "0", std::to_string(int(level))});
}

// 読みと表記の回数を増やす。読みが無ければ作り、上限なら弱い読みを追い出す。
// 表記が上限に達している読みでは、新しい表記を足さずに捨てる。
void UnknownWordLearner::bump(const u16& reading, const u16& surface, int add, bool inferred, Confidence level) {
    Entry* e = find_entry(reading);
    if (!e) {
        if (entries_.size() >= MAX_KEYS) evict_weakest();
        entries_.push_back({reading, {}});
        e = &entries_.back();
    }
    for (auto& s : e->surfaces) {
        if (s.word != surface) continue;
        note_recent(reading, surface, add, s.inferred, s.level);
        s.count += add;
        if (inferred) s.inferred = true;
        if (level != Confidence::None) s.level = level;
        dirty_ = true;
        return;
    }
    if (e->surfaces.size() >= MAX_SURFACES_PER_KEY) return;
    note_recent(reading, surface, add, false, Confidence::None);
    e->surfaces.push_back({surface, add, inferred, level});
    dirty_ = true;
}

// LOW の推し量りは学習せず、準候補としてだけ覚えかける (回数は 1 のまま増やさない)。
void UnknownWordLearner::offer_quasi(const u16& reading, const u16& surface, Confidence level) {
    Entry* e = find_entry(reading);
    if (!e) {
        if (entries_.size() >= MAX_KEYS) evict_weakest();
        entries_.push_back({reading, {}});
        e = &entries_.back();
    }
    for (auto& s : e->surfaces) {
        if (s.word != surface) continue;
        if (s.inferred || s.count >= LEARN_THRESHOLD) return;
        if (s.count <= 0 || s.level != level) note_recent(reading, surface, s.count <= 0 ? 1 - s.count : 0, s.inferred, s.level);
        if (s.count <= 0) { s.count = 1; dirty_ = true; }
        if (s.level != level) { s.level = level; dirty_ = true; }
        return;
    }
    if (e->surfaces.size() >= MAX_SURFACES_PER_KEY) return;
    note_recent(reading, surface, 1, false, Confidence::None);
    e->surfaces.push_back({surface, 1, false, level});
    dirty_ = true;
}

// しきい値に届いた表記を回数が多い順に返す。
std::vector<u16> UnknownWordLearner::candidates(const u16& reading) {
    if (!learn) return {};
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
    if (!learn) return {};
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
    if (!learn) return 0;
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
    if (!learn) return false;
    refresh();
    if (const Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.word == surface) return s.inferred;
    return false;
}

Confidence UnknownWordLearner::level(const u16& reading, const u16& surface) {
    if (!learn) return Confidence::None;
    refresh();
    if (const Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.word == surface) return s.level;
    return Confidence::None;
}

std::vector<bool> UnknownWordLearner::inferred_flags(const u16& reading, const std::vector<u16>& surfaces) {
    std::vector<bool> out(surfaces.size(), false);
    if (!learn) return out;
    refresh();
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
    if (!learn) {
        clear_run();
        return;
    }
    const bool assembled = run_surfaces_.size() >= 2 || run_truncated_;
    if (!assembled || run_surfaces_.empty()) {
        if (trace) {
            u16 r, s;
            for (const auto& x : run_readings_) r += x;
            for (const auto& x : run_surfaces_) s += x;
            trace("flush", r, s, std::string("assembled=0 truncated=") + (run_truncated_ ? "1" : "0") +
                                      " fragments=" + std::to_string(run_surfaces_.size()));
        }
        clear_run();
        return;
    }
    u16 reading, surface;
    for (const auto& r : run_readings_) reading += r;
    for (const auto& s : run_surfaces_) surface += s;
    const std::vector<u16> run_surfaces = run_surfaces_;
    const bool run_ok = run_started_ok_;
    const uint64_t run_commit = run_commit_;
    const std::chrono::steady_clock::time_point run_started = run_started_;
    const bool truncated = run_truncated_;
    const size_t fragment_count = run_surfaces_.size();
    clear_run();
    const bool valid_r = valid_reading(reading), valid_s = valid_surface(surface);
    if (trace)
        trace("flush", reading, surface, std::string("assembled=1 valid_r=") + (valid_r ? "1" : "0") + " valid_s=" + (valid_s ? "1" : "0") +
                                           " fragments=" + std::to_string(fragment_count) + " truncated=" + (truncated ? "1" : "0"));
    if (!valid_r || !valid_s) return;
    const bool is_known = known && known(reading, surface);
    if (trace) trace("flush_known", reading, surface, is_known ? "known=1" : "known=0");
    if (is_known) {
        if (on_known_assembly) on_known_assembly(reading, surface);
        abandoned_reading_.clear();
        deleted_tail_.clear();
        deleted_at_ = {};
        return;
    }
    // 消した読み (A) と、文の途中で消した残りの読み (B) から推し量る。
    // 確度: HIGH = 推し量った読みが組み立てた断片の読みをつないだものと一致 (score 1)。
    // MID = 断片の表記の辞書の読みで区切れて、合わない字が全体で 1 字まで (score = 合った字 / 全体の字)。
    // LOW = A の長さと時間の手がかりだけが合ったもの (60 秒以内・間に別の確定なし・
    //       表記の長さ <= 読みの長さ <= 表記の長さ * 4)。LOW は推し量った読みで学習せず準候補にだけ出す。
    // 候補が複数あるときは score の高い方を、同じなら消してからの秒数が短い方を使う。
    const bool exact = !abandoned_reading_.empty() && reading == abandoned_reading_;
    const std::chrono::steady_clock::time_point now_tp = now ? now() : std::chrono::steady_clock::now();
    auto age_of = [&](const std::chrono::steady_clock::time_point& t) -> double {
        return now_tp > t ? std::chrono::duration<double>(now_tp - t).count() : 0.0;
    };
    struct Inferred {
        bool ok = false;
        u16 reading;
        Confidence level = Confidence::Low;
        double score = 0;
        double seconds = 0;
    };
    Inferred best;
    auto consider = [&](const Inferred& c) {
        if (!c.ok) return;
        if (!best.ok || c.score > best.score + 1e-9 ||
            (std::abs(c.score - best.score) <= 1e-9 && c.seconds < best.seconds)) best = c;
    };
    auto add_candidate = [&](const u16& cand, bool high, bool allow_low, double seconds) {
        Inferred c;
        c.ok = true;
        c.reading = cand;
        c.seconds = seconds;
        const int total = int(cand.size());
        if (high || cand == reading) {
            c.level = Confidence::High;
            c.score = 1.0;
            consider(c);
            return;
        }
        int matched = best_matched_kana(cand, run_surfaces, has_word);
        if (matched < 0) matched = 0;
        c.score = total > 0 ? double(matched) / double(total) : 0.0;
        if (matched >= total - 1) {
            c.level = Confidence::Mid;
            consider(c);
        } else if (allow_low) {
            c.level = Confidence::Low;
            consider(c);
        }
    };
    if (infer) {
        if (exact) {
            add_candidate(abandoned_reading_, true, false, age_of(abandoned_at_));
        } else if (run_ok && !abandoned_reading_.empty()) {
            const size_t n = abandoned_reading_.size();
            if (run_commit == abandoned_commit_ && run_started >= abandoned_at_ &&
                run_started - abandoned_at_ <= std::chrono::seconds(60) && n >= surface.size() && n <= surface.size() * 4) {
                add_candidate(abandoned_reading_, false, true, age_of(abandoned_at_));
            }
        }
        if (!deleted_tail_.empty()) {
            const double age = age_of(deleted_at_);
            if (deleted_tail_.size() >= reading.size() && deleted_tail_.compare(0, reading.size(), reading) == 0) {
                // 短い方から見て、結合した読みがそのまま残りの先頭に当たる (厳密な先頭一致)。
                add_candidate(reading, true, false, age);
            }
            // 打った読みが違っても、残りの読みの頭を断片の表記の辞書の読みで区切れるなら MID。
            const size_t max_len = std::min<size_t>(deleted_tail_.size(), 16);
            for (size_t e = 2; e <= max_len; e++) {
                const u16 cand = deleted_tail_.substr(0, e);
                const int matched = best_matched_kana(cand, run_surfaces, has_word);
                if (matched < 0 || matched < int(e) - 1) continue;
                Inferred c;
                c.ok = true;
                c.reading = cand;
                c.level = cand == reading ? Confidence::High : Confidence::Mid;
                c.score = double(matched) / double(e);
                c.seconds = age;
                consider(c);
            }
        }
    }
    const bool confirmed = exact;
    abandoned_reading_.clear();
    deleted_tail_.clear();
    deleted_at_ = {};
    const char* best_level = !best.ok ? "none" : level_name(best.level);
    if (best_level[0] == '\0') best_level = "none";
    if (trace) {
        std::string ex = std::string("infer=") + (infer ? "1" : "0") + " exact=" + (exact ? "1" : "0") +
                         " best_ok=" + (best.ok ? "1" : "0") + " best_level=" + best_level;
        if (best.ok) ex += " best_reading=" + to_utf8(best.reading);
        trace("flush_inferred", reading, surface, ex);
    }
    bump(reading, surface, 1);
    if (trace) trace("flush_bump", reading, surface, "bumped=1");
    if (count_now(reading, surface) == LEARN_THRESHOLD) register_word(reading, surface);
    if (infer && best.ok) {
        if (best.level == Confidence::Low) {
            offer_quasi(best.reading, surface, Confidence::Low);
            if (trace) trace("flush_inferred_saved", best.reading, surface, "level=low quasi=1");
        } else {
            pending_ = {true, best.reading, surface, best.level};
            if (trace) trace("flush_inferred_pending", best.reading, surface, std::string("level=") + best_level);
            if (on_inferred) on_inferred(best.reading, surface);
        }
    }
    if (on_learn) on_learn(reading, surface, confirmed);
}

// 末尾の表記が漢字などだけでなければ単語の境界とみなし、そこまでを flush して
// 末尾の断片は捨てる。
void UnknownWordLearner::settle_tail(const KnownFn& known) {
    if (!learn) {
        clear_run();
        return;
    }
    if (run_surfaces_.empty()) return;
    if (content_only(run_surfaces_.back())) return;
    run_surfaces_.pop_back();
    run_readings_.pop_back();
    flush(known);
}

// 確定した 1 断片を run に積む。空の断片は境界として flush する。
void UnknownWordLearner::observe(const u16& reading, const u16& surface, const KnownFn& known) {
    if (!learn) {
        clear_run();
        return;
    }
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
// LOW の推し量りで準候補にしていたものは、ここで学習に進めて知らせる。
void UnknownWordLearner::confirm_quasi(const u16& reading, const u16& surface) {
    if (!learn) return;
    refresh();
    bool was_inferred = false;
    Confidence lv = Confidence::None;
    int old_count = 0;
    if (Entry* e = find_entry(reading))
        for (const auto& s : e->surfaces)
            if (s.word == surface) { was_inferred = s.inferred; lv = s.level; old_count = s.count; break; }
    bump(reading, surface, 1);
    if (!was_inferred && lv == Confidence::Low && old_count < LEARN_THRESHOLD) {
        Entry* e = find_entry(reading);
        if (e)
            for (auto& s : e->surfaces)
                if (s.word == surface && s.count >= LEARN_THRESHOLD) {
                    s.inferred = true;
                    dirty_ = true;
                    if (on_inferred) on_inferred(reading, surface);
                    break;
                }
    }
    if (count_now(reading, surface) == LEARN_THRESHOLD) register_word(reading, surface);
}

bool UnknownWordLearner::confirm_inferred() {
    if (!learn) {
        pending_ = {};
        return false;
    }
    if (!pending_.active) return false;
    const Pending p = pending_;
    pending_ = {};
    bump(p.reading, p.surface, 1, true, p.level);
    register_word(p.reading, p.surface);
    return true;
}

bool UnknownWordLearner::confirm_inferred(const u16& reading, const u16& surface) {
    if (!learn) {
        pending_ = {};
        return false;
    }
    if (!pending_.active || reading.empty() || surface.empty()) return false;
    const Pending p = pending_;
    pending_ = {};
    bump(reading, surface, 1, true, p.level);
    register_word(reading, surface);
    return true;
}

void UnknownWordLearner::cancel_inferred() {
    pending_ = {};
}

// 組み立て中の run が、消して諦めた読みとちょうど一致しているか (次の入力を始める前に判定する)。
bool UnknownWordLearner::run_matches_abandoned() const {
    if (!learn || abandoned_reading_.empty() || run_readings_.empty()) return false;
    if (run_surfaces_.size() < 2 && !run_truncated_) return false;
    u16 reading;
    for (const auto& r : run_readings_) reading += r;
    return reading == abandoned_reading_;
}

// 変換せず消した読みを覚える。読みとして不正なら消す。
void UnknownWordLearner::note_abandoned_reading(const u16& reading) {
    if (!learn || !infer || !valid_reading(reading)) {
        abandoned_reading_.clear();
        return;
    }
    abandoned_reading_ = reading;
    abandoned_at_ = now ? now() : std::chrono::steady_clock::now();
    abandoned_commit_ = commit_seq_;
}

// 文の途中で確定した前の分を除いた、消した残りの読み。厳密な先頭一致と辞書の読みの区切りに使う。
void UnknownWordLearner::note_deleted_tail(const u16& reading) {
    if (!learn || !infer || reading.size() < 2 || reading.size() > 128 || !all_hiragana(reading)) {
        deleted_tail_.clear();
        deleted_at_ = {};
        return;
    }
    deleted_tail_ = reading;
    deleted_at_ = now ? now() : std::chrono::steady_clock::now();
}

void UnknownWordLearner::note_commit() {
    if (!learn) return;
    commit_seq_++;
}

// 確定済みの末尾を 1 字削る。末尾が全部ひらがななら対応が崩れるので false を返し、
// run は残す (呼び出し側が abandon_run する)。末尾の断片が 1 字なら run 全体を捨てる。
bool UnknownWordLearner::truncate() {
    if (!learn) {
        clear_run();
        return false;
    }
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
    if (!learn) {
        clear_run();
        return;
    }
    refresh();
    settle_tail(known);
    flush(known);
}

// 読みから表記を消す。読みに表記が残らなければ読みごと消す。
bool UnknownWordLearner::forget(const u16& reading, const u16& surface) {
    refresh();
    if (pending_.active && pending_.reading == reading && pending_.surface == surface) pending_ = {};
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

void UnknownWordLearner::unrecord(const std::vector<Undo>& us) {
    refresh();
    for (const auto& u : us) {
        Entry* e = find_entry(u.reading);
        if (!e) continue;
        auto it = std::find_if(e->surfaces.begin(), e->surfaces.end(), [&](const auto& s) { return s.word == u.surface; });
        if (it == e->surfaces.end()) continue;
        it->count -= u.add;
        it->inferred = u.inferred;
        it->level = Confidence(std::clamp(u.level, 0, int(Confidence::High)));
        dirty_ = true;
        if (it->count > 0) continue;
        e->surfaces.erase(it);
        if (e->surfaces.empty()) entries_.erase(entries_.begin() + (e - entries_.data()));
    }
    if (dirty_) version_++;
}

u16 inferred_notice(const u16& surface, const u16& reading) {
    return u"「" + surface + u"」を「" + reading + u"」で覚えますか";
}

}  // namespace shunti
