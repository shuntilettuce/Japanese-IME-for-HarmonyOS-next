#include "composer.h"
#include "typo_alts.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>

#include "datetime.h"
#include "tables.h"
#include "pos_classes.h"
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <unordered_map>

namespace shunti {
static bool camel(const u16& w);   // 2 字目以降に大文字があり小文字も混ざる英字の語 (下で)

// 変換で受け取る候補の数。10 では短い読み (き・かん) の単漢字が足りない (期・季・記が 11 位より後ろにある)
constexpr int kCandidates = 30;

namespace {

std::atomic<uint32_t> g_notice_seq{0};
uint32_t next_notice_id() { return ++g_notice_seq; }

bool is_digit(char16_t c) { return c >= u'0' && c <= u'9'; }
bool is_upper(char16_t c) { return c >= u'A' && c <= u'Z'; }
bool is_lower(char16_t c) { return c >= u'a' && c <= u'z'; }

u16 tail(const u16& s, size_t n) { return s.size() > n ? s.substr(s.size() - n) : s; }

bool contains(const std::vector<u16>& v, const u16& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
void push_unique(std::vector<u16>& v, const u16& s) {
    if (!s.empty() && !contains(v, s)) v.push_back(s);
}

u16 lower(u16 s) { for (auto& c : s) if (is_upper(c)) c = char16_t(c + 32); return s; }
u16 upper(u16 s) { for (auto& c : s) if (is_lower(c)) c = char16_t(c - 32); return s; }
u16 capital(u16 s) {
    s = lower(s);
    if (!s.empty() && is_lower(s[0])) s[0] = char16_t(s[0] - 32);
    return s;
}

u16 replace_all(u16 s, const u16& from, const u16& to) {
    for (size_t i = s.find(from); i != u16::npos; i = s.find(from, i + to.size())) s.replace(i, from.size(), to);
    return s;
}

// 挨拶はかな書きを 1 位に (スマホ版 preferGreetings と同じ決まり)
void prefer_greetings(const u16& target, std::vector<u16>& cands) {
    if (cands.empty()) return;
    const u16& top = cands[0];
    u16 trimmed = target;
    while (!trimmed.empty() && u16(u"、。！？!?ー〜").find(trimmed.back()) != u16::npos) trimmed.pop_back();
    struct Rule { const char16_t* kanji; const char16_t* kana; bool ok; };
    const Rule rules[] = {
        {u"今日は", u"こんにちは", target.find(u"こんにちは") != u16::npos && target.find(u"きょうは") == u16::npos},
        {u"今晩は", u"こんばんは", trimmed == u"こんばんは"},
    };
    for (auto& r : rules) {
        if (!r.ok || top.find(r.kanji) == u16::npos) continue;
        u16 fixed = replace_all(top, r.kanji, r.kana);
        cands.erase(std::remove(cands.begin(), cands.end(), fixed), cands.end());
        cands.insert(cands.begin(), fixed);
        return;
    }
}

// 括弧の全種類 (開き, 閉じ)。どの括弧も必ず打てるように、変換の候補はここから出す。
// スマホ版 ime/Brackets.ets・Android 版 Brackets.kt も同じ並び (変えるときは 3 つとも)
const char16_t* const BRACKETS[][2] = {
    {u"（", u"）"}, {u"(", u")"}, {u"「", u"」"}, {u"『", u"』"}, {u"【", u"】"}, {u"［", u"］"}, {u"[", u"]"},
    {u"｛", u"｝"}, {u"{", u"}"}, {u"〔", u"〕"}, {u"〈", u"〉"}, {u"《", u"》"}, {u"〖", u"〗"}, {u"〘", u"〙"},
    {u"〚", u"〛"}, {u"｢", u"｣"}, {u"＜", u"＞"}, {u"<", u">"}, {u"«", u"»"}, {u"‹", u"›"}, {u"“", u"”"},
    {u"‘", u"’"}, {u"〝", u"〟"}, {u"｟", u"｠"},
};

// 読みに合う括弧の候補 (スマホ版 bracketVariants と同じ決まり)。括弧 1 字 → 同じ側 (開き・閉じ) の全種類 (打った字が先頭)、
// かっこ → 全種類の組、かっこひらき・かっことじ → 開き・閉じの全種類。括弧でない読みは空
std::vector<u16> bracket_variants(const u16& reading) {
    std::vector<u16> opens, closes, out;
    for (auto& b : BRACKETS) {
        opens.push_back(b[0]);
        closes.push_back(b[1]);
    }
    if (reading == u"かっこ") {
        for (auto& b : BRACKETS) out.push_back(u16(b[0]) + b[1]);
        return out;
    }
    if (reading == u"かっこひらき") return opens;
    if (reading == u"かっことじ") return closes;
    // 記号 1 字も同じ扱いで、全角・半角の両方と仲間の記号を出す (MS-IME と同じく・で ／ /、￥ で ＼ \。ブログの報告 2026-11-02)
    static const char16_t* const MARKS[][5] = {
        {u"・", u"／", u"/"}, {u"、", u"，", u","}, {u"。", u"．", u"."}, {u"ー", u"－", u"-", u"―", u"‐"}, {u"～", u"〜", u"~"},
        {u"￥", u"＼", u"\\"}, {u"＊", u"*", u"※", u"×"}, {u"＂", u"\"", u"“", u"”"}, {u"＇", u"'", u"‘", u"’"},
    };
    if (reading.size() == 1 && !contains(opens, reading) && !contains(closes, reading)) {   // 括弧は下で全種類
        std::vector<u16> marks;
        for (auto& g : MARKS) {
            std::vector<u16> m;
            for (auto* x : g) if (x) m.push_back(x);
            if (contains(m, reading)) { marks = m; break; }
        }
        // ほかの記号は全角と半角 (！ と ! など)。英数字は変換の候補に出るので入れない
        const char16_t ch = reading[0];
        const char16_t half = ch >= 0xFF01 && ch <= 0xFF5E ? char16_t(ch - 0xFEE0) : ch;
        if (marks.empty() && half > 0x20 && half < 0x7F && !is_digit(half) && !((half | 0x20) >= u'a' && (half | 0x20) <= u'z'))
            marks = {u16(1, char16_t(half + 0xFEE0)), u16(1, half)};
        if (!marks.empty()) {
            out.push_back(reading);
            for (auto& m : marks) if (m != reading) out.push_back(m);
            return out;
        }
    }
    for (const std::vector<u16>* side : {&opens, &closes}) {
        if (!contains(*side, reading)) continue;
        out.push_back(reading);
        for (auto& c : *side) if (c != reading) out.push_back(c);
        break;
    }
    return out;
}

// 括弧の候補を入れる: 括弧 1 字なら同じ側の全種類を先頭から (打った字が 1 位)、かっこ などは 1 位の後ろに (すでにあれば引き上げて) 並べる
void add_brackets(const u16& reading, std::vector<u16>& cands) {
    std::vector<u16> br = bracket_variants(reading);
    if (br.empty()) return;
    if (br[0] == reading) {
        for (auto& c : cands) if (!contains(br, c)) br.push_back(c);
        cands = std::move(br);
        return;
    }
    // 辞書に下の方で入っている組 (（）「」 など) も 1 位の後ろへ引き上げる
    size_t at = std::min<size_t>(1, cands.size());
    for (auto& b : br) {
        auto it = std::find(cands.begin(), cands.end(), b);
        if (it != cands.end() && size_t(it - cands.begin()) < at) continue;
        if (it != cands.end()) cands.erase(it);
        cands.insert(cands.begin() + long(at++), b);
    }
}

bool is_kana_cp16(char16_t c) { return (c >= 0x3041 && c <= 0x3096) || (c >= 0x30A1 && c <= 0x30FA) || c == 0x30FC; }
bool is_kanji_cp16(char16_t c) { return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF); }
char16_t hira_cp16(char16_t c) { return c >= 0x30A1 && c <= 0x30FA ? char16_t(c - 0x60) : c; }
bool is_kana_reading16(const u16& r) {
    if (r.empty()) return false;
    for (char16_t c : r) if (!((c >= 0x3041 && c <= 0x3096) || c == 0x30FC)) return false;
    return true;
}
bool is_extra_surface16(const u16& s) {
    if (s.empty()) return false;
    bool word = false, latin = false, special = false, emoji = false;
    for (char16_t c : s) {
        const uint32_t x = uint32_t(c);
        if (is_kana_cp16(c) || is_kanji_cp16(c) || c == 0x3005 || c == 0x3007) word = true;
        if ((x >= 0xD800 && x <= 0xDFFF) || (x >= 0x2600 && x <= 0x27BF) || (x >= 0x2B00 && x <= 0x2BFF)) emoji = true;
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (x >= 0xFF21 && x <= 0xFF5A) ||
            (x >= 0x0370 && x <= 0x052F) || (x >= 0x0250 && x <= 0x02AF))
            latin = true;
        if (c == u'(' || c == u')' || c == u'[' || c == u']' || c == u'{' || c == u'}') special = true;
    }
    return !word && (emoji || latin || special);
}
bool uniform_kana_eq16(const u16& s, const u16& r) {
    if (s.empty()) return false;
    bool h = false, k = false;
    u16 norm;
    for (char16_t c : s) {
        if (!is_kana_cp16(c)) return false;
        if (c >= 0x30A1 && c <= 0x30FA) k = true;
        else if (c != 0x30FC) h = true;
        norm.push_back(hira_cp16(c));
    }
    if (h && k) return false;
    u16 rn;
    for (char16_t c : r) rn.push_back(hira_cp16(c));
    return norm == rn;
}
bool mixed_kana_script16(const u16& s) {
    bool h = false, k = false;
    for (char16_t c : s) {
        if (c >= 0x3041 && c <= 0x3096) h = true;
        else if (c >= 0x30A1 && c <= 0x30FA) k = true;
    }
    return h && k;
}
bool all_kanji16(const u16& s) {
    if (s.empty()) return false;
    for (char16_t c : s) if (!is_kanji_cp16(c)) return false;
    return true;
}
int shared_kanji16(const u16& a, const u16& b) {
    int n = 0;
    for (char16_t c : a)
        if (is_kanji_cp16(c) && std::find(b.begin(), b.end(), c) != b.end()) n++;
    return n;
}
bool trailing_kana_suffix16(const u16& c, const u16& r) {
    bool has_kanji = false;
    for (char16_t ch : c) has_kanji = has_kanji || is_kanji_cp16(ch);
    if (!has_kanji) return false;
    u16 tail;
    for (size_t i = c.size(); i-- > 0;) {
        if (!is_kana_cp16(c[i])) break;
        tail.insert(tail.begin(), hira_cp16(c[i]));
    }
    if (tail.size() < 2) return false;
    u16 rn;
    for (char16_t ch : r) rn.push_back(hira_cp16(ch));
    return rn.size() >= tail.size() && rn.compare(rn.size() - tail.size(), tail.size(), tail) == 0;
}
bool is_extra_suggestion_kind(int kind) { return kind == 4 || kind == 6 || kind == 7; }
bool is_variant_of_top16(const u16& r, const u16& top, const u16& c, const Converter* conv) {
    if (c == top) return true;
    if (is_extra_surface16(c)) return false;
    bool jp = false;
    for (char16_t ch : c) jp = jp || is_kana_cp16(ch) || is_kanji_cp16(ch) || ch == 0x3005 || ch == 0x3007;
    if (!jp) return false;
    if (!mixed_kana_script16(top) && uniform_kana_eq16(c, r)) return true;
    bool has_kanji = false;
    for (char16_t ch : c) has_kanji = has_kanji || is_kanji_cp16(ch);
    if (has_kanji) {
        const int shared = shared_kanji16(top, c);
        if (shared >= 2) return true;
        if (shared >= 1 && all_kanji16(top) && all_kanji16(c)) return true;
        if (trailing_kana_suffix16(c, r)) return true;
    }
    if (conv && (conv->same_variant_group(top, c) || conv->same_variant_group(r, c))) return true;
    return false;
}
void order_kana_extras16(const u16& r, std::vector<u16>& cands, const Converter* conv, const std::vector<u16>* fixed = nullptr) {
    if (!is_kana_reading16(r) || cands.size() < 2) return;
    const size_t lim = std::min<size_t>(cands.size(), 20);
    size_t last = 0;
    u16 anchor;
    for (size_t i = 1; i < lim; i++) {
        if (is_extra_surface16(cands[i])) continue;
        if (is_variant_of_top16(r, cands[0], cands[i], conv)) {
            last = i;
            anchor = cands[i];
        }
    }
    if (last == 0) return;
    std::vector<u16> early, kept;
    for (size_t i = 0; i < cands.size(); i++) {
        const bool fixed_extra = fixed && std::find(fixed->begin(), fixed->end(), cands[i]) != fixed->end();
        if (i > 0 && i < last && is_extra_surface16(cands[i]) && !fixed_extra) early.push_back(cands[i]);
        else kept.push_back(cands[i]);
    }
    if (early.empty()) return;
    size_t at = cands.size();
    for (size_t i = 0; i < kept.size(); i++)
        if (kept[i] == anchor) { at = i + 1; break; }
    if (at > kept.size()) at = kept.size();
    kept.insert(kept.begin() + long(at), early.begin(), early.end());
    cands.swap(kept);
}
}  // namespace

u16 greeting_fix(const u16& reading, const u16& surf) {
    if (reading.find(u"こんにちは") != u16::npos && reading.find(u"きょうは") == u16::npos) return replace_all(surf, u"今日は", u"こんにちは");
    return surf;
}

// 文の語のうち、読みの位置 r0 から始まる文節の頭の語の品詞 (接頭詞は飛ばす)。無ければ -1
static int head_lid(const std::vector<Word>& ws, size_t r0) {
    size_t r = 0;
    for (size_t i = 0; i < ws.size(); i++) {
        if (r == r0) {
            size_t k = i;
            while (k + 1 < ws.size() && ws[k].lid >= 0 && ws[k].lid < POS_CLASS_COUNT && POS_CLASSES[ws[k].lid] == '2') k++;
            return ws[k].lid;
        }
        if (r > r0) return -1;
        r += ws[i].reading.size();
    }
    return -1;
}

Composer::Composer(Converter* conv, Learning* learning, UserDict* dict, std::filesystem::path unknown_words)
    : conv_(conv), learning_(learning), dict_(dict), unknown_(std::move(unknown_words)) {
    // 品詞の記録の無い (前の版の) 学習の表記は、読みと表記だけで網をたどって品詞を決める (2026-11-06)
    if (learning_ && conv_) {
        // 辞書が同じなら品詞も同じなので Composer の間で共有 (別のスレッドの Composer もあるので鍵をかける)
        struct Cache { std::mutex m; std::unordered_map<u16, int> map; };
        static const auto shared_cache = std::make_shared<Cache>();
        auto cache = shared_cache;
        Converter* cv = conv_;
        learning_->set_lid_resolver([cv, cache](const u16& r, const u16& s) {
            u16 key = r;
            key.push_back(u'\t');
            key += s;
            {
                std::lock_guard<std::mutex> g(cache->m);
                auto it = cache->map.find(key);
                if (it != cache->map.end()) return it->second;
            }
            const std::vector<Word> ws = cv->path_pos(r, s);
            const int lid = ws.empty() ? -1 : head_lid(ws, 0);
            std::lock_guard<std::mutex> g(cache->m);
            if (cache->map.size() > 50000) cache->map.clear();
            cache->map[key] = lid;
            return lid;
        });
    }
    unknown_.on_known_assembly = [this](const u16& r, const u16& s) {
        if (learning_ && !quiet()) learning_->record(r, s, 2, u16(), -1);
    };
    unknown_.on_inferred = [this](const u16& r, const u16& s) {
        if (quiet() || !unknown_.has_pending_inferred()) return;
        notice_ = inferred_notice(s, r);
        notice_id_ = next_notice_id();
    };
    unknown_.has_word = [this](const u16& r, const u16& s) { return conv_ && conv_->has_word(r, s); };
    unknown_.on_register = [this](const std::vector<std::pair<u16, u16>>& items) {
        if (dict_) dict_->add_missing(items, UNKNOWN_WORD_PACK, "noun");
    };
}

bool Composer::unknown_known(const u16& reading, const u16& surface) {
    if (contains(unknown_.candidates(reading), surface)) return true;
    if (!conv_) return false;
    // 学習の印 (直前に確定した断片の表記) を入れずに確かめる。印を入れると、その断片の組み合わせが
    // 候補に上がって「変換で既に作れる語」と誤認され、未知語として覚えられない (HarmonyOS の canProduce と同じ)
    return contains(conv_->convert_plain(u16(), reading, kCandidates).cands, surface);
}

bool Composer::unknown_eligible(const u16& reading, const u16& surface) const {
    return !quiet() && unknown_.enabled() && options.learn_unknown_words && !reading.empty() && !surface.empty();
}

void Composer::unknown_sync() {
    if (!unknown_.enabled()) return;
    unknown_.learn = options.learn_unknown_words;
    unknown_.infer = options.infer_readings;
    if (!unknown_.learn) {
        if (unknown_.has_pending_inferred()) dismiss_inferred();
        unknown_.abandon_run();
        return;
    }
    if (!unknown_.infer && unknown_.has_pending_inferred()) dismiss_inferred();
}

void Composer::clear_notice() {
    notice_.clear();
    notice_id_ = next_notice_id();
}

void Composer::dismiss_inferred() {
    if (!unknown_.has_pending_inferred()) return;
    unknown_.cancel_inferred();
    clear_notice();
}

bool Composer::confirm_inferred() {
    if (!unknown_.confirm_inferred()) return false;
    unknown_save();
    clear_notice();
    rebuild_view();
    return true;
}

bool Composer::edit_inferred(const u16& reading, const u16& surface) {
    if (!unknown_.confirm_inferred(reading, surface)) return false;
    unknown_save();
    clear_notice();
    rebuild_view();
    return true;
}

void Composer::cancel_inferred() {
    unknown_.cancel_inferred();
    clear_notice();
    rebuild_view();
}

void Composer::unknown_observe_segment(const u16& reading, const u16& surface) {
    unknown_sync();
    if (!options.learn_unknown_words) return;
    const bool quasi = unknown_.is_quasi(reading, surface);
    if (unk_trace)
        unk_trace("observe_segment", reading, surface,
                  std::string("enabled=") + (unknown_.enabled() ? "1" : "0") + " quiet=" + (quiet() ? "1" : "0") +
                      " eligible=" + (unknown_eligible(reading, surface) ? "1" : "0") + " infer=" + (unknown_.infer ? "1" : "0") +
                      " quasi=" + (quasi ? "1" : "0"));
    if (quasi) unknown_.confirm_quasi(reading, surface);
    unknown_.observe(reading, surface, [this](const u16& r, const u16& s) { return unknown_known(r, s); });
}

void Composer::unknown_observe_frozen() {
    if (quiet() || !unknown_.enabled() || !options.learn_unknown_words) return;
    unknown_sync();
    for (const auto& f : frozen_) unknown_observe_segment(f.reading, f.surface);
}

void Composer::unknown_observe_tail(const u16& reading, const u16& surface) {
    if (!unknown_eligible(reading, surface) || contains(sugg_set_, surface) || is_completion(reading, surface)) return;
    unknown_observe_segment(reading, surface);
}

void Composer::unknown_save() {
    // 組み立てた読みが消した読みと合ったら、次の打鍵を待たずに確定のその場で判定する (知らせを確定の直後に出す)
    if (unknown_.enabled() && unknown_.run_matches_abandoned()) { unknown_end_run(); return; }
    if (unknown_.enabled()) unknown_.save();
}

void Composer::unknown_end_run() {
    if (!unknown_.enabled()) return;
    unknown_sync();
    unknown_.end_run([this](const u16& r, const u16& s) { return unknown_known(r, s); });
    unknown_save();
}

void Composer::unknown_abandon_run() {
    if (unknown_.enabled()) unknown_.abandon_run();
}

void Composer::unknown_note_commit() {
    if (!unknown_.enabled()) return;
    unknown_sync();
    unknown_.note_commit();
}

// 読みを消し切って確定せずに戻った: 消した読みを一度だけ覚える。
void Composer::unknown_note_abandoned() {
    if (!unknown_.enabled() || quiet() || composing_watermark_.empty()) {
        if (unk_trace)
            unk_trace("note_abandoned", composing_watermark_, u16(),
                      std::string("stored=0 enabled=") + (unknown_.enabled() ? "1" : "0") + " quiet=" + (quiet() ? "1" : "0") +
                          " watermark_len=" + std::to_string(composing_watermark_.size()));
        return;
    }
    unknown_sync();
    unknown_.note_abandoned_reading(composing_watermark_);
    if (unk_trace)
        unk_trace("note_abandoned", composing_watermark_, u16(),
                  std::string("stored=") + (unknown_.abandoned_reading() == composing_watermark_ ? "1" : "0") +
                      " infer=" + (unknown_.infer ? "1" : "0") + " enabled=1 quiet=0");
}

// 固定した前の分 (確定した所) を残して、残りの読みを消し切った: 残りの読みを覚える。
void Composer::unknown_note_deleted_tail() {
    if (!unknown_.enabled() || quiet() || frozen_.empty()) return;
    unknown_sync();
    if (!options.learn_unknown_words || !unknown_.infer) return;
    const u16 prefix = frozen_reading();
    if (prefix.empty() || composing_watermark_.size() <= prefix.size()) return;
    if (composing_watermark_.compare(0, prefix.size(), prefix) != 0) return;
    unknown_.note_deleted_tail(composing_watermark_.substr(prefix.size()));
}


// ---------------------------------------------------------------- キー

bool Composer::will_handle(const KeyEvent& ev) const { return will_handle_for(int(state_), post_.empty(), ev); }

// 状態だけから決める (別のプロセスの組み立てを使う PC 版の DLL が、手元に写した状態で判定する。12/06)
bool Composer::will_handle_for(int state, bool post_empty, const KeyEvent& ev) {
    const State st = State(state);
    if (ev.ctrl && !ev.alt && st == State::Convert && ev.key == Key::Delete) return true;   // 候補を消す
    if (ev.ctrl || ev.alt) return false;
    if (st == State::Idle) return ev.key == Key::Char || ev.key == Key::Space || (ev.key == Key::Tab && !ev.shift && !post_empty);
    return true;
}

// テンキーの直接入力で扱う字 (数字と + - * / .)
static bool numpad_direct_char(char16_t c) { return is_digit(c) || c == u'+' || c == u'-' || c == u'*' || c == u'/' || c == u'.'; }

bool Composer::press(const KeyEvent& ev) {
    if (!will_handle(ev)) return false;
    unknown_sync();
    if (unknown_.enabled() && unknown_.has_pending_inferred()) dismiss_inferred();
    last_commit_ = {};   // 取り消せるのは確定の直後だけ (このキーで確定したらまた覚える)
    bool handled = false;
    switch (state_) {
        case State::Idle:
            if (ev.key == Key::Tab) {   // 文の流れの続きを入れる (お疲れ様です -> 。 -> 本日の進捗報告です。)
                const u16 t = post_[0];
                commit_text(t);
                handled = true;
            } else if (ev.key == Key::Space) {   // 何も打っていないときの空白: 全角 (Shift で半角)
                bool full = ev.shift != options.space_fullwidth;
                if (options.space_literal && !history_.empty()) full = history_.back() >= 0x80;   // 前の字に合わせる
                commit_text(full ? u"　" : u" ");
                if (full) unknown_end_run();
                handled = true;
            } else if (ev.key == Key::Char) {
                if (ev.raw && options.numpad == 3 && numpad_direct_char(ev.ch)) {   // テンキーの直接入力: 打っていないときは半角のまますぐ確定
                    commit_text(u16(1, ev.ch));
                    handled = true;
                } else {
                    start_input();
                    type_char(ev.ch, ev.raw);
                    handled = true;
                }
            }
            break;
        case State::Input: handled = press_input(ev); break;
        case State::Convert: handled = press_convert(ev); break;
    }
    if (ev.key != Key::F9 && ev.key != Key::F10 && ev.key != Key::Muhenkan) last_f_ = Key::Char;
    if (ev.key == Key::Char && options.punct_commit) commit_at_punct();
    if (state_ == State::Input) after_input(ev.key == Key::Char);
    if (state_ == State::Convert && options.always_cands && !segs_.empty()) {
        if (!segs_[focus_].loaded) load_cands(focus_);
        cand_open_ = true;
    }
    rebuild_view();
    return handled;
}

void Composer::start_input() {
    // 消して諦めた読みを組み立て直し切っていたら、次の入力を始める前に判定して知らせる
    if (unknown_.enabled() && unknown_.run_matches_abandoned()) unknown_end_run();
    post_.clear();
    u16 c = context_ ? context_() : u16();
    ctx_ = tail(c.empty() ? history_ : c, options.ctx_max);
    // 行の先頭か (左が無い・改行の後。字下げの空白は飛ばす)。左の文を教えてくれないアプリでは先頭とみなす
    const size_t at = c.find_last_not_of(u" \t\u3000");
    line_head_ = at == u16::npos || c[at] == u'\r' || c[at] == u'\n' || c[at] == u'\v' || c[at] == 0x2028 || c[at] == 0x2029;
    state_ = State::Input;
    kana_.clear();
    caret_ = 0;
    romaji_.reset();
    raw_.clear();
    raw_valid_ = true;
    alpha_run_ = false;
    live_key_.clear();
    live_cands_.clear();
    live_read_.clear();
    live_pending_ = false;
    prev_segs_.clear();
    composing_watermark_.clear();
}

// 句読点の設定に合わせた . と , の字
char16_t Composer::punct_char(char16_t c) const {
    if (c == u',') return options.punct == 1 || options.punct == 3 ? u'，' : u'、';
    return options.punct == 1 || options.punct == 2 ? u'．' : u'。';
}

// 半角数字の直後に打った . と , の字 (before = その前の読み): 句読点の設定に合わせる。半角にした記号と、
// 行の先頭の番号 (1.りんご・10.みかん。2 桁まで) の . は半角のまま
char16_t Composer::punct_after_digit(char16_t c, const u16& before) const {
    if (options.half_symbols.find(c) != u16::npos) return c;
    if (c == u'.' && line_head_ && before.size() <= 2 && std::all_of(before.begin(), before.end(), is_digit)) return c;
    return punct_char(c);
}

// 半角数字の後に打った 。、(．，) の後に数字が続いた: 小数点・桁区切りなので半角に戻す (3。 + 1 → 3.1)。t の終わりを見る
static void punct_to_decimal(u16& t, size_t end) {
    if (end < 2 || !is_digit(t[end - 2])) return;
    char16_t& p = t[end - 1];
    if (p == u'。' || p == u'．') p = u'.';
    else if (p == u'、' || p == u'，') p = u',';
}

void Composer::insert(const u16& t) {
    kana_.insert(caret_, t);
    caret_ += t.size();
}


void Composer::type_kana(const u16& s) {
    if (s.empty()) return;
    last_commit_ = {};
    if (state_ == State::Convert) {   // 変換中に次の字: 確定してから (文脈は確定した文まで)
        u16 carry = ctx_;
        for (auto& x : segs_) carry += x.surface;
        commit_all();
        start_input();
        ctx_ = tail(carry, options.ctx_max);
        line_head_ = false;
    } else if (state_ == State::Idle) {
        start_input();
    }
    flush_romaji();
    raw_valid_ = false;
    for (char16_t c : s) {
        const bool mod = c == u'\uE000' || c == u'\uE001' || c == u'゛' || c == u'゜';   // 拗・修・濁点・半濁点: 前の字に付ける (kana_modify)
        if (mod && caret_ > 0 && kana_modify(kana_[caret_ - 1], c)) continue;
        if (c == u'\uE000' || c == u'\uE001') continue;   // 前の字が無い
        insert(u16(1, c));
    }
    after_input(true);
    rebuild_view();
}

void Composer::flush_romaji() {
    if (!romaji_.pending().empty()) insert(romaji_.flush());
}

void Composer::type_char(char16_t c, bool raw) {
    if (raw_valid_ && caret_ == kana_.size()) raw_.push_back(c);
    else raw_valid_ = false;
    if (raw) {   // テンキー: 詳細設定で半角・数字の設定に合わせる・全角 (直接入力は打っている間は半角を読みに足す)
        flush_romaji();
        const bool full = options.numpad == 2 || (options.numpad == 1 && options.digits_fullwidth);
        if (is_digit(c)) punct_to_decimal(kana_, caret_);
        insert(u16(1, full && c > 0x20 && c < 0x7F ? char16_t(c + 0xFEE0) : c));
        return;
    }
    char16_t prev = caret_ > 0 ? kana_[caret_ - 1] : 0;
    if (is_upper(c) && !options.caps_alpha) {   // 大文字はその字だけ英字のまま入れ、続く小文字はローマ字に戻る (IMEwo → IMEを)
        flush_romaji();
        insert(u16(1, c));
        return;
    }
    if (is_upper(c)) {                                     // 大文字: ここから英字のまま
        flush_romaji();
        alpha_run_ = true;
        insert(u16(1, c));
        return;
    }
    if (alpha_run_ && c != u' ' && c < 0x7F) {            // 英字の続き (記号も打ったまま)
        flush_romaji();
        insert(u16(1, c));
        return;
    }
    if (romaji_.pending().empty() && is_digit(prev) && (c == u'-' || c == u',' || c == u'.' || c == u':' || c == u'/')) {
        // 数の続きの記号 (03-1234・12:30・9/27)。. と , は文末かもしれないので句読点の設定に合わせておき、
        // 次に数字が来たら半角にする (3.14・1,000。punct_to_decimal)。前は「100。」も「100.」になっていた
        const bool mark = c == u'.' || c == u',';
        insert(u16(1, mark ? punct_after_digit(c, frozen_reading() + kana_.substr(0, caret_)) : c));
        return;
    }
    // - を半角にしていれば、ローマ字の長音 (ー) にせずそのまま (詳細設定の記号の全角/半角)
    if (c == u'-' && romaji_.pending().empty() && options.half_symbols.find(u'-') != u16::npos) {
        insert(u"-");
        return;
    }
    if (is_lower(c) || romaji_.accepts(c) || c == u'-') {
        // 打ち間違いを消して、ローマ字にならなかった英字 (子音) だけが残っているとき (「ps」→ s を消す → 「p」):
        // その英字を溜めている分に戻して、続けて打ったキーとつなぐ (p + a → ぱ)。つながる綴りになるときだけ
        if (romaji_.pending().empty() && is_lower(c)) {
            size_t n = 0;
            while (n < 3 && caret_ > n && is_lower(kana_[caret_ - 1 - n])) n++;
            for (; n > 0; n--) {
                u16 back = kana_.substr(caret_ - n, n);
                bool sokuon = n == 1 && back[0] == c && c != u'n' && u16(u"aiueo").find(c) == u16::npos;   // t + t → っt
                if (!romaji_.is_prefix(back + c) && !sokuon) continue;
                kana_.erase(caret_ - n, n);
                caret_ -= n;
                romaji_.unread(back);
                break;
            }
        }
        Romaji::Result r = romaji_.process(c);
        insert(r.committed);
        return;
    }
    flush_romaji();
    if ((c == 0x309B || c == 0x309C) && caret_ > 0) {   // かな入力の濁点・半濁点: 前のかなにつける (か + ゛ → が)
        char16_t p = kana_[caret_ - 1];
        const char16_t* voiced = u"かきくけこさしすせそたちつてとはひふへほ";
        const char16_t* semi = u"はひふへほ";
        if (c == 0x309B && u16(voiced).find(p) != u16::npos) { kana_[caret_ - 1] = char16_t(p + 1); return; }
        if (c == 0x309B && p == u'う') { kana_[caret_ - 1] = u'ゔ'; return; }
        if (c == 0x309C && u16(semi).find(p) != u16::npos) { kana_[caret_ - 1] = char16_t(p + 2); return; }
    }
    if (c > 0x20 && c < 0x7F && !is_digit(c) && options.half_symbols.find(c) != u16::npos) insert(u16(1, c));   // 半角にした記号
    else if (is_digit(c)) {
        punct_to_decimal(kana_, caret_);
        insert(u16(1, options.digits_fullwidth ? char16_t(c + 0xFEE0) : c));
    }
    else if (c == u',' || c == u'.') insert(u16(1, punct_char(c)));
    else insert(u16(1, japanese_symbol(c)));
}

// 入力中の読みを、見えている形で確定する (Enter・句読点で確定)
void Composer::commit_shown() {
    // ライブ変換: 見えている変換をそのまま確定する (打ちかけのローマ字を今流し込んだので、先に変換し直してから見る)
    if (options.live_display || options.space_literal) update_live();
    if (live_shown()) {
        u16 t = live_top_;
        log({"commit", kana_, t, ctx_, live_cands_, 0, {}, "live"});
        confirm_live(t);
        unknown_observe_frozen();
        unknown_observe_tail(kana_, t);
        unknown_save();
        commit_text(frozen_surface() + t);
        to_idle();
        return;
    }
    unknown_end_run();
    log({"raw", kana_, kana_, ctx_});
    confirm_frozen();
    confirm_learned(kana_, kana_, conv_ctx());
    commit_text(frozen_surface() + kana_);   // 固定した所は変換した形のまま
    to_idle();
}

// 句読点で確定 (設定。ブログの要望 2026-11-03): 読みの終わりに 、。(，．)！？ を打ったら、その句読点を添えて確定する。
// ライブ変換で見えていればその形で (Enter と同じ)、見えていなければ変換して 1 位で (空白 → Enter と同じ。かなのまま確定しない。
// ユーザー 2026-11-03)。変換中に打ったときは、選んでいた候補を確定してから句読点だけの入力になるので、それもすぐ確定する
void Composer::commit_at_punct() {
    if (state_ != State::Input || kana_.empty() || caret_ != kana_.size() || !romaji_.pending().empty()) return;
    // 感嘆符・疑問符でも文を切る (ユーザー 2026-11-03)。数字の後の . などは句読点にならないので続ける
    if (u16(u"、。，．！？!?").find(kana_.back()) == u16::npos) return;
    if (kana_.size() >= 2 && is_digit(kana_[kana_.size() - 2]) && u16(u"、。，．").find(kana_.back()) != u16::npos) return;   // 3.5 の途中かもしれない
    if (options.live_display || options.space_literal) update_live();
    if (!live_shown()) {
        convert_all();
        if (state_ == State::Convert) { commit_all(); return; }
    }
    commit_shown();
}

// 短縮よみで登録した語のうち、読みが合うもの (追加の辞書 userdict.d も。全角と半角の英数字・記号は同じとみなす。UserDict::lookup と同じ)
std::vector<u16> Composer::abbrev_words(const u16& reading) const {
    std::vector<u16> out;
    if (!dict_) return out;
    const u16 key = to_halfwidth_ascii(reading);
    for (auto* es : {&dict_->entries(), &dict_->extra_entries()})
        for (auto& e : *es)
            if (e.pos == "abbrev" && to_halfwidth_ascii(e.reading) == key) out.push_back(e.word);
    return out;
}

bool Composer::press_input(const KeyEvent& ev) {
    // 提案の列: Shift+↓ / Shift+Tab で入り、←→ / Tab / Shift+Tab で選び、Enter・空白で確定、Esc・↑ で戻る。ほかのキーは列を出てふつうに
    if (sugg_focus_ >= 0) {
        const int n = int(live_sugg_.size());
        switch (ev.key) {
            case Key::Right: case Key::Down:
                sugg_focus_ = (sugg_focus_ + 1) % std::max(1, n);
                return true;
            case Key::Left:
                sugg_focus_ = (sugg_focus_ + n - 1) % std::max(1, n);
                return true;
            case Key::Tab:
                sugg_focus_ = ev.shift ? (sugg_focus_ + n - 1) % std::max(1, n) : (sugg_focus_ + 1) % std::max(1, n);
                return true;
            case Key::Enter: case Key::Space:
                select_suggestion(sugg_focus_);
                return true;
            case Key::Escape: case Key::Up:
                sugg_focus_ = -1;
                return true;
            default:
                sugg_focus_ = -1;
                break;
        }
    }
    switch (ev.key) {
        case Key::Char:
            type_char(ev.ch, ev.raw);
            return true;
        case Key::Space:
            if (options.space_literal) {   // 空白を読みに入れて、変換を続ける (幅は確定・表示のときに前後で決める)
                flush_romaji();
                kana_.insert(caret_, 1, u' ');
                caret_++;
                if (raw_valid_ && caret_ == kana_.size()) raw_.push_back(u' ');
                else raw_valid_ = false;
                return true;
            }
            [[fallthrough]];
        case Key::Henkan:
            // 打ち間違いの直しがあるときは、文ごとの候補 (直しを 1 位に上げた・交互に混ぜた) のまま変換に入る。
            // 文節に分けると直しが候補に入らなかった (ユーザー 2026-10-14「win 版も訂正を普通の変換内に」)
            flush_romaji();
            update_live();
            if ((!typo_top_.empty() || !sugg_typo_.empty()) && !live_cands_.empty()) {
                enter_single(live_cands_[0], live_cands_, 0);
                first_cands_ = live_cands_;
                first_via_ = "space";
                return true;
            }
            convert_all();
            return true;
        case Key::Down:
        case Key::Tab:   // 打っている間の候補を選び始める。予測 (読みの続く語) があればそこから (MS-IME と同じ)
            flush_romaji();
            update_live();
            if (!live_cands_.empty()) {
                int sel = 0;
                pred_tab_.clear();
                if (ev.key == Key::Tab) {
                    // 短縮よみで登録した語も予測と一緒に回る (候補の先頭に出るが打っている間の 1 位にはしないので、予測から始めると飛ばしてしまう)
                    const std::vector<u16> abbrevs = live_pred_.empty() ? std::vector<u16>() : abbrev_words(kana_);
                    for (size_t i = 0; i < live_cands_.size(); i++)
                        if (contains(live_pred_, live_cands_[i]) || contains(abbrevs, live_cands_[i])) pred_tab_.push_back(int(i));
                }
                if (!pred_tab_.empty()) sel = pred_tab_[0];
                enter_single(live_cands_[sel], live_cands_, sel);
                first_cands_ = live_cands_;
                first_via_ = "live";
            }
            return true;
        case Key::Enter:
            flush_romaji();
            if (ev.shift && !live_sugg_.empty()) {   // Shift+Enter: 提案の 1 つ目で確定
                update_live();
                if (!live_sugg_.empty()) { select_suggestion(0); return true; }
            }
            commit_shown();
            return true;
        case Key::Escape:
            log({"clear", frozen_reading() + kana_ + romaji_.pending(), u16(), ctx_});
            if (!cancel_reconvert()) {
                unknown_note_abandoned();
                to_idle();
            }
            return true;
        case Key::Backspace: {
            const bool had_kana = !kana_.empty();
            heat_quiet_ = 4;   // 打ち間違いを消して打ち直す間は熱を足さない (12/15 ユーザー「タイポして打ち直すと超加熱される」)
            if (romaji_.pending().empty() && caret_ == 0) unfreeze_last();   // 固定した所を消す: 最後の文節を読みに戻す
            // 最後に打ったキーを取り消す: 打ったキー (raw_) から 1 キー抜いて、ローマ字を打ち直した形にする。キーの並びを使い続けられる
            // (英字の打ち分け・ローマ字の打ち間違いの直し)。以前は消すとキーの並びを捨てていて、それ以降英字が出なくなった。
            // minecraftt → minecraftっt の t を消すと minecraft に戻る (っ も t の分なので消える)。2026-10-23
            // 打ちかけのローマ字が無ければ、かなを 1 字ずつ消す (か を消して k が残らない。ユーザー 2026-10-29)。キーの並びはその字の分だけ縮める
            if (caret_ == kana_.size() && (romaji_.pending().empty() ? delete_last_char() : undo_last_key())) {
                // 打ち直しで戻せた
            } else if (!romaji_.pending().empty()) {
                romaji_.backspace();
                if (raw_valid_ && !raw_.empty()) raw_.pop_back();
            } else if (caret_ > 0) {
                kana_.erase(caret_ - 1, 1);
                caret_--;
                raw_valid_ = false;
            }
            // 小数の続きの数字を消した (3.1 → 3.): 文末かもしれないので、打ったときと同じ句読点に戻す
            if (caret_ >= 2 && caret_ == kana_.size() && romaji_.pending().empty() && is_digit(kana_[caret_ - 2])) {
                const char16_t p = kana_[caret_ - 1];
                if (p == u'.' || p == u',') kana_[caret_ - 1] = punct_after_digit(p, frozen_reading() + kana_.substr(0, caret_ - 1));
            }
            if (kana_.empty() && romaji_.pending().empty() && frozen_.empty()) {
                unknown_note_abandoned();
                to_idle();
            } else if (kana_.empty() && romaji_.pending().empty() && !frozen_.empty() && had_kana) {
                unknown_note_deleted_tail();
            }
            return true;
        }
        case Key::Delete: {
            const bool had_kana = !kana_.empty();
            flush_romaji();
            if (caret_ < kana_.size()) { kana_.erase(caret_, 1); raw_valid_ = false; }
            if (kana_.empty() && frozen_.empty()) {
                unknown_note_abandoned();
                to_idle();
            } else if (kana_.empty() && !frozen_.empty() && had_kana) {
                unknown_note_deleted_tail();
            }
            return true;
        }
        case Key::Left:
        case Key::Right:
            // 空白キーで変換しない (space_literal) ときは、矢印キーで文節に分ける変換に入る (ユーザー 2026-10-23「変換変更は矢印キーで起動
            // どうせ押すから」)。← は最後の文節、→ は最初の文節から。打っている字の中を動くのは Shift+矢印で
            if (options.space_literal && !ev.shift) {
                flush_romaji();
                update_live();
                convert_all();
                if (ev.key == Key::Left && !segs_.empty()) focus_ = segs_.size() - 1;
                return true;
            }
            if (ev.key == Key::Right) {
                flush_romaji();
                if (caret_ < kana_.size()) caret_++;
                return true;
            }
            flush_romaji();
            if (caret_ == 0) unfreeze_last();
            if (caret_ > 0) caret_--;
            return true;
        case Key::Home:
            flush_romaji();
            while (unfreeze_last()) {}
            caret_ = 0;
            return true;
        case Key::End:
            flush_romaji();
            caret_ = kana_.size();
            return true;
        case Key::F6: case Key::F7: case Key::F8: case Key::F9: case Key::F10: case Key::Muhenkan:
            flush_romaji();
            if (kana_.empty() && frozen_.empty()) { to_idle(); return true; }
            if (kana_.empty()) unfreeze_last();
            enter_single(kana_, {}, 0);
            first_via_ = "fkey";
            transform(ev.key);
            return true;
        case Key::Eisu:
            flush_romaji();
            alpha_run_ = !alpha_run_;
            return true;
        default:   // ↑・PageUp/Down: 入力中は入力欄に渡さない
            return true;
    }
}

// 候補の木の二股: 文節 i (区間の頭) から区間の終わりまでの文節を 1 つにまとめる (別の区切りの候補を選んだ)
bool Composer::fork_merge(size_t i) {
    Seg& s = segs_[i];
    int st = -tree_off_;
    for (size_t k = 0; k < i; k++) st += int(segs_[k].reading.size());
    for (auto& n : tree_) {
        if (n.fork.empty() || n.main.empty() || n.main.front().rs != st) continue;
        const int b = n.main.back().re;
        size_t j = i + 1;
        int e = st + int(s.reading.size());
        while (j < segs_.size() && e < b) e += int(segs_[j++].reading.size());
        if (e != b) return false;   // 区間の終わりが文節の切れ目でない (文節を伸び縮みさせた後など)
        s.own_reading = s.reading;
        s.own_tail_r = s.tail_r;
        s.own_tail_s = s.tail_s;
        s.merged.assign(segs_.begin() + long(i + 1), segs_.begin() + long(j));
        for (auto& m : s.merged) s.reading += m.reading;
        s.tail_r.clear();
        s.tail_s.clear();
        segs_.erase(segs_.begin() + long(i + 1), segs_.begin() + long(j));
        whole_.clear();
        return true;
    }
    return false;
}

// 候補を選び直した後: 別の区切りの候補に入った・出たら区間の文節をまとめる・戻す。
// まとめられなければ選び直さない。表記は後ろの文節の分まで含むので、そのままだと二重になる
void Composer::after_pick(int old) {
    if (segs_[focus_].fork_idx >= 0 && old == segs_[focus_].fork_idx && segs_[focus_].sel != old) fork_unmerge(focus_);
    Seg& s = segs_[focus_];   // 戻すと segs_ の場所が移ることがあるので、その後で取る
    if (s.fork_idx >= 0 && s.sel == s.fork_idx && old != s.fork_idx && !fork_merge(focus_)) {
        s.sel = old;
        s.surface = s.cands[size_t(old)];
        return;
    }
    if (s.sel != old) follow_after(focus_);
}

// 文節の候補を選び直したら、その後ろの文節を、選んだ表記を左の文脈にして変換し直す (ユーザー 2026-10-23「変換候補によって
// その後の後 (対応する動詞など) が変わることがある」。汽車で|帰社した → 汽車で|来社した のように後ろが前に合わせて変わる)。
// モデルに正しい文脈を渡し直すだけで、点の上書きはしない。後ろを一続きで変換し、区切りが今と同じ文節だけ表記を入れ替える
// (区切りが変わる所は触らない)。選び直した文節 (changed) と別の区切りでまとめた文節より後ろは見ない (そこで止める)
void Composer::follow_after(size_t i) {
    if (!options.follow || !conv_ || i + 1 >= segs_.size()) return;
    // 文節の自立語の読み (付属語を除いた所)
    auto head_reading = [](const Seg& s) { return s.reading.substr(0, s.reading.size() - std::min(s.reading.size(), s.tail_r.size())); };
    size_t end = i + 1;
    while (end < segs_.size() && !segs_[end].changed && segs_[end].own_reading.empty()) end++;
    if (end == i + 1) return;
    // 前が全部、空白で変換した直後と同じ (選び直して元に戻した): 後ろも元の表記に戻す (変換し直すと元と違うことがある)
    bool same = base_.size() == segs_.size();
    for (size_t k = 0; same && k <= i; k++) same = base_[k].first == segs_[k].reading && base_[k].second == segs_[k].surface;
    u16 rest;
    for (size_t k = i + 1; k < end; k++) rest += segs_[k].reading;
    if (same) {
        for (size_t k = i + 1; k < end; k++) {
            Seg& t = segs_[k];
            if (base_[k].first != t.reading || base_[k].second == t.surface) continue;
            t.surface = base_[k].second;
            t.cands.clear();
            t.scores.clear();
            t.loaded = false;
            t.sel = 0;
        }
        return;
    }
    std::vector<TreeNode> keep = std::move(last_tree_);   // 木は最初の変換のまま (表記の入れ替えは rebuild_view が木に映す)
    std::vector<Seg> again = convert_phrases(left_context(i + 1), rest, nullptr);
    last_tree_ = std::move(keep);
    size_t k = i + 1;
    for (auto& a : again) {
        if (k >= end || a.reading != segs_[k].reading) break;   // 区切りが変わった所から先は触らない
        Seg& t = segs_[k++];
        // 選び直した文節と同じ読みの文節は触らない (化学と|かがく: 前をなぞって 化学と化学 にしがち。対比の文で壊れる)
        if (a.surface == t.surface || head_reading(t) == head_reading(segs_[i])) continue;
        if (learning_ && learning_->hidden(t.reading, a.surface)) continue;   // 消した候補には替えない
        t.surface = a.surface;
        t.tail_r = a.tail_r;
        t.tail_s = a.tail_s;
        t.cands.clear();
        t.scores.clear();
        t.loaded = false;
        t.sel = 0;
        t.tree_k = 0;
        t.fork_idx = -1;
    }
}

void Composer::fork_unmerge(size_t i) {
    Seg& s = segs_[i];
    if (s.merged.empty() && s.own_reading.empty()) return;
    s.reading = s.own_reading;
    s.tail_r = s.own_tail_r;
    s.tail_s = s.own_tail_s;
    s.own_reading.clear();
    std::vector<Seg> rest = std::move(s.merged);
    s.merged.clear();
    segs_.insert(segs_.begin() + long(i + 1), rest.begin(), rest.end());
}

void Composer::drop_cand(Seg& s, size_t at) {
    if (at < s.scores.size()) s.scores.erase(s.scores.begin() + long(at));
    if (int(at) < s.tree_k) s.tree_k--;
    if (int(at) == s.fork_idx) s.fork_idx = -1;
    else if (int(at) < s.fork_idx) s.fork_idx--;
    s.cands.erase(s.cands.begin() + long(at));
}

bool Composer::press_convert(const KeyEvent& ev) {
    Seg& s = segs_[focus_];
    auto set_sel = [&](int i) {
        Seg& s = segs_[focus_];   // まとめた文節を戻すと segs_ の場所が移るので、そのつど取り直す
        if (!s.loaded) load_cands(focus_);
        if (s.cands.empty()) return;
        // 最後のページに入るなら、先に続きを読む (候補が途中で切れないように)
        if (i >= 0 && i / PAGE >= (int(s.cands.size()) - 1) / PAGE) load_more(focus_);
        // 上へは 1 位で止める (読み込んだ候補の最後に回り込むと、前にも後ろにも候補があって迷子になる。ユーザー 2026-11-05)
        if (i < 0) i = 0;
        int n = int(s.cands.size());
        const int old = s.sel;
        s.sel = ((i % n) + n) % n;
        s.surface = s.cands[size_t(s.sel)];
        s.changed = true;
        cand_open_ = true;
        after_pick(old);
    };
    switch (ev.key) {
        case Key::Char: {
            if (cand_open_ && ev.ch >= u'1' && ev.ch <= u'9') {   // 候補の窓の番号で選ぶ
                int idx = (s.sel / PAGE) * PAGE + (ev.ch - u'1');
                if (idx < int(s.cands.size())) {
                    set_sel(idx);
                    if (!options.always_cands) cand_open_ = false;
                }
                return true;
            }
            if (ev.raw && options.numpad == 3 && numpad_direct_char(ev.ch)) {   // テンキーの直接入力: 変換を確定してから数字をそのまま確定
                commit_all();
                commit_text(u16(1, ev.ch));
                return true;
            }
            // 変換中に次の字を打った: 確定してから打ち始める (文脈は確定した文まで)
            u16 carry = ctx_;
            for (auto& x : segs_) carry += x.surface;
            commit_all();
            start_input();
            ctx_ = tail(carry, options.ctx_max);
            line_head_ = false;
            type_char(ev.ch, ev.raw);
            return true;
        }
        case Key::Tab:
            // Tab で予測の候補に入ったときは、Tab・Shift+Tab で予測の候補の中だけを回る (普通の変換候補に移っていた。ブログの報告 2026-10-12)
            if (!pred_tab_.empty()) {
                auto it = std::find(pred_tab_.begin(), pred_tab_.end(), s.sel);
                const int m = int(pred_tab_.size());
                const int k = it == pred_tab_.end() ? 0 : int(it - pred_tab_.begin());
                set_sel(pred_tab_[size_t(((ev.shift ? k - 1 : k + 1) % m + m) % m)]);
                return true;
            }
            set_sel(ev.shift ? s.sel - 1 : s.sel + 1);
            return true;
        case Key::Space:
            // 空白キーで変換しない (space_literal) ときは、矢印キーで入った変換中でも空白を入れる: 確定してから
            // 何も打っていないときの空白 (前の字に合わせた幅) を入れる (ユーザー 2026-10-27)
            if (options.space_literal) {
                commit_all();
                return press(ev);
            }
            [[fallthrough]];
        case Key::Henkan:
        case Key::Down:
            pred_tab_.clear();   // ほかのキーで候補を動かしたら、普通の並びで
            set_sel(ev.shift && ev.key != Key::Down ? s.sel - 1 : s.sel + 1);
            return true;
        case Key::Up:
            set_sel(s.sel - 1);
            return true;
        case Key::PageDown:
            if (cand_open_) set_sel(std::min(int(s.cands.size()) - 1, (s.sel / PAGE + 1) * PAGE));
            return true;
        case Key::PageUp:
            if (cand_open_) set_sel(std::max(0, (s.sel / PAGE - 1) * PAGE));
            return true;
        case Key::Enter:
            commit_all();
            return true;
        case Key::CommitSeg:   // 部分確定 (ATOK・MS-IME の Ctrl+↓・Ctrl+N): 選んでいる文節までを確定する
            // shift つき = 修飾なしの ↓ に割り当てた: 候補を選び始めた後は、普通の ↓ と同じく次の候補へ
            if (ev.shift && s.changed) {
                pred_tab_.clear();
                set_sel(s.sel + 1);
                return true;
            }
            commit_front(focus_ + 1);
            return true;
        case Key::Escape:
            if (cand_open_ && !options.always_cands) cand_open_ = false;
            else if (!cancel_reconvert()) back_to_input();
            return true;
        case Key::Backspace:
            back_to_input();
            return true;
        case Key::Delete:   // Ctrl+Delete: 選んでいる候補を消す (MS-IME と同じ。読みのまま・カタカナは消さない)
            if (ev.ctrl && (learning_ || unknown_.enabled())) {
                if (!s.loaded) load_cands(focus_);
                if (s.cands.empty()) return true;
                const u16 x = s.cands[size_t(std::max(0, std::min(s.sel, int(s.cands.size()) - 1)))];
                if (x == s.reading || x == to_katakana(s.reading)) return true;
                if (!quiet()) {
                    if (learning_) learning_->hide(s.reading, x, !options.private_mode);
                    if (unknown_.enabled()) {
                        const bool forgot = unknown_.forget(s.reading, x);
                        if (dict_) dict_->remove_from_pack(s.reading, x, UNKNOWN_WORD_PACK);
                        if (forgot) unknown_save();
                    }
                }
                log({"hide", s.reading, x, left_context(focus_), s.cands, s.sel});
                const size_t at = size_t(std::find(s.cands.begin(), s.cands.end(), x) - s.cands.begin());
                if (int(at) == s.fork_idx) fork_unmerge(focus_);   // 別の区切りを消す: まとめた文節を先に戻す (ここから s は使えない)
                Seg& t = segs_[focus_];
                drop_cand(t, at);
                cand_open_ = true;
                set_sel(std::min(t.sel, int(t.cands.size()) - 1));
                // 詰めて別の区切りの候補に来た: 番号が変わらず after_pick がまとめないので、ここでまとめる (できなければ次の候補へ)
                if (t.sel == t.fork_idx && !fork_merge(focus_)) set_sel(t.sel + 1);
            }
            return true;
        case Key::Left:
        case Key::Right:
            if (ev.shift) { resize_focus(ev.key == Key::Left ? -1 : 1); return true; }
            cand_open_ = false;
            if (ev.key == Key::Left && focus_ > 0) focus_--;
            if (ev.key == Key::Right && focus_ + 1 < segs_.size()) focus_++;
            return true;
        case Key::Home:
            cand_open_ = false;
            focus_ = 0;
            return true;
        case Key::End:
            cand_open_ = false;
            focus_ = segs_.size() - 1;
            return true;
        case Key::F6: case Key::F7: case Key::F8: case Key::F9: case Key::F10: case Key::Muhenkan:
            transform(ev.key);
            return true;
        case Key::Eisu:
            back_to_input();
            flush_romaji();
            alpha_run_ = !alpha_run_;
            return true;
        default:
            return true;
    }
}

u16 Composer::sugg_note(const u16& x) const {
    if (contains(live_quasi_, x)) return u"組み立て中";
    // 候補の右に薄い字で添える種類 (Windows・Linux。スマホの青枠の代わり。2026-10-14)
    for (auto& pn : proof_notes_) if (pn.first == x) return pn.second;   // 校正: 理由 (二重敬語・慣用句・重言 …)
    if ((!typo_top_.empty() && x == typo_top_) || contains(sugg_typo_, x)) return u"もしかして";
    if (contains(date_cands_, x)) return u"日付";
    if (!contains(sugg_set_, x)) return u16();
    int k = 0;
    for (size_t i = 0; i < live_sugg_.size(); i++) if (live_sugg_[i] == x) { k = live_sugg_kinds_[i]; break; }
    if (k == 2) return u"日付";
    if (k == 3) return u"住所";
    if (k == 4) return u"英語";
    bool emoji = false, letters = false;
    for (char16_t c : x) {
        emoji = emoji || (c >= 0xD800 && c <= 0xDBFF) || (c >= 0x2600 && c <= 0x27BF);
        letters = letters || (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || c == u'ω' || c == u'∀' || c == u'´' || c == u'｀';
    }
    if (emoji) return u"絵文字";
    if (letters || x.size() >= 3) return u"顔文字";
    return u"記号";
}

void Composer::add_datetime(const u16& reading, std::vector<u16>& list, const u16& suffix, bool mark_existing) {
    std::vector<u16> ds = datetime_predict(reading, std::time(nullptr));
    for (auto& d : ds) {
        const u16 x = d + suffix;
        if (contains(list, x)) {
            if (!mark_existing) continue;
            if (!contains(date_cands_, x)) date_cands_.push_back(x);
            if (!contains(sugg_set_, x)) sugg_set_.push_back(x);
            continue;
        }
        list.push_back(x);
        date_cands_.push_back(x);
        sugg_set_.push_back(x);
    }
}

void Composer::stow_sugg(Seg& s) {
    s.sugg = live_sugg_;
    s.sugg_kinds = live_sugg_kinds_;
    s.sugg_typo = sugg_typo_;
    s.sugg_set = sugg_set_;
    s.date_cands = date_cands_;
    s.proof_notes = proof_notes_;
    s.typo_top = typo_top_;
    s.quasi = live_quasi_;
}

void Composer::activate_sugg(const Seg& s) {
    live_sugg_ = s.sugg;
    live_sugg_kinds_ = s.sugg_kinds;
    sugg_typo_ = s.sugg_typo;
    sugg_set_ = s.sugg_set;
    date_cands_ = s.date_cands;
    proof_notes_ = s.proof_notes;
    typo_top_ = s.typo_top;
    live_quasi_ = s.quasi;
    after_emoji_.clear();
}

void Composer::clear_sugg() {
    live_sugg_.clear();
    live_sugg_kinds_.clear();
    sugg_typo_.clear();
    sugg_set_.clear();
    date_cands_.clear();
    proof_notes_.clear();
    typo_top_.clear();
    live_quasi_.clear();
    after_emoji_.clear();
}

void Composer::sort_sugg_flow() {
    // 選んだことのある提案を、同じ種類の中で前に (スマホ版と同じ。2026-10-14)
    if (!flow || live_sugg_.size() <= 1) return;
    std::vector<size_t> ord(live_sugg_.size());
    for (size_t i = 0; i < ord.size(); i++) ord[i] = i;
    auto first_of = [&](int k) { return size_t(std::find(live_sugg_kinds_.begin(), live_sugg_kinds_.end(), k) - live_sugg_kinds_.begin()); };
    std::stable_sort(ord.begin(), ord.end(), [&](size_t x, size_t y) {
        const size_t gx = first_of(live_sugg_kinds_[x]), gy = first_of(live_sugg_kinds_[y]);
        if (gx != gy) return gx < gy;
        return flow->suggest_use(live_sugg_[x]) > flow->suggest_use(live_sugg_[y]);
    });
    std::vector<u16> s2;
    std::vector<int> k2;
    for (size_t i : ord) { s2.push_back(live_sugg_[i]); k2.push_back(live_sugg_kinds_[i]); }
    live_sugg_.swap(s2);
    live_sugg_kinds_.swap(k2);
}

void Composer::mix_sugg_cands(const u16& reading, std::vector<u16>& cands) {
    size_t delay_last = 0;
    u16 delay_anchor;
    const bool delay_extras = is_kana_reading16(reading) && !cands.empty();
    if (delay_extras) {
        const size_t lim = std::min<size_t>(cands.size(), 20);
        for (size_t i = 1; i < lim; i++) {
            if (is_extra_surface16(cands[i])) continue;
            if (is_variant_of_top16(reading, cands[0], cands[i], conv_)) {
                delay_last = i;
                delay_anchor = cands[i];
            }
        }
    }
    size_t at = 2;
    std::vector<size_t> delayed;
    for (size_t si = 0; si < live_sugg_.size(); si++) {
        const u16& s = live_sugg_[si];
        if (contains(cands, s)) continue;
        if (delay_last > 0 && is_extra_suggestion_kind(live_sugg_kinds_[si])) {
            delayed.push_back(si);
            continue;
        }
        if (live_sugg_kinds_[si] == 1) sugg_typo_.push_back(s);
        if (at > cands.size()) at = cands.size();
        cands.insert(cands.begin() + long(at), s);
        at += 2;
        sugg_set_.push_back(s);
    }
    if (!delayed.empty() && !delay_anchor.empty()) {
        auto it = std::find(cands.begin(), cands.end(), delay_anchor);
        size_t pos = it != cands.end() ? size_t(it - cands.begin()) + 1 : std::min<size_t>(cands.size(), delay_last + 1);
        for (size_t si : delayed) {
            const u16& s = live_sugg_[si];
            if (contains(cands, s)) continue;
            cands.insert(cands.begin() + long(pos++), s);
            sugg_set_.push_back(s);
        }
    }
}

void Composer::add_proof_fixes(std::vector<u16>& cands) {
    // 校正 (2026-11-28): 1 位の文に二重敬語・慣用句の誤り・重言があれば、直した文を 1 位の直後に。1 位は変えない・選んでも学習しない
    if (proof_ && options.proofread && !cands.empty()) {
        size_t pat = 1;
        for (auto& f : proof_->check(cands[0])) {
            if (contains(cands, f.text)) continue;
            cands.insert(cands.begin() + long(std::min(pat++, cands.size())), f.text);
            proof_notes_.push_back({f.text, f.reason});
            sugg_set_.push_back(f.text);
        }
    }
}

void Composer::append_seg_sugg(const Conversion& c, const u16& suffix, bool clear_first) {
    if (clear_first) {
        live_sugg_.clear();
        live_sugg_kinds_.clear();
        typo_top_.clear();
        after_emoji_.clear();
    }
    for (size_t i = 0; i < c.sugg.size(); i++) {
        const int kind = i < c.sugg_kinds.size() ? c.sugg_kinds[i] : 0;
        if (kind == 8) { typo_top_ = c.sugg[i] + suffix; continue; }   // 1 位にした打ち間違いの直し
        if (kind == 9) continue;   // 確定の後に出す絵文字は PC 版では出さない
        if (!c.cands.empty() && c.sugg[i] == c.cands[0]) continue;
        live_sugg_.push_back(c.sugg[i] + suffix);
        live_sugg_kinds_.push_back(kind);
    }
    sort_sugg_flow();
}

void Composer::add_latin_hint(const u16& reading, const u16& typed, const u16& suffix, std::vector<u16>& cands,
                              std::vector<u16>& fixed_extras, bool keep_first) {
    if (!dict_ || typed.empty()) return;
    const u16 k = latin_key(typed);
    u16 hit;
    bool keep_hit = false;
    if (k.size() >= 2) {
        hit = dict_->latin_find(k);
        keep_hit = !hit.empty();
    }
    if (hit.empty() && k.size() >= 2 && conv_) {
        u16 w = conv_->latin_word(k);
        // 記号を含む語 (Node.js・C++・user_id。12/06) も。打ったキーに記号があるので日本語の読みとはぶつからない
        if (camel(w) || w.find_first_of(u"/*@:;,\\_|!\"#$%&'.-+・･") != u16::npos) hit = w;
        // 小文字だけの英単語 (banana・openai など綴りが全部かなに読める語) も、読みのカタカナが辞書に語として無ければ 2 番目に
        if (hit.empty() && !w.empty() && k.size() >= 4 && !reading.empty() &&
            std::none_of(reading.begin(), reading.end(), [](char16_t c) { return c < 0x80; }) && !conv_->has_word(reading, to_katakana(reading)))
            hit = w;
        // 大文字を混ぜて打った語 (Revolution・GitHub) は、辞書にある英単語なら打った大文字小文字のまま 2 番目に
        if (!w.empty() && std::any_of(typed.begin(), typed.end(), [](char16_t c) { return c >= u'A' && c <= u'Z'; }) &&
            std::any_of(typed.begin(), typed.end(), [](char16_t c) { return c >= u'a' && c <= u'z'; })) {
            u16 t, keys;
            for (char16_t c : typed) if (c != u' ') keys += c;
            size_t ki = 0;
            for (char16_t c : w) {
                if (c == u' ') { t += c; continue; }
                const char16_t kc = ki < keys.size() ? keys[ki++] : c;
                const bool letter = (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
                t += letter && ((kc >= u'a' && kc <= u'z') || (kc >= u'A' && kc <= u'Z')) ? kc : c;
            }
            hit = t;
            keep_hit = true;
        }
    }
    if (hit.empty()) return;
    const u16 x = hit + suffix;
    if (keep_first && !cands.empty() && cands[0] == x) return;
    const bool top = !cands.empty() && cands[0] == x;   // もう 1 位 (LINE・YouTube) なら 2 番目に下げない
    auto it = std::find(cands.begin(), cands.end(), x);
    if (it != cands.end()) cands.erase(it);
    u16 keys;
    for (char16_t c : typed) if (c != u' ') keys += c;
    u16 bare;
    for (char16_t c : hit) if (c != u' ') bare += c;
    const bool exact = keys == bare && std::any_of(keys.begin(), keys.end(), [](char16_t c) { return c >= u'A' && c <= u'Z'; });
    const size_t at = !keep_first && (exact || top) ? 0 : 1;
    cands.insert(cands.begin() + long(std::min(at, cands.size())), x);
    if (exact && !keep_first) live_top_ = hit;
    if (keep_hit) fixed_extras.push_back(x);
}

void Composer::select_suggestion(int index) {
    if (state_ != State::Input || index < 0 || index >= int(live_sugg_.size())) return;
    flush_romaji();
    // 気分の絵文字・顔文字 (6) は絵文字だけが来る: 1 位の後ろに足す
    u16 t = frozen_surface() + (live_sugg_kinds_[size_t(index)] == 6 ? live_top_ : u16()) + live_sugg_[size_t(index)];
    {
        LogEvent e{"commit", frozen_reading() + kana_, t, ctx_, live_sugg_, index};
        e.extra = "suggest";
        log(e);
    }
    if (flow && !quiet()) flow->record_suggest(live_sugg_[size_t(index)]);
    commit_text(t);
    to_idle();
    rebuild_view();
}

void Composer::select_candidate(int index) {
    if (state_ == State::Input) {   // 打っている間の候補: それを確定する
        if (live_pending_ || index < 0 || index >= int(live_cands_.size())) return;   // 待っている間の候補は今の読みと合わない
        u16 c = live_cands_[size_t(index)];
        romaji_.reset();   // 候補は打ちかけの字を含まない読みのもの
        {
            LogEvent e{"commit", kana_, c, ctx_, live_cands_, index};
            e.segs = {c};
            e.extra = "live,mouse";
            log(e);
        }
        if (learning_ && !quiet() && !contains(sugg_set_, c) && !is_completion(kana_, c)) {
            learn_picked_words(c);
            new_learn_.push_back(learning_->record(kana_, c, 2, conv_ctx(), head_lid(conv_->path_pos(kana_, c), 0)));
        }
        unknown_observe_frozen();
        unknown_observe_tail(kana_, c);
        unknown_save();
        if (flow && !quiet() && contains(sugg_set_, c)) flow->record_suggest(c);
        commit_text(frozen_surface() + c);
        to_idle();
        rebuild_view();
        return;
    }
    if (state_ != State::Convert) return;
    Seg& s = segs_[focus_];
    if (index < 0 || index >= int(s.cands.size())) return;
    const int old = s.sel;
    s.sel = index;
    s.surface = s.cands[size_t(index)];
    s.changed = true;
    after_pick(old);
    const Seg& t = segs_[focus_];   // まとめた文節を戻すと segs_ の場所が移るので取り直す
    log({"bseg", t.reading, t.surface, left_context(focus_), t.cands, index, {}, "mouse"});
    if (!options.always_cands) cand_open_ = false;
    rebuild_view();
}

// ---------------------------------------------------------------- 打っている間の変換

// 語の並びの読みをつないだもの
static u16 frozen_prefix_reading(const std::vector<Word>& ws) {
    u16 r;
    for (const Word& w : ws) r += w.reading;
    return r;
}

// 字を打っている間は変換を待つ。消す・動かすなどのキーでは、今までどおりその場で変換する
void Composer::after_input(bool typed) {
    live_pending_ = typed && options.live_wait && options.live_display;
    if (state_ == State::Input && typed && !kana_.empty()) composing_watermark_ = frozen_reading() + kana_;
    if (!live_pending_) update_live();
}

bool Composer::flush_live() {
    if (!live_pending_) return false;
    live_pending_ = false;
    if (state_ == State::Input) {
        update_live();
        rebuild_view();
    }
    return true;
}

// 打っている間の変換を比べるキー: 文脈 + 読み。打ちかけの子音 (A/B の b・Don't の t・Revolution の n) だけ増えたときは読みが
// 変わらないので、打ったキー全体が英字の語に当たるときだけキーも足す (12/06)。リアルタイム変換を見せる判定も同じキーで比べる
// (印なしで比べて、1 打前の Revolutいお + n を見せていた。12/06 ユーザーの画面)
u16 Composer::live_key_now() const {
    u16 key = conv_ctx() + u'\x01' + kana_;
    if (raw_valid_ && !romaji_.pending().empty() && frozen_.empty() && conv_) {
        const u16 k = latin_key(raw_);
        if (k.size() >= 2 && ((dict_ && !dict_->latin_find(k).empty()) || !conv_->latin_word(k).empty())) key += u'\x02' + k;
    }
    return key;
}

void Composer::update_live() {
    // 打っている間の変換は、候補の窓 (live) かリアルタイム変換 (live_display) のどちらかで要る。窓とは別に選べる (ユーザー 2026-10-14)
    if (!(options.live || options.live_display) || state_ != State::Input || !conv_ || kana_.empty()) {
        live_cands_.clear();
        live_quasi_.clear();
        live_key_.clear();
        return;
    }
    u16 key = live_key_now();
    if (key == live_key_) return;
    auto perf_t = std::chrono::steady_clock::now();
    auto perf_mark = [&](const char* name) {   // 10ms 以上かかった段階だけ知らせる (12/06 初期ロードの調べ)
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - perf_t).count();
        if (perf_hook && ms >= 10) perf_hook(name, ms);
        perf_t = now;
    };
    sync_user_dict();
    perf_mark("live_userdict");
    if (!calibrated_) calibrate();
    perf_mark("live_calibrate");
    Conversion c;
    // 前の方の固定 (live_commit) をオフにしていると、長く打つほど 1 打ごとに読み全体を変換し直して打鍵が引っかかった
    // (132 字で 1 打 0.1 秒超・ブログの方の設定)。表示用には、前の結果の語の区切りのうち末尾から keep_ 字より前の分を使い回し、
    // 後ろだけを変換し直す (そこまでの表記を文脈にして)。スペースで変換するときは全体を変換するので、結果は変わらない
    size_t pre_r = 0;
    u16 pre_s;
    std::vector<Word> pre_w;
    if (!options.live_commit && caret_ == kana_.size() && kana_.size() > keep_ * 2) {
        for (const Word& w : live_words_) {
            if (pre_r + w.reading.size() + keep_ > kana_.size()) break;
            pre_r += w.reading.size();
            pre_s += w.surface;
            pre_w.push_back(w);
        }
        if (pre_r == 0 || kana_.compare(0, pre_r, frozen_prefix_reading(pre_w)) != 0) pre_r = 0;
    }
    // 句読点 (、。！？) の前は、句読点を打ったときに見えていた変換のまま (打つと前の方が変換し直されて、良かった変換が
    // 変わってしまった。ブログの報告 2026-11-02)。前の結果の語のうち、句読点で終わる所か、句読点を打つ直前の全体までを使い回す
    auto punct = [](char16_t ch) { return u16(u"、。！？!?").find(ch) != u16::npos; };
    if (pre_r == 0 && caret_ == kana_.size() && !live_top_.empty() && live_key_ == conv_ctx() + u'\x01' + live_read_ &&
        kana_.compare(0, live_read_.size(), live_read_) == 0) {
        size_t r = 0;
        u16 s;
        std::vector<Word> w;
        for (const Word& x : live_words_) {
            if (x.reading.empty() || r + x.reading.size() >= kana_.size()) break;
            r += x.reading.size();
            s += x.surface;
            w.push_back(x);
            // 句読点の後 (続く字が句読点でない所)、または後ろが句読点だけになる所 (打った句読点の手前)。。。。 などの続きは分けない
            const bool rest_punct = std::all_of(kana_.begin() + long(r), kana_.end(), punct);
            const bool at_punct = (punct(kana_[r - 1]) && !punct(kana_[r])) || (!punct(kana_[r - 1]) && rest_punct);
            if (at_punct && live_top_.compare(0, s.size(), s) == 0 && kana_.compare(0, r, frozen_prefix_reading(w)) == 0) {   // 見えていた 1 位と同じ語の並びのときだけ
                pre_r = r;
                pre_s = s;
                pre_w = w;
            }
        }
    }
    if (pre_r > 0) {
        prime_keys(kana_.substr(pre_r));
        Conversion t = conv_->convert(conv_ctx() + pre_s, kana_.substr(pre_r), kCandidates);
        typo_spans_.clear();
        for (auto& sp : conv_->typo_spans()) typo_spans_.push_back({sp.first + int(pre_r), sp.second + int(pre_r)});
        for (auto& x : t.cands) c.cands.push_back(pre_s + x);
        c.words = pre_w;
        c.words.insert(c.words.end(), t.words.begin(), t.words.end());
        std::vector<TreeWord> head;   // 候補の道も文全体の位置にそろえる (候補を選んだときの語の学習が見る)
        int at = 0;
        for (const Word& w : pre_w) {
            TreeWord tw;
            tw.surface = w.surface;
            tw.rs = at;
            at += int(w.reading.size());
            tw.re = at;
            head.push_back(tw);
        }
        for (auto& p : t.paths) {
            std::vector<TreeWord> q = head;
            for (TreeWord w : p) {
                w.rs += int(pre_r);
                w.re += int(pre_r);
                q.push_back(std::move(w));
            }
            c.paths.push_back(std::move(q));
        }
        c.sugg = t.sugg;
        c.sugg_kinds = t.sugg_kinds;
    } else {
        prime_keys(kana_);
        c = conv_->convert(conv_ctx(), kana_, kCandidates);
        typo_spans_ = conv_->typo_spans();
    }
    perf_mark("live_convert");
    live_paths_ = c.paths;
    apply_learned_words(c, conv_ctx());
    fix_homophones(conv_ctx(), c);
    drop_hidden(kana_, c);
    perf_mark("live_learned");
    live_words_ = c.words;
    heat_update(c);
    if (options.live_commit && caret_ == kana_.size() && !alpha_run_ && live_commit(c)) {
        // ふりがなの熱も、固定した前の方の分だけ前を削ってそろえる。そろえないと、字の位置がずれて後ろの字ばかり熱くなった (12/15)
        heat_.erase(heat_.begin(), heat_.begin() + long(std::min(heat_.size(), froze_r_)));
        {
            std::vector<Word> rest;
            size_t r = 0;
            for (const Word& w : heat_prev_) { if (r >= froze_r_) rest.push_back(w); r += w.reading.size(); }
            heat_prev_.swap(rest);
        }
        // 前の方を固定した: 残りは今の変換の後ろをそのまま見せる。前は残りを変換し直していて、固定する打鍵だけ
        // 変換 2 回分 (32 字で 70〜100ms) かかった。固定した文を文脈にした変換は次の打鍵で行う
        if (!tail_after_freeze(c)) {
            update_live();
            return;
        }
        live_paths_ = c.paths;
        live_words_ = c.words;
        key = conv_ctx() + u'\x01' + kana_;
        std::vector<std::pair<int, int>> spans;
        for (auto& sp : typo_spans_)
            if (sp.first >= int(froze_r_)) spans.push_back({sp.first - int(froze_r_), sp.second - int(froze_r_)});
        typo_spans_.swap(spans);
    }
    live_key_ = key;
    live_read_ = kana_;
    sugg_focus_ = -1;
    live_sugg_.clear();
    live_sugg_kinds_.clear();
    typo_top_.clear();
    after_emoji_.clear();
    for (size_t i = 0; i < c.sugg.size(); i++) {
        if (i < c.sugg_kinds.size() && c.sugg_kinds[i] == 8) { typo_top_ = c.sugg[i]; continue; }   // 1 位にした打ち間違いの直し
        if (i < c.sugg_kinds.size() && c.sugg_kinds[i] == 9) { after_emoji_.push_back(c.sugg[i]); continue; }   // 確定の後に出す絵文字
        if (!c.cands.empty() && c.sugg[i] == c.cands[0]) continue;
        live_sugg_.push_back(c.sugg[i]);
        live_sugg_kinds_.push_back(i < c.sugg_kinds.size() ? c.sugg_kinds[i] : 0);
    }
    sort_sugg_flow();
    std::vector<u16> cands = c.cands;
    std::vector<u16> fixed_extras;
    if (unknown_.enabled()) {
        size_t at = std::min<size_t>(1, cands.size());
        for (auto& x : unknown_.candidates(kana_))
            if (!contains(cands, x)) {
                cands.insert(cands.begin() + long(at++), x);
            }
    }
    add_brackets(kana_, cands);   // 学習の並べ替えより前に (よく選ぶ括弧が上に来るように)
    if (learning_) cands = learning_->apply_order(kana_, cands);
    prefer_greetings(kana_, cands);
    // 短縮よみ (よ → よろしくお願いします) は打っている途中の 1 位にしない (「よろこんで」の「よ」で一瞬出た。ブログの報告 2026-10-24)。
    // 候補には残し、空白で変換したときは 1 位 (単発で変換したときだけ出る)
    if (dict_ && cands.size() > 1) {
        auto abbrev_top = [&](const std::vector<UserDict::Entry>& es) {
            for (auto& e : es)
                if (e.pos == "abbrev" && e.reading == kana_ && cands[0] == e.word) return true;
            return false;
        };
        if (abbrev_top(dict_->entries()) || abbrev_top(dict_->extra_entries()))   // 追加の辞書 (userdict.d) の短縮よみも
            std::rotate(cands.begin(), cands.begin() + 1, cands.begin() + 2);
    }
    live_top_ = cands.empty() ? kana_ : cands[0];
    // 予測 (スマホ版と同じ置き方): 決まり文句は先頭に、読みの続く語 (学習した語・辞書の語) は 1 位の直後に 3 つまで
    const Phrase2* phrase = nullptr;
    for (auto& p : PREDICTIVE_PHRASES) {
        u16 r = p.reading;
        if (kana_.size() >= size_t(p.min_prefix) && kana_.size() < r.size() && r.compare(0, kana_.size(), kana_) == 0) { phrase = &p; break; }
    }
    live_pred_.clear();
    live_phrase_ = phrase ? u16(phrase->text) : u16();
    if (kana_.size() >= 2) {
        std::vector<u16> comp;
        if (learning_) for (auto& x : learning_->completions(kana_, 2)) push_unique(comp, x);
        for (auto& x : conv_->complete(kana_, 4)) push_unique(comp, x);
        // 文の途中: 最後の文節が付属語の無い語なら、その表記で始まる長い語に替えた文も (新しいスマート → 新しいスマートフォン)。
        // 表記まで続く語だけ (開始 → 会社 のような読みだけの続きは、文の中では邪魔になる) (ユーザー 2026-12-24)
        const std::vector<Phrase> ph = group_phrases(live_words_);
        if (ph.size() >= 2) {
            const Phrase& p = ph.back();
            const size_t n = p.surface.size();
            if (p.reading.size() >= 3 && p.head_r == p.reading.size() && live_top_.size() > n && live_top_.compare(live_top_.size() - n, n, p.surface) == 0) {
                std::vector<u16> tail_comp;
                if (learning_) tail_comp = learning_->completions(p.reading, 2);
                for (auto& x : conv_->complete(p.reading, 8)) push_unique(tail_comp, x);
                for (auto& x : tail_comp)
                    if (x.size() > n && x.compare(0, n, p.surface) == 0 && !(learning_ && learning_->hidden(p.reading, x)))
                        push_unique(comp, live_top_.substr(0, live_top_.size() - n) + x);
            }
        }
        size_t at = std::min<size_t>(1, cands.size());
        int inserted = 0;
        for (auto& x : comp) {
            if (inserted >= 3) break;
            if (contains(cands, x) || (phrase && x == phrase->text)) continue;
            if (learning_ && learning_->hidden(kana_, x)) continue;
            cands.insert(cands.begin() + long(at++), x);
            live_pred_.push_back(x);
            inserted++;
        }
    }
    if (phrase) {
        u16 t = phrase->text;
        cands.erase(std::remove(cands.begin(), cands.end(), t), cands.end());
        cands.insert(cands.begin(), t);
    }
    if (dict_) {   // ユーザー辞書に登録した語は先頭に
        std::vector<u16> user = dict_->lookup(kana_);
        // 登録した語どうしは選んだ回数の多い順 (前は登録順のままで、学習が効かなかった。ブログの報告 2026-10-18)
        if (learning_ && user.size() > 1) user = learning_->apply_order(kana_, user);
        for (auto it = user.rbegin(); it != user.rend(); ++it) {
            cands.erase(std::remove(cands.begin(), cands.end(), *it), cands.end());
            cands.insert(cands.begin(), *it);
            if (*it == live_phrase_) live_phrase_.clear();   // 自分で登録した語なら予測として除かない
        }
    }
    if (cands.empty()) cands.push_back(kana_);
    // 提案は別の行をやめて候補に混ぜる (種類は View::cand_notes で右に添える) (スマホ版と同じ。ユーザー 2026-10-14)。選んでも学習はしない
    // 候補と交互に 1 つずつ (2 位の後ろから): ひと固めにすると惜しい 2 位以降が遠くなった (ユーザー 2026-10-14)
    sugg_set_.clear();
    sugg_typo_.clear();
    date_cands_.clear();
    proof_notes_.clear();
    mix_sugg_cands(kana_, cands);
    // 校正 (2026-11-28): 1 位の文に二重敬語・慣用句の誤り・重言があれば、直した文を 1 位の直後に。1 位は変えない・選んでも学習しない
    add_proof_fixes(cands);
    add_datetime(kana_, cands);   // 日付・時刻の候補は最後の方に (きょう→今日 は 1 位のまま)
    // ユーザー辞書の英字の語: 打ったキー (小文字・空白なし) が綴りと同じなら 2 番目に (sakura → さくら・Sakura。2026-10-23)。
    // 綴りが全部かなに読めると (sakura・shuntilettuce) 英字の辺ができないので、ここで出す
    if (dict_ && raw_valid_ && !raw_.empty() && frozen_.empty())
        add_latin_hint(kana_, raw_, u16(), cands, fixed_extras, false);
    live_quasi_.clear();
    if (unknown_.enabled()) {
        live_quasi_ = unknown_.quasi_candidates(kana_);
        for (auto& x : live_quasi_)
            if (!contains(cands, x)) cands.push_back(x);
    }
    order_kana_extras16(kana_, cands, conv_, &fixed_extras);
    live_cands_ = std::move(cands);
}

std::vector<Word> Composer::take_words(const std::vector<Word>& words, size_t& at, const Phrase& p) {
    std::vector<Word> out;
    for (size_t r = 0; r < p.reading.size() && at < words.size(); r += words[at++].reading.size()) out.push_back(words[at]);
    return out;
}

// 長い入力の前の方を固定する (スマホ版 AiConverter.maybeFreeze と同じ決まり、既定の保留と同じ見せ方)。固定したら true。
// 以前は入力欄に確定していた (次々確定) が、文節で直せなくなるのでやめた (2026-10-09 ユーザー)
bool Composer::live_commit(const Conversion& c) {
    if (c.cands.empty() || c.words.size() < 2) {
        prev_segs_.clear();
        return false;
    }
    const u16& top = c.cands[0];
    size_t cum_r = 0, cum_s = 0, freeze_end = 0, freeze_len = 0;
    std::map<size_t, u16> segs;
    for (size_t i = 0; i + 1 < c.words.size(); i++) {   // 最後の語は確定しない
        if (learning_ && learning_->hidden(c.words[i].reading, c.words[i].surface)) break;   // 消した語は固めない (スペースで別の候補に替えられるように)
        cum_r += c.words[i].reading.size();
        cum_s += c.words[i].surface.size();
        u16 surf = top.substr(0, std::min(cum_s, top.size()));
        segs[cum_r] = surf;
        bool punct = u16(u"、。！？!?").find(kana_[cum_r - 1]) != u16::npos;
        auto it = prev_segs_.find(cum_r);
        bool stable = it != prev_segs_.end() && it->second == surf;
        if (cum_r + keep_ <= kana_.size() && (stable || punct)) {
            freeze_end = cum_r;
            freeze_len = cum_s;
        }
    }
    prev_segs_ = std::move(segs);
    if (!freeze_end) return false;
    froze_r_ = freeze_end;
    froze_s_ = freeze_len;
    // 固定する語を文節にまとめて頭の文節にする (挨拶のかな書きも当てる: ここで「今日は」が固まらないように)
    // 前に固定した最後の文節も含めてまとめ直す (固定は語の切れ目で起きるので、続く付属語が別の文節になっていた: 台風|が)
    std::vector<Word> fw;
    size_t held = 0;
    if (!frozen_.empty() && !frozen_.back().words.empty()) {
        fw = std::move(frozen_.back().words);
        held = frozen_.back().surface.size();
        frozen_.pop_back();
    }
    size_t rr = 0;
    for (auto& w : c.words) {
        if (rr >= freeze_end) break;
        fw.push_back(w);
        rr += w.reading.size();
    }
    u16 fs;
    size_t wi = 0;
    for (auto& p : group_phrases(fw)) {
        Seg s{p.reading, greeting_fix(p.reading, p.surface)};
        s.words = take_words(fw, wi, p);
        if (p.head_r < p.reading.size() && p.head_s < p.surface.size()) {
            s.tail_r = p.reading.substr(p.head_r);
            s.tail_s = p.surface.substr(p.head_s);
        }
        fs += s.surface;
        frozen_.push_back(std::move(s));
    }
    fs.erase(0, held);
    {
        std::vector<u16> cs(c.cands.begin(), c.cands.begin() + long(std::min<size_t>(c.cands.size(), 5)));
        LogEvent e{"auto", kana_.substr(0, freeze_end), fs, ctx_, cs, -1};
        e.extra = "hold," + to_utf8(kana_.substr(freeze_end));   // 固定 (入力欄には確定しない)、まだ固定していない残りの読み
        log(e);
    }
    kana_.erase(0, freeze_end);
    caret_ -= std::min(caret_, freeze_end);
    // 打ったキーの並び (raw_) は固定した所の分も持ったまま (読み = 固定した読み + kana_ の対応は崩れない)。以前はここで捨てていて、
    // 固定のあとは Backspace の打ち直し・キーの並びを使う打ち間違いの直しと英字の打ち分けが効かなくなっていた (ユーザー 2026-10-27)
    prev_segs_.clear();
    live_key_.clear();
    return true;
}

// 固定した後の残り (kana_) の変換を、固定する前の変換 c の後ろから作る。候補は頭が固定した表記と同じものだけ、
// 経路は固定した所をまたがないものだけ残す。作れなければ (1 位が残らない) false
bool Composer::tail_after_freeze(Conversion& c) const {
    if (c.cands.empty() || froze_s_ > c.cands[0].size()) return false;
    const u16 head = c.cands[0].substr(0, froze_s_);
    auto strip = [&](std::vector<u16>& v, std::vector<int>* kinds) {
        std::vector<u16> out;
        std::vector<int> ok;
        for (size_t i = 0; i < v.size(); i++) {
            if (v[i].size() <= froze_s_ || v[i].compare(0, froze_s_, head) != 0) continue;
            out.push_back(v[i].substr(froze_s_));
            if (kinds && i < kinds->size()) ok.push_back((*kinds)[i]);
        }
        v.swap(out);
        if (kinds) kinds->swap(ok);
    };
    strip(c.cands, nullptr);
    strip(c.sugg, &c.sugg_kinds);
    size_t r = 0, i = 0;
    while (i < c.words.size() && r < froze_r_) r += c.words[i++].reading.size();
    if (c.cands.empty() || r != froze_r_) return false;
    c.words.erase(c.words.begin(), c.words.begin() + long(i));
    std::vector<std::vector<TreeWord>> paths;
    for (auto& p : c.paths) {
        std::vector<TreeWord> q;
        bool cross = false;
        for (TreeWord w : p) {
            if (w.re <= int(froze_r_)) continue;
            if (w.rs < int(froze_r_)) { cross = true; break; }
            w.rs -= int(froze_r_);
            w.re -= int(froze_r_);
            q.push_back(std::move(w));
        }
        if (!cross) paths.push_back(std::move(q));
    }
    c.paths.swap(paths);
    c.tree.clear();
    return true;
}

// 文節の読みを学習で覚えた表記に置き換える (空白で変換するときの convert_phrases と同じ決まり)。
// 置き換えた文を 1 位に、元の 1 位は 2 位に残す。c.paths は置き換える前の経路のまま
// 学習の記録の表記が、その読みから書けるか (網に経路がある、または読みの半角カナ)。読みと表記のずれた記録
// (予測の補いを選んだ ひだり → 左側・崩れた 打ち分怪我) を当てない・網に入れないため (ユーザー 2026-11-15)
bool Composer::writable(const u16& reading, const u16& surface) const {
    return conv_ && (!conv_->path_pos(reading, surface).empty() || surface == to_halfwidth_kana(reading));
}

void Composer::apply_learned_words(Conversion& c, const u16& ctx) {
    if (!learning_ || c.cands.empty() || c.words.empty()) return;
    std::vector<Word> out;
    u16 left = ctx, sentence;
    bool changed = false;
    size_t i = 0;
    for (auto& p : group_phrases(c.words)) {
        const size_t first = i;
        for (size_t r = 0; r < p.reading.size(); r += c.words[i++].reading.size()) {}
        const u16 t = learning_->top(p.reading, left, c.words[first].lid);
        // 読みから書けない表記の記録 (読みと表記のずれ) は当てない (ユーザー 2026-11-15)
        if (!t.empty() && t != p.surface && writable(p.reading, t)) {
            Word w = c.words[first];
            w.reading = p.reading;
            w.surface = t;
            w.rid = c.words[i - 1].rid;
            w.pass = false;
            out.push_back(std::move(w));
            changed = true;
        } else {
            out.insert(out.end(), c.words.begin() + long(first), c.words.begin() + long(i));
        }
        const u16& s = t.empty() ? p.surface : t;
        left += s;
        sentence += s;
    }
    if (!changed) return;
    c.cands.erase(std::remove(c.cands.begin(), c.cands.end(), sentence), c.cands.end());
    c.cands.insert(c.cands.begin(), sentence);
    c.words = std::move(out);
}

// 変換の速さを測って、固定せずに AI 変換に渡す字数を決める (最初に打ったときに 1 回。決まった読みを 3 回変換して速い方の時間)。
// 1 回の変換を BUDGET_MS に収める長さ (時間は読みの長さにほぼ比例) を KEEP〜KEEP_MAX で。遅い PC はスマホ版と同じ 8 字、
// 速い PC は 32 字まで渡して、長い文脈で変換させる
void Composer::calibrate() {
    calibrated_ = true;
    if (!conv_) return;
    static const char16_t* R = u"きょうはとてもいいてんきなのでこうえんまでさんぽにいってみようとおもいます";   // 36 字
    constexpr double BUDGET_MS = 40;
    const u16 r(R);
    double best = 1e9;
    for (int i = 0; i < 3; i++) {
        auto t0 = std::chrono::steady_clock::now();
        conv_->convert(u16(), r, kCandidates);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (i > 0) best = std::min(best, ms);   // 1 回目は読み込み・温まりを含むので数えない
    }
    size_t n = best > 0 ? size_t(double(r.size()) * BUDGET_MS / best) : KEEP_MAX;
    keep_ = std::clamp(n, KEEP, KEEP_MAX);
    LogEvent e{"diag", u16(), u16(), u16()};
    e.extra = "keep=" + std::to_string(keep_) + ",ms36=" + std::to_string(int(best * 10) / 10.0);
    log(e);
}

u16 Composer::frozen_reading() const {
    u16 r;
    for (auto& s : frozen_) r += s.reading;
    return r;
}

u16 Composer::frozen_surface() const {
    u16 r;
    for (auto& s : frozen_) r += s.surface;
    return r;
}

// 残りの読みを変換するときの文脈 (入力欄の左 + 固定した表記)
u16 Composer::conv_ctx() const { return tail(ctx_ + frozen_surface(), options.ctx_max); }

// 打ったキーの並び (raw_) を、学習 (kkcnative2 の kkn_type_keys) と同じ手順でローマ字に通し直して、読みの字ごとに「何打目までで
// 決まったか」を作り、変換に渡す。読み (固定した前の方を除いた残り) がその終わりと一致するときだけ。
// エンジンはこれで英字の語 (github) と、読みに英字が残ったローマ字の打ち間違い (arigstou → ありgsとう → ありがとう) を出す
// 2 字目以降に大文字があり、小文字も混ざる英字の語 (OpenAI・YouTube・iPhone・ChatGPT)。全部大文字 (ZETTON・AKASHI)・
// 頭だけ大文字 (Radon) は、日本語の読み (ぜっとん・あかし・らどん) とぶつかって英字の誤爆になった (2026-10-23 測定)
static bool camel(const u16& w) {
    bool up = false, low = false;
    for (size_t i = 0; i < w.size(); i++) {
        if (w[i] >= u'A' && w[i] <= u'Z') { if (i > 0) up = true; }
        else if (w[i] >= u'a' && w[i] <= u'z') low = true;
    }
    return up && low;
}

// 打ったキーの中に、大文字の混ざる辞書の英字の語か、ユーザー辞書の英字の語の綴り (4 字以上) があるか
bool Composer::has_latin_word(const u16& raw) const {
    u16 low;
    for (char16_t c : raw) low += c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c;
    for (size_t i = 0; i < low.size(); i++)
        for (size_t n = 4; i + n <= low.size() && n <= 24; n++) {
            const u16 k = low.substr(i, n);
            if (std::any_of(k.begin(), k.end(), [](char16_t c) { return !((c >= u'a' && c <= u'z') || (c >= u'0' && c <= u'9')); })) break;
            if (dict_ && !dict_->latin_find(k).empty()) return true;
            if (camel(conv_ ? conv_->latin_word(k) : u16())) return true;
        }
    return false;
}

void Composer::prime_keys(const u16& reading) {
    prime_alts(reading);
    if (!conv_ || !raw_valid_ || raw_.empty() || reading.empty()) return;
    // 読みに英字が残っているときだけ (学習も英字まじりの例と、ローマ字の打ち間違いの例でだけキーの並びを見せている。
    // かなだけの読みに渡すと、neko -> neko のように打ったままの英字を選んでしまった)
    // 読みが全部かなでも、打ったキーの中に、大文字の混ざる辞書の英字の語・ユーザー辞書の英字の語の綴りがあれば渡す
    // (openai の → おぺないの でも OpenAI の辺を網に入れる。2026-10-23)
    // l・x を打ったときも (日本語のローマ字では小さい字にしか使わない。lettuce -> ぇっつせ。2026-11-05)。
    // 拡張ローマ字 (AZIK) では l・x をふつうに使い (kl = こん・xa = しゃ)、打ったキーも英字の綴りとは別物なので、
    // 読みに英字が残ったときだけ渡す
    const bool ext = romaji_.extended();
    // 末尾が打ちかけ (revolution の n・airpods の ds) で、打ったキー全体が英単語に当たるときも渡す。打ちかけは英字なので、
    // 読みに英字が残っているのと同じ (12/06 ユーザー「末尾のnとかも英単語に判定するようにしよう」)
    const bool pend_word = live_key_now().find(u'\x02') != u16::npos;
    if (!pend_word && std::none_of(reading.begin(), reading.end(), [](char16_t ch) { return ch < 0x80 && ((ch | 0x20) >= u'a' && (ch | 0x20) <= u'z'); }) &&
        (ext || (!has_latin_word(raw_) && raw_.find_first_of(u"lx") == u16::npos)))
        return;
    u16 sim;
    std::vector<int32_t> span;
    simulate_raw(sim, span);
    // simulate_raw は打ちかけ (Revolution の最後の n) も字にするので、その分を外して比べる。外した分のキーは読みの後ろの余りとして渡し、
    // エンジンが読みの最後の区間に含めて英字のエッジを作る (12/06 ユーザー「えゔぉぅちおn という日本語は存在しえないので、1番に出てほしい」)
    {
        Romaji rest = romaji_;
        const u16 pend = rest.flush();
        if (!pend.empty() && sim.size() >= pend.size() && sim.compare(sim.size() - pend.size(), pend.size(), pend) == 0) {
            sim.resize(sim.size() - pend.size());
            span.resize(sim.size());
        }
    }
    if (sim.size() < reading.size() || sim.compare(sim.size() - reading.size(), reading.size(), reading) != 0) return;
    const size_t off = sim.size() - reading.size();
    const int ks = off == 0 ? 0 : span[off - 1];
    std::vector<int32_t> sp(span.begin() + long(off), span.end());
    for (auto& x : sp) x -= ks;
    conv_->set_keys(raw_.substr(size_t(ks)), sp, reading.size());
}

// 打ったキーを最後の 1 つ抜いて打ち直す (Backspace)。打ち直した読み (と打ちかけのローマ字) が今の形と合うとき (= キーがそのまま
// 読みになっている) だけ。合わなければ false (呼ぶ側が 1 字消す)
namespace {
// 打ったキーの並びを Romaji に通し直す (kana に決まった分を足し、打ちかけは rom に残る)
void replay(const u16& keys, u16& kana, Romaji& rom) {
    rom.reset();
    for (char16_t key : keys) {
        const char16_t lk = key >= u'A' && key <= u'Z' ? char16_t(key + 32) : key;
        if ((lk >= u'a' && lk <= u'z') || lk == u'-' || lk == u'\'' || rom.is_prefix(u16(1, lk))) {   // ; : は AZIK の綴り
            if (key != lk) { kana += rom.flush(); kana += key; continue; }   // 大文字は英字のまま (caps_alpha の続きは合わないので下で弾く)
            kana += rom.process(lk).committed;
        } else {
            kana += rom.flush();
            kana += key;
        }
    }
}
}  // namespace

// 物理キーの打ち間違いの直し: 打鍵の単位の打ち直しを読みに直し、打ったとおりの読みとの違いを今の読みに当てはめて変換に渡す
// (typo_alts.h の alt_readings)。キー配列は呼ぶ側 (layout_typo) が単位を返す。配列を使っていないとき (lt.qwerty・呼ぶ側なし) は、
// 打ったキーの並び (raw_) を QWERTY のローマ字の単位にする (2026-11-15: 測ってローマ字の打ち直しより直る数が多く、誤爆が増えない)
void Composer::prime_alts(const u16& reading) {
    if (!conv_ || reading.empty()) return;
    LayoutTypo lt;
    bool use_keys = !layout_typo;
    if (layout_typo) {
        if (!layout_typo(lt)) return;
        use_keys = lt.qwerty;
    }
    std::vector<std::string> units;
    if (use_keys) {
        if (!options.typo_keys || !raw_valid_ || !units_from_keys(raw_, units)) return;
        const Layout& Q = qwerty_layout();
        lt.letters = true;
        lt.orig.clear();
        for (auto& u : units) lt.orig.push_back(Q.unit_text(u));
    }
    u16 all = frozen_reading() + kana_;
    size_t n = all.size();
    if (n < reading.size() || all.compare(n - reading.size(), reading.size(), reading) != 0) return;
    Romaji rom = romaji_;
    if (use_keys) {
        size_t kana = 0;
        const size_t cut = settled_units(lt.orig, rom, n - reading.size(), kana);
        units.erase(units.begin(), units.begin() + long(cut));
        lt.orig.erase(lt.orig.begin(), lt.orig.begin() + long(cut));
        all.erase(0, kana);
        n -= kana;
        lt.alts = qwerty_layout().typo_variants(units);
    }
    std::vector<u16> out;
    if (!alt_readings(lt.orig, lt.alts, lt.letters, rom, all, n - reading.size(), out)) return;
    conv_->set_alt_readings(out, reading.size());
}

bool Composer::undo_last_key() {
    if (!raw_valid_ || raw_.empty()) return false;
    const u16 fr = frozen_reading();
    u16 all;
    Romaji rom = romaji_;
    replay(raw_, all, rom);
    if (all != fr + kana_ || rom.pending() != romaji_.pending()) return false;
    u16 shorter;
    Romaji rom2 = romaji_;
    replay(raw_.substr(0, raw_.size() - 1), shorter, rom2);
    if (shorter.size() < fr.size() || shorter.compare(0, fr.size(), fr) != 0) return false;
    raw_.pop_back();
    kana_ = shorter.substr(fr.size());
    caret_ = kana_.size();
    romaji_ = rom2;
    return true;
}

// 読みの最後の 1 字を消し、キーの並びもその字の分だけ縮める (Backspace、打ちかけのローマ字が無いとき)。
// キーの並びの頭のうち、打ちかけが残らず読みの頭になる最も長いものに、残りの字のローマ字を足して打ち直した形と合わせる
// (いった → いっ は i + xtu、かんじ → かん は ka + nn)。合わなければ false (呼ぶ側がキーの並びを捨てて 1 字消す)
bool Composer::delete_last_char() {
    if (!raw_valid_ || raw_.empty() || kana_.empty()) return false;
    const u16 fr = frozen_reading();
    u16 all;
    Romaji rom = romaji_;
    replay(raw_, all, rom);
    if (all != fr + kana_ || !rom.pending().empty()) return false;
    const u16 target = all.substr(0, all.size() - 1);
    for (size_t n = raw_.size(); n-- > 0;) {
        u16 head;
        Romaji r = romaji_;
        replay(raw_.substr(0, n), head, r);
        if (!r.pending().empty() || head.size() > target.size() || target.compare(0, head.size(), head) != 0) continue;
        u16 rest = r.to_romaji(target.substr(head.size()));
        for (int extra = 0; extra < 2; extra++, rest += u'n') {   // 最後の ん は n 1 つだと打ちかけに残る
            u16 got;
            Romaji r2 = romaji_;
            const u16 keys = raw_.substr(0, n) + rest;
            replay(keys, got, r2);
            if (got != target || !r2.pending().empty() || got.size() < fr.size()) continue;
            raw_ = keys;
            kana_ = target.substr(fr.size());
            caret_ = kana_.size();
            romaji_ = r2;
            return true;
        }
        return false;
    }
    return false;
}

// 打ったキー (raw_) を PC 版の Romaji に通し直した読みと、読みの字ごとの「その字までのキーの数」
void Composer::simulate_raw(u16& sim, std::vector<int32_t>& span) const {
    Romaji rom = romaji_;
    rom.reset();
    int k = 0;
    auto emit = [&](const u16& out, int end) { for (char16_t ch : out) { sim.push_back(ch); span.push_back(end); } };
    for (char16_t key : raw_) {
        // 大文字は type_char と同じくその字だけ英字のまま (Revolution → Rえゔぉ…)。ローマ字として読むと読みと合わず、
        // キーの並びを渡せなかった (12/06 ユーザー「大文字の後を英語にする設定をオフにしていると evolution だけが IME に渡されて」)
        if (is_upper(key) && !options.caps_alpha) {
            emit(rom.flush(), k);
            k++;
            emit(u16(1, key), k);
            continue;
        }
        const char16_t lk = key >= u'A' && key <= u'Z' ? char16_t(key + 32) : key;
        const bool romaji_key = (lk >= u'a' && lk <= u'z') || lk == u'-' || lk == u'\'' || rom.is_prefix(u16(1, lk));   // ; : は AZIK の綴り
        if (!romaji_key) {
            emit(rom.flush(), k);
            k++;
            // 記号は type_char と同じ字にする (_ → ＿・. → 。・# → ＃)。打ったままの字だと読みと合わず、キーの並びを渡せなかった
            // (user_id が英字の語に当たらなかった。12/06)。数字の後の - : / と半角にした記号は打ったまま。
            // 数字の後の . , は句読点にして、次も数字なら半角に戻す (3.14)
            const char16_t prev = sim.empty() ? 0 : sim.back();
            u16 o(1, key);
            if (key > 0x20 && key < 0x7F && !is_digit(key) && !(is_digit(prev) && u16(u"-:/").find(key) != u16::npos) &&
                options.half_symbols.find(key) == u16::npos) {
                if (key == u',' || key == u'.') o = u16(1, is_digit(prev) ? punct_after_digit(key, sim) : punct_char(key));
                else if (!is_lower(key) && !is_upper(key)) o = u16(1, japanese_symbol(key));
            } else if (is_digit(key)) {
                punct_to_decimal(sim, sim.size());
                if (options.digits_fullwidth) o = u16(1, char16_t(key + 0xFEE0));
            }
            emit(o, k);
            continue;
        }
        k++;
        const u16 held = rom.pending() + lk;
        Romaji::Result r = rom.process(lk);
        // かなにならずに英字のまま出た字 (channelwo の l) は、その字のキーで決まったことにする。続くかな (を) と同じキーにすると、
        // 英字の語の終わりがかなの区切りに合わず、channelwo のように助詞まで英字で残る
        size_t lit = 0;
        while (lit + 1 < held.size() && lit < r.committed.size() && r.committed[lit] == held[lit] && is_lower(held[lit])) {
            emit(u16(1, held[lit]), k - int(held.size()) + int(lit) + 1);
            lit++;
        }
        emit(r.committed.substr(lit), rom.pending().empty() ? k : k - 1);
    }
    emit(rom.flush(), k);
}

// 固定した最後の文節を読みに戻して、入力中の頭につなぐ (固定した所を Backspace・← で直すとき)。戻したら true
bool Composer::unfreeze_last() {
    if (frozen_.empty()) return false;
    u16 r = frozen_.back().reading;
    frozen_.pop_back();
    kana_.insert(0, r);
    caret_ += r.size();   // キーの並びはそのまま使える (固定した読み + kana_ は変わらない)
    live_key_.clear();
    prev_segs_.clear();
    return true;
}

// ---------------------------------------------------------------- 変換

// M5: 使う人の印 (学習の記録) と書き方の記録を変換に渡す (変わったときだけ)。設定がオフ・プライベートなら空にする
void Composer::sync_personal() {
    if (!conv_) return;
    const bool on = !options.private_mode;
    const uint64_t lv = on && learning_ ? learning_->version() : 0, sv = on && style_ ? style_->version() : 0;
    if (on == marks_on_ && lv == marks_learn_ && sv == marks_style_ && app_ == marks_app_) return;
    // 使う人の印はそれを読む M5 系のモデルだけ。書き方の癖はどのモデルでも
    if (conv_->personal()) conv_->set_marks(on && learning_ ? learning_->marks() : std::vector<std::pair<u16, int>>{});
    conv_->set_style_counts(on && style_ ? style_->counts() : std::unordered_map<u16, StyleModel::Count>{});
    conv_->set_restyle(on && style_);
    marks_on_ = on;
    marks_learn_ = lv;
    marks_style_ = sv;
    marks_app_ = app_;
}

void Composer::sync_user_dict() {
    sync_personal();
    if (!dict_ || !conv_) return;
    dict_->refresh();
    const uint64_t lv = learning_ && !options.private_mode ? learning_->version() : 0;
    if (dict_->version() != dict_version_ || lv != learn_version_) {
        std::vector<UserDict::Form> forms = dict_->engine_forms();
        // 学習の語は、読みから書ける表記のものだけ入れる (確かめる網はユーザー辞書の語まで)。読みと表記のずれた記録
        // (ひだり → 左側。いつできたかは不明) が網に入って、ひだり がいつも 左側 になっていた (ユーザー 2026-11-15)
        if (lv) conv_->set_user_words(forms);
        // 2 回以上選び直した語を、変換の網に候補として入れる (ライブ変換・文全体の変換でも AI が文脈で選べるように。
        // 今までの学習は文節の候補を並べ替えるだけで、AI の 1 位には届かなかった: なに → 何 がいつまでも ひらがな、
        // ブログの報告 2026-10-21)。重みは変えない。選んだ回数だけ少し安くする (どこで使うかは AI が決める)。
        // 文節で覚えている (なにを → 何を) ので、後ろの同じかな (を) を外した自立語 (なに → 何) で入れる
        if (lv)
            for (auto& st : learning_->strong(4)) {   // 手で 2 回分
                u16 r = st.reading, s = st.surface;
                while (!r.empty() && !s.empty() && r.back() == s.back() && r.back() >= 0x3041 && r.back() <= 0x3096) {
                    r.pop_back();
                    s.pop_back();
                }
                if (r.empty() || s.empty() || r == s) continue;
                if (!writable(st.reading, st.surface)) continue;
                // 1 字の読み (し・か・と) は網に入れない: どの文脈でも安い 1 字の辺になり、区切りまで変えた (していない ->
                // し/ていない。ユーザー 2026-11-06)。手帳 311 読みで測った: 入力ログ 2728 件で 89.0 -> 89.2 (直した 66 -> 61・
                // 壊した 26 -> 15)、ベンチ 1190 問で壊した 7 -> 2。安くする量を 200 に減らす形は 89.0 (壊した 23) で及ばなかった。
                // 1 字の語も、同じ左の文脈で選んだ文節の置き換え (top) は残る
                // 品詞の分かる語は、その品詞の辺としてだけ置くので 1 字の読みも入れる (2026-11-06)。分からない語は前のとおり外す
                if (r.size() < 2 && st.lid < 0) continue;
                UserDict::Form f;
                f.reading = r;
                f.surface = s;
                f.lid = st.lid;
                f.bonus = st.count >= 3 ? 1000 : 600;
                forms.push_back(std::move(f));
            }
        conv_->set_user_words(forms);
        dict_version_ = dict_->version();
        learn_version_ = lv;
        live_key_.clear();
    }
}

// 辞書にある長い複合語 (自然言語処理・誤検知・日本語入力システム) を、辞書の語の組み合わせで文節に分ける。
// AI はこれらを 1 語として選ぶので、そのままでは空白の変換で 1 つの文節になり、一部だけ選び直せなかった (ユーザー 2026-12-25)。
// 表記はそのまま (つないだ表記が元と同じになる分け方だけ) で、区切りだけ細かくする。順位は変えない。
// 対象: 表記が漢字・カタカナだけで、読みが 4 字以上の語。ユーザー辞書の語は分けない。
// 分け方: 欠片の表記はどれも 2 字以上 (新幹線 を 新|幹線、国際 を 国|際 にしない)、カタカナの続きの途中では切らない
// (システム を シス|テム にしない)。その中で欠片が多いほどよい (自然言語処理 → 自然|言語|処理、日本語入力システム → 日本語|入力|システム)
std::vector<Word> Composer::split_compounds(const std::vector<Word>& words) const {
    if (!conv_) return words;
    auto kata = [](char16_t c) { return (c >= 0x30A1 && c <= 0x30FA) || c == 0x30FC; };
    auto plain = [](const u16& s) {
        for (char16_t c : s)
            if (!is_kanji_cp16(c) && !(c >= 0x30A1 && c <= 0x30FA) && c != 0x30FC) return false;
        return !s.empty();
    };
    std::vector<Word> out;
    for (const Word& w : words) {
        const size_t R = w.reading.size(), S = w.surface.size();
        bool user = false;
        if (dict_) for (auto& x : dict_->lookup(w.reading)) user = user || x == w.surface;
        if (R < 4 || R > 24 || S < 2 || S > 16 || user || w.pass || !plain(w.surface)) { out.push_back(w); continue; }
        // best[i][j]: 読み i 字・表記 j 字までの最良 (0, -欠片の数)。届かなければ INF。from で戻る
        constexpr int INF = 1 << 20;
        std::vector<std::vector<std::pair<int, int>>> best(R + 1, std::vector<std::pair<int, int>>(S + 1, {INF, 0}));
        std::vector<std::vector<std::pair<int, int>>> from(R + 1, std::vector<std::pair<int, int>>(S + 1, {-1, -1}));
        best[0][0] = {0, 0};
        for (size_t i = 0; i < R; i++)
            for (size_t j = 0; j < S; j++) {
                if (best[i][j].first >= INF) continue;
                for (size_t i2 = i + 1; i2 <= R && i2 - i <= 8; i2++)
                    for (size_t j2 = j + 2; j2 <= S && j2 - j <= 6; j2++) {
                        if (i == 0 && i2 == R && j2 == S) continue;   // 分けない形 (元の語) は数えない
                        if (j2 < S && kata(w.surface[j2 - 1]) && kata(w.surface[j2])) continue;
                        if (!conv_->has_word(w.reading.substr(i, i2 - i), w.surface.substr(j, j2 - j))) continue;
                        std::pair<int, int> v{0, best[i][j].second - 1};
                        if (v < best[i2][j2]) { best[i2][j2] = v; from[i2][j2] = {int(i), int(j)}; }
                    }
            }
        if (best[R][S].first >= INF) { out.push_back(w); continue; }
        std::vector<Word> parts;
        for (int i = int(R), j = int(S); i > 0;) {
            const auto f = from[size_t(i)][size_t(j)];
            parts.push_back(Word{w.reading.substr(size_t(f.first), size_t(i - f.first)), w.surface.substr(size_t(f.second), size_t(j - f.second)), w.lid, w.lid, false});
            i = f.first;
            j = f.second;
        }
        std::reverse(parts.begin(), parts.end());
        parts.front().lid = w.lid;
        parts.back().rid = w.rid;   // 後ろの付属語のつき方は元の語のまま
        out.insert(out.end(), parts.begin(), parts.end());
    }
    return out;
}

// 取り違えやすい同じ読みの語を表で選び直す (12/29、#109 の案)。直した文を 1 位に、元の文を 2 位に。語の区切りは字数が同じなので保つ
void Composer::fix_homophones(const u16& ctx, Conversion& c) {
    if (!homo_ || homo_->empty() || c.cands.empty()) return;
    const u16 fixed = homo_->apply(ctx, c.cands[0]);
    if (fixed == c.cands[0] || fixed.size() != c.cands[0].size()) return;
    size_t at = 0;
    for (auto& w : c.words) {
        if (at + w.surface.size() > fixed.size()) break;
        w.surface = fixed.substr(at, w.surface.size());
        at += w.surface.size();
    }
    c.cands.erase(std::remove(c.cands.begin() + 1, c.cands.end(), fixed), c.cands.end());
    c.cands.insert(c.cands.begin(), fixed);
}

// 隠した語を含む文の候補を外す。1 位の語の並びに隠した語があれば 1 位も外し、語の並びは捨てる (固めない)
void Composer::drop_hidden(const u16& reading, Conversion& c) {
    if (!learning_ || c.cands.empty()) return;
    const auto list = learning_->hidden_list();
    if (list.empty()) return;
    // 文の候補は語の区切りが分からないので、読みに隠した読みが、表記に隠した表記が両方含まれていれば外す
    auto in_sentence = [&](const u16& s) {
        if (learning_->hidden(reading, s)) return true;
        for (auto& h : list)
            if (!h.second.empty() && s.find(h.second) != u16::npos && (h.first.empty() || reading.find(h.first) != u16::npos)) return true;
        return false;
    };
    bool top_hidden = in_sentence(c.cands[0]);
    for (auto& w : c.words) if (learning_->hidden(w.reading, w.surface)) { top_hidden = true; break; }
    std::vector<u16> keep;
    for (size_t i = 0; i < c.cands.size(); i++) {
        if (i == 0 ? top_hidden : in_sentence(c.cands[i])) continue;
        keep.push_back(c.cands[i]);
    }
    if (!top_hidden && keep.size() == c.cands.size()) return;
    if (keep.empty()) keep.push_back(reading);
    if (top_hidden) { c.words.clear(); c.paths.clear(); }
    c.cands.swap(keep);
}

std::vector<Composer::Seg> Composer::convert_phrases(const u16& ctx, const u16& reading, std::vector<u16>* whole) {
    std::vector<Seg> out;
    if (conv_) prime_keys(reading);
    Conversion c = conv_ ? conv_->convert(ctx, reading, kCandidates) : Conversion();
    last_tree_ = std::move(c.tree);
    fix_homophones(ctx, c);
    if (whole) {
        Conversion w;
        w.cands = c.cands;
        drop_hidden(reading, w);
        *whole = std::move(w.cands);
        prefer_greetings(reading, *whole);
    }
    std::vector<Word> words = split_compounds(c.words);
    if (words.empty()) words.push_back({reading, c.cands.empty() ? reading : c.cands[0]});
    u16 left = ctx;
    size_t wi = 0;
    for (auto& p : group_phrases(words)) {
        const int plid = wi < words.size() ? words[wi].lid : -1;
        Seg s{p.reading, greeting_fix(p.reading, p.surface)};
        s.words = take_words(words, wi, p);
        if (p.head_r < p.reading.size() && p.head_s < p.surface.size()) {
            s.tail_r = p.reading.substr(p.head_r);
            s.tail_s = p.surface.substr(p.head_s);
        }
        // 自分で選び直したことのある文節の読みは、そのとき選んだ表記にする
        if (learning_) {
            u16 t = learning_->top(p.reading, left, plid);
            if (!t.empty() && t != s.surface && writable(p.reading, t)) s.surface = t;   // 読みから書けない記録は当てない
        }
        left += s.surface;
        out.push_back(std::move(s));
    }
    return out;
}

void Composer::convert_all() {
    pred_tab_.clear();   // 前に Tab で予測に入った時の位置が残ると、Tab がその位置の間だけを回って下の候補に行けなかった (12/10)
    flush_romaji();
    if (kana_.empty() && !unfreeze_last()) { to_idle(); return; }   // 読みを消し切って固定した文だけのときは、最後の文節を読みに戻す
    sync_user_dict();
    segs_ = frozen_;
    std::vector<Seg> rest = convert_phrases(conv_ctx(), kana_, &whole_);
    tree_ = std::move(last_tree_);
    tree_off_ = 0;
    for (auto& s : segs_) tree_off_ += int(s.reading.size());
    // 文節に分ける変換 (PC の IME の伝統) はそのままに、打っている間の一覧 (Tab・スマホと同じ) の工夫を受け入れる
    // (ユーザー 2026-10-16「space は伝統的な挙動で、そのうえで色んな機能を」): 文全体の候補はその一覧 (学習の並べ替え・
    // ユーザー辞書・挨拶・括弧・提案) から予測 (読みより長い語) を除いたもの。文全体で選び直したことがあるなどで一覧の 1 位が
    // AI の 1 位と違うときは、その文を 1 つの文節で出す (文節に分けた形だとその 1 位を作れない)
    if (!live_cands_.empty() && live_key_ == live_key_now()) {
        std::vector<u16> live;
        for (auto& x : live_cands_)
            if (!contains(live_pred_, x) && (live_phrase_.empty() || x != live_phrase_)) live.push_back(x);
        u16 joined;
        for (auto& s : rest) joined += s.surface;
        if (!live.empty() && !whole_.empty() && live[0] != whole_[0] && live[0] != joined) {
            Seg one{kana_, live[0]};
            rest.assign(1, std::move(one));
            tree_.clear();   // 木は AI の 1 位の形なので合わない
        }
        if (!live.empty()) whole_ = std::move(live);
        // 文節が 1 つなら予測も候補に (スマート → スマートフォン)。1 位と近い候補の邪魔をしないよう 4 番目から (ユーザー 2026-12-24)
        if (segs_.empty() && rest.size() == 1)
            whole_.insert(whole_.begin() + long(std::min<size_t>(3, whole_.size())), live_pred_.begin(), live_pred_.end());
    }
    // まるにじゅういち は 丸|二十一 に分かれて、文全体の候補の ㉑ が出せなくなる。丸数字があるときは 1 つの文節で出す (2026-12-24)
    if (rest.size() > 1 && std::any_of(whole_.begin(), whole_.end(), [](const u16& x) {
            return x.size() == 1 && ((x[0] >= 0x2460 && x[0] <= 0x2473) || (x[0] >= 0x3251 && x[0] <= 0x325F) || (x[0] >= 0x32B1 && x[0] <= 0x32BF));
        })) {
        u16 joined;
        for (auto& s : rest) joined += s.surface;
        rest.assign(1, Seg{kana_, joined});
        tree_.clear();
    }
    // 固定した前の方を、後で打った文を後ろの文脈にして変換し直す (S8 から。後ろの文脈を学んだモデルだけ)。
    // 打っている間は後ろがまだ無かったので、後ろを見れば直る語 (きしゃ → 記者/汽車) がある。選び直した文節があれば触らない
    if (conv_ && !segs_.empty() && conv_->has_right_ctx() &&
        std::none_of(segs_.begin(), segs_.end(), [](const Seg& s) { return s.changed; })) {
        u16 fr_r, fr_s, rest_s;
        for (auto& s : segs_) { fr_r += s.reading; fr_s += s.surface; }
        for (auto& s : rest) rest_s += s.surface;
        conv_->set_right_ctx(rest_s.substr(0, std::min(rest_s.size(), options.rctx_max)));
        std::vector<Seg> again = convert_phrases(tail(ctx_, options.ctx_max), fr_r, nullptr);
        u16 as;
        for (auto& s : again) as += s.surface;
        if (!again.empty() && as != fr_s) {
            segs_ = std::move(again);
            tree_off_ = 0;
            for (auto& s : segs_) tree_off_ += int(s.reading.size());
        }
    }
    size_t first_new = segs_.size();
    segs_.insert(segs_.end(), rest.begin(), rest.end());
    frozen_.clear();
    replace_hidden(first_new);
    first_cands_ = whole_;
    if (!segs_.empty() && segs_.size() > rest.size()) {   // 記録用の文全体の候補にも固定した表記をつなぐ
        u16 fs;
        for (size_t i = 0; i + rest.size() < segs_.size(); i++) fs += segs_[i].surface;
        for (auto& x : first_cands_) x = fs + x;
    }
    first_via_ = "space";
    // 固定した所との境目が文節の途中なら (外出|は控えた)、つないで 1 つの文節にする
    if (rest.size() < segs_.size()) {
        const size_t k = segs_.size() - rest.size();
        Seg &a = segs_[k - 1], &b = segs_[k];
        std::vector<Word> joined = a.words;
        joined.insert(joined.end(), b.words.begin(), b.words.end());
        const std::vector<Phrase> ph = group_phrases(joined);
        if (!a.words.empty() && !b.words.empty() && ph.size() == 1) {
            a.reading += b.reading;
            a.surface += b.surface;
            a.tail_r = ph[0].reading.substr(ph[0].head_r);
            a.tail_s = ph[0].surface.substr(ph[0].head_s);
            a.words = std::move(joined);
            a.loaded = false;
            segs_.erase(segs_.begin() + long(k));
            whole_.clear();
        }
    }
    base_.clear();
    for (auto& s : segs_) base_.push_back({s.reading, s.surface});
    if (segs_.size() != 1) whole_.clear();
    focus_ = 0;
    cand_open_ = false;
    state_ = State::Convert;
}

// 文節 from から後ろで、1 位が消した候補になっている文節を、次の候補に替える
void Composer::replace_hidden(size_t from) {
    if (!learning_) return;
    for (size_t i = from; i < segs_.size(); i++) {
        if (!learning_->hidden(segs_[i].reading, segs_[i].surface)) continue;
        Seg& s = segs_[i];
        s.surface.clear();   // load_cands が今の表記を先頭に入れないように
        load_cands(i);
        if (!s.cands.empty() && s.cands[0].empty()) drop_cand(s, 0);
        if (s.fork_idx == 0) {   // 別の区切りは 1 位にしない (後ろの文節をまとめていないので二重になる)
            std::swap(s.cands[0], s.cands[1]);
            std::swap(s.scores[0], s.scores[1]);
            s.fork_idx = 1;
            s.tree_k = std::max(s.tree_k, 2);   // 木の候補が別の区切りだけでも、窓に両方出す
        }
        s.surface = s.cands.empty() ? s.reading : s.cands[0];
        s.sel = 0;
        s.loaded = false;   // 表記が決まったので、開くときに提案・日付も入れて読み直す
    }
}

void Composer::enter_single(const u16& surface, std::vector<u16> cands, int sel) {
    Seg s{kana_, surface};
    if (!cands.empty()) {
        push_unique(cands, kana_);
        push_unique(cands, to_katakana(kana_));
        s.cands = std::move(cands);
        s.loaded = true;
        s.sel = sel;
        cand_open_ = true;
        stow_sugg(s);
    } else {
        cand_open_ = false;
    }
    bool had_frozen = !frozen_.empty();
    segs_ = frozen_;
    frozen_.clear();
    segs_.push_back(std::move(s));
    tree_.clear();   // 文 1 つの変換: 木は文節の札をそのまま並べる (rebuild_view)
    if (had_frozen) whole_.clear();
    else whole_.clear();
    focus_ = segs_.size() - 1;
    state_ = State::Convert;
}

u16 Composer::left_context(size_t seg) const {
    u16 c = ctx_;
    for (size_t i = 0; i < seg && i < segs_.size(); i++) c += segs_[i].surface;
    return tail(c, options.ctx_max);
}

void Composer::load_cands(size_t i) {
    Seg& s = segs_[i];
    // 消した候補は、学習の並べ替え (apply_order) の後で足すものからも外す
    auto gone = [&](const u16& reading, const u16& x) { return learning_ && learning_->hidden(reading, x); };
    std::vector<u16> list;
    if (dict_) for (auto& w : dict_->lookup(s.reading)) push_unique(list, w);
    if (unknown_.enabled() && s.tail_r.empty())
        for (auto& w : unknown_.candidates(s.reading)) push_unique(list, w);
    const u16 head = s.reading.substr(0, s.reading.size() - s.tail_r.size());
    const bool base_only = s.surface.empty();
    const bool single_whole = segs_.size() == 1 && !whole_.empty();
    const bool snapshot = single_whole && !base_only && !live_cands_.empty() && live_key_ == live_key_now();
    bool have_conv = false;
    Conversion ch;
    if (single_whole) {
        for (auto& c : whole_) push_unique(list, c);
        if (conv_ && (!snapshot || !s.tail_r.empty())) {
            ch = conv_->convert(left_context(i), head, kCandidates);
            have_conv = true;
        }
    } else if (conv_) {
        // 自立語だけを変換して付属語をつなぐ (がくせい|です → 学生です・楽聖です・学制です)。
        // 付属語が無い文節 (または分けられない文節) は文節ごと変換する
        ch = conv_->convert(left_context(i), head, kCandidates);
        have_conv = true;
        for (auto& c : ch.cands) push_unique(list, c + s.tail_s);
        if (!s.tail_r.empty()) push_unique(list, head + s.tail_s);
        // 付属語まで含めて文節ごと変換した上位も足す (付属語に見えた所が別の語のことがある: せいでしたが → せいで下が。
        // 自立語だけの変換では付属語が固定で出せなかった。ユーザー 2026-10-27)
        if (!s.tail_r.empty())
            for (auto& c : conv_->convert(left_context(i), s.reading, 5).cands) push_unique(list, c);
    }
    // 打ったキーから戻した英字の語 (うぃんどws → windows): 読みだけを変換し直しても出ないので、書き方の違いをここで足す
    if (conv_ && s.surface.size() > s.tail_s.size() && s.reading != s.surface) {
        const u16 word = s.surface.substr(0, s.surface.size() - s.tail_s.size());
        if (word.size() >= 2 && head != word && std::all_of(word.begin(), word.end(), [](char16_t c) { return is_digit(c) || is_upper(c) || is_lower(c); }) &&
            std::any_of(word.begin(), word.end(), [](char16_t c) { return is_upper(c) || is_lower(c); })) {
            const u16 low = lower(word), known = conv_->latin_word(low);
            std::vector<u16> forms;
            for (const u16& x : {word, known, capital(low), low, upper(low)})
                if (!x.empty()) push_unique(forms, x + s.tail_s);
            for (auto& x : list) push_unique(forms, x);
            list.swap(forms);
        }
    }
    add_brackets(s.reading, list);   // 学習の並べ替えより前に (よく選ぶ括弧が上に来るように)
    if (learning_) list = learning_->apply_order(s.reading, list);
    // いまの表記を先頭に (選ぶ前の並びがいちばん上から始まるように)
    auto it = std::find(list.begin(), list.end(), s.surface);
    if (it != list.end()) list.erase(it);
    list.insert(list.begin(), s.surface);
    push_unique(list, s.reading);
    push_unique(list, to_katakana(s.reading));
    if (!base_only) {
        // 単一の文節で打っている間の一覧をそのまま使うときは、その提案・日付をそのまま文節のものにする
        if (!(snapshot && s.tail_r.empty())) {
            std::vector<u16> fixed_extras;
            if (!snapshot) clear_sugg();
            if (have_conv) append_seg_sugg(ch, s.tail_s, false);
            if (!live_sugg_.empty()) mix_sugg_cands(s.reading, list);
            add_proof_fixes(list);
            add_datetime(head, list, s.tail_s, true);
            if (dict_ && raw_valid_ && !raw_.empty() && frozen_.empty()) {
                u16 typed;
                if (segs_.size() == 1 && s.tail_r.empty() && s.reading == kana_) typed = raw_;
                else typed = romaji_.to_romaji(head);
                if (!typed.empty()) add_latin_hint(head, typed, s.tail_s, list, fixed_extras, true);
            }
            order_kana_extras16(s.reading, list, conv_, &fixed_extras);
        }
        if (learning_)
            list.erase(std::remove_if(list.begin() + 1, list.end(), [&](const u16& x) { return gone(s.reading, x); }), list.end());
        stow_sugg(s);
    }
    // 言い換え (2026-11-28): 自立語を類義語に替え、付属語はそのまま (宛先に → 送り先に)。2 ページ目の頭に (1 ページ目の候補には混ぜない。
    // 最後に置くと同音の語の後ろの 4 ページ目になって見えなかった)。選んでも学習しない
    s.rephr.clear();
    if (syn_ && options.rephrase) {
        u16 hs = s.surface;
        const size_t ts = s.tail_s.size();
        if (ts && (hs.size() <= ts || hs.compare(hs.size() - ts, ts, s.tail_s) != 0)) hs.clear();   // 付属語の形が変わった (選び直した) ときは出さない
        else hs.resize(hs.size() - ts);
        if (!hs.empty() && !(hs.size() == 1 && is_reading_char(hs[0])))
            for (auto& w : syn_->lookup(hs, 8)) {
                u16 x = w + s.tail_s;
                if (contains(list, x) || gone(s.reading, x)) continue;
                s.rephr.push_back(x);
            }
        if (!s.rephr.empty()) list.insert(list.begin() + long(std::min(list.size(), size_t(PAGE))), s.rephr.begin(), s.rephr.end());
    }
    // 候補の木: 木に出ている表記 (1 位と強い別の候補) と、二股の頭なら別の区切りの文を、強い順に先頭に寄せる。
    // 窓は最初はこれだけを出し、その下で ↓ を押すと残りの候補を出す (tree_k = 先頭の木の候補の数。0 = 木に無い文節)
    s.tree_k = 0;
    s.fork_idx = -1;
    std::vector<float> scores;
    if (options.cand_tree && !tree_.empty()) {
        int r = -tree_off_;
        for (size_t k = 0; k < i; k++) r += int(segs_[k].reading.size());
        const int re = r + int(s.reading.size());
        for (auto& n : tree_)
            for (auto& w : n.main) {
                if (w.rs != r || w.re != re) continue;
                auto score_of = [&](const u16& x) {
                    if (x == w.surface) return w.s;
                    for (auto& a : w.alts) if (a.first == x) return a.second;
                    return -1.f;
                };
                std::vector<std::pair<u16, float>> top{{list[0], score_of(list[0])}};
                auto has = [&](const u16& x) { for (auto& t : top) if (t.first == x) return true; return false; };
                if (!has(w.surface) && !gone(s.reading, w.surface)) top.push_back({w.surface, w.s});
                for (auto& a : w.alts)
                    if (a.second >= 0.03f && top.size() < 5 && !has(a.first) && !gone(s.reading, a.first)) top.push_back(a);
                // 二股の頭: 別の区切りの文を強さの順の位置に (強さ = 別の区切りの語のうち弱い方)
                if (&w == &n.main.front() && !n.fork.empty()) {
                    u16 fs;
                    float sc = 1;
                    for (auto& fw : n.fork) { fs += fw.surface; sc = std::min(sc, fw.s); }
                    u16 fr;   // 別の区切りの文の読み (区間の頭の文節から)
                    for (size_t k = i; k < segs_.size(); k++) fr += segs_[k].reading;
                    fr.resize(std::min(fr.size(), size_t(n.main.back().re - r)));
                    if (!has(fs) && !gone(fr, fs)) {
                        size_t at = 1;
                        while (at < top.size() && top[at].second >= sc) at++;
                        top.insert(top.begin() + long(at), {fs, sc});
                        s.fork_idx = int(at);
                    }
                }
                std::vector<u16> rest;
                for (auto& x : list) if (!has(x)) rest.push_back(x);
                s.tree_k = int(top.size());
                list.clear();
                for (auto& t : top) { list.push_back(t.first); scores.push_back(t.second); }
                list.insert(list.end(), rest.begin(), rest.end());
            }
    }
    scores.resize(list.size(), -1.f);
    if (learning_) {   // 隠した語は、文節の表記に含まれていても候補に出さない (12/27 ブログの報告: 「愛は」で 愛 が出た)
        size_t k = 0;
        int tree_k = s.tree_k, fork = s.fork_idx;
        for (size_t j = 0; j < list.size(); j++) {
            if (!list[j].empty() && learning_->hidden(s.reading, list[j])) {
                if (int(j) < s.tree_k) tree_k--;
                if (int(j) < s.fork_idx) fork--;
                else if (int(j) == s.fork_idx) fork = -1;
                continue;
            }
            if (k != j) {   // 自分自身への move は中身を消す (libstdc++。Linux で括弧の候補が空になった)
                list[k] = std::move(list[j]);
                scores[k] = scores[j];
            }
            k++;
        }
        list.resize(k);
        scores.resize(k);
        s.tree_k = std::max(0, tree_k);
        s.fork_idx = fork;
        if (list.empty()) { list.push_back(s.reading); scores.push_back(-1.f); }
    }
    s.scores = std::move(scores);
    s.cands = std::move(list);
    s.sel = 0;
    s.loaded = true;
}

void Composer::load_more(size_t i) {
    Seg& s = segs_[i];
    if (!conv_ || s.limit >= 2000) return;
    s.limit = std::max(s.limit, kCandidates) * 4;
    u16 head = s.reading.substr(0, s.reading.size() - s.tail_r.size());
    std::vector<u16> more;
    if (segs_.size() == 1 && !whole_.empty()) {   // 文全体の候補: 変換の上位をもっと
        for (auto& c : conv_->convert(left_context(i), s.reading, s.limit).cands) more.push_back(c);
    } else {
        for (auto& c : conv_->convert(left_context(i), head, s.limit).cands) more.push_back(c + s.tail_s);
    }
    // その読みの辞書の語を全部 (読みがちょうどその語。打ち切らない)
    for (auto& w : conv_->words_of(head, s.limit)) more.push_back(w + s.tail_s);
    for (auto& c : more)
        if (!learning_ || !learning_->hidden(s.reading, c)) push_unique(s.cands, c);
}

void Composer::resize_focus(int delta) {
    cand_open_ = false;
    Seg& s = segs_[focus_];
    u16 rest;
    for (size_t i = focus_ + 1; i < segs_.size(); i++) rest += segs_[i].reading;
    int len = int(s.reading.size()) + delta;
    if (len < 1 || len > int(s.reading.size() + rest.size())) return;
    u16 all = s.reading + rest;
    u16 mine = all.substr(0, size_t(len));
    rest = all.substr(size_t(len));
    Conversion c = conv_ ? conv_->convert(left_context(focus_), mine, kCandidates) : Conversion();
    Seg ns{mine, c.cands.empty() ? mine : c.cands[0]};
    std::vector<Phrase> ph = group_phrases(c.words);   // 伸び縮みした文節の付属語 (候補を作るときに使う)
    if (ph.size() == 1 && ph[0].reading == mine && ph[0].head_r < mine.size() && ph[0].head_s < ph[0].surface.size()) {
        ns.tail_r = mine.substr(ph[0].head_r);
        ns.tail_s = ph[0].surface.substr(ph[0].head_s);
    }
    ns.changed = true;
    segs_.resize(focus_);
    segs_.push_back(std::move(ns));
    if (!rest.empty()) {
        std::vector<Seg> after = convert_phrases(left_context(focus_ + 1), rest, nullptr);
        segs_.insert(segs_.end(), after.begin(), after.end());
    }
    // 元の区切りに戻したら、表記も空白で変換した直後のものに戻す (前だけ・後ろだけの変換は文全体の変換と違うことがある)
    bool same = base_.size() == segs_.size();
    for (size_t k = 0; same && k < segs_.size(); k++) same = base_[k].first == segs_[k].reading && (k >= focus_ || base_[k].second == segs_[k].surface);
    for (size_t k = focus_; same && k < segs_.size(); k++) {
        Seg& x = segs_[k];
        x.surface = base_[k].second;
        const size_t n = x.tail_s.size();
        if (x.surface.size() <= n || x.surface.compare(x.surface.size() - n, n, x.tail_s) != 0) { x.tail_r.clear(); x.tail_s.clear(); }
    }
    whole_.clear();
    replace_hidden(focus_);
}

u16 Composer::alpha_source(const u16& reading) const {
    if (segs_.size() == 1 && raw_valid_ && !raw_.empty()) return raw_;
    return romaji_.to_romaji(reading);
}

void Composer::transform(Key f) {
    Seg& s = segs_[focus_];
    u16 out;
    switch (f) {
        case Key::F6: out = to_hiragana(s.reading); break;
        case Key::F7: out = to_katakana(s.reading); s.changed = true; break;
        case Key::F8: out = to_halfwidth_kana(s.reading); break;
        case Key::Muhenkan:   // 押すたびに カタカナ → 半角カタカナ → ひらがな
            f_cycle_ = (last_f_ == f) ? (f_cycle_ + 1) % 3 : 0;
            out = f_cycle_ == 0 ? to_katakana(s.reading) : f_cycle_ == 1 ? to_halfwidth_kana(s.reading) : to_hiragana(s.reading);
            if (f_cycle_ == 0) s.changed = true;
            break;
        case Key::F9:
        case Key::F10: {
            f_cycle_ = (last_f_ == f) ? (f_cycle_ + 1) % 3 : 0;
            u16 a = alpha_source(s.reading);
            a = to_halfwidth_ascii(a);
            a = f_cycle_ == 0 ? lower(a) : f_cycle_ == 1 ? upper(a) : capital(a);
            // かなの記号は英数字の記号に戻す (ー → -)
            for (auto& c : a) if (c == u'ー') c = u'-';
            out = f == Key::F9 ? to_fullwidth_ascii(a) : a;
            break;
        }
        default: return;
    }
    last_f_ = f;
    s.surface = out;
    s.cands.clear();
    s.loaded = false;
}

void Composer::back_to_input() {
    {
        u16 shown, reading;
        for (auto& s : segs_) { shown += s.surface; reading += s.reading; }
        log({"cancel", reading, shown, ctx_, first_cands_});
    }
    kana_.clear();
    for (auto& s : segs_) kana_ += s.reading;
    caret_ = kana_.size();
    segs_.clear();
    whole_.clear();
    cand_open_ = false;
    state_ = State::Input;
    pred_tab_.clear();
    live_key_.clear();
    prev_segs_.clear();
    clear_sugg();
}

// 読みの続く語と決まり文句は、打った読みとは読みが違うので、その読みでは覚えない
bool Composer::is_completion(const u16& reading, const u16& surface) const {
    return reading == kana_ && (contains(live_pred_, surface) || (!live_phrase_.empty() && surface == live_phrase_));
}

// 選んだ文の経路と 1 位の語を比べて、両方の語の区切りがそろう所ごとに、表記が違えば数える (読み全体だけだと次の文に効かない)
void Composer::learn_picked_words(const u16& picked) {
    for (auto& path : live_paths_) {
        u16 joined;
        for (auto& w : path) joined += w.surface;
        if (joined != picked) continue;
        size_t a = 0, b = 0, ea = 0, start = 0;
        int eb = 0;
        u16 sa, sb, left = conv_ctx();
        const std::vector<Word> pw = conv_->path_pos(kana_, picked);   // 選んだ文の中での品詞
        while (a < live_words_.size() && b < path.size()) {
            ea += live_words_[a].reading.size();
            sa += live_words_[a++].surface;
            eb = path[b].re;
            sb += path[b++].surface;
            while (ea != size_t(eb)) {
                if (ea < size_t(eb)) {
                    if (a >= live_words_.size()) return;
                    ea += live_words_[a].reading.size();
                    sa += live_words_[a++].surface;
                } else {
                    if (b >= path.size()) return;
                    eb = path[b].re;
                    sb += path[b++].surface;
                }
            }
            if (sa != sb && ea - start < kana_.size()) new_learn_.push_back(learning_->record(kana_.substr(start, ea - start), sb, 2, left, head_lid(pw, start)));
            left += sb;
            start = ea;
            sa.clear();
            sb.clear();
        }
        return;
    }
}

void Composer::confirm_learned(const u16& reading, const u16& surface, const u16& left, int lid, const std::vector<u16>* extra_sugg) {
    if (learning_ && !quiet() && !contains(sugg_set_, surface) && !(extra_sugg && contains(*extra_sugg, surface)) && !is_completion(reading, surface))
        new_learn_.push_back(learning_->confirm(reading, surface, left, lid));
}

u16 Composer::confirm_frozen() {
    u16 left = ctx_;
    for (auto& s : frozen_) {
        confirm_learned(s.reading, s.surface, left);
        left += s.surface;
    }
    return left;
}

// ライブ変換の確定は文節でも数える。文全体の読みだけだと、文の中の かな に票が入らない (ユーザー 2026-10-31)
void Composer::confirm_live(const u16& top) {
    u16 left = confirm_frozen();
    confirm_learned(kana_, top, left);
    u16 joined;
    for (auto& w : live_words_) joined += w.surface;
    if (joined != top) return;   // 学習や挨拶で 1 位が変わった文は、語の区切りが合わない
    std::vector<Phrase> ph = group_phrases(live_words_);
    if (ph.size() < 2) return;   // 文全体と同じ
    size_t r0 = 0;
    for (auto& p : ph) {
        confirm_learned(p.reading, p.surface, left, head_lid(live_words_, r0));
        left += p.surface;
        r0 += p.reading.size();
    }
}

void Composer::commit_all() {
    u16 t, reading;
    std::vector<u16> segs;
    int changed = 0;
    // 確定した文の中での品詞 (文節ごとの頭の語。学習を品詞ごとに分ける)
    std::vector<Word> pw;
    if (learning_ && !quiet() && conv_) {
        u16 fr, ft;
        for (auto& s : segs_) { fr += s.reading; ft += s.surface; }
        pw = conv_->path_pos(fr, ft);
    }
    for (auto& s : segs_) {
        const u16 left = ctx_ + t;
        const int lid = pw.empty() ? -1 : head_lid(pw, reading.size());
        t += s.surface;
        reading += s.reading;
        segs.push_back(s.surface);
        if (s.changed) {
            changed++;
            if (learning_ && !quiet() && !contains(s.sugg_set, s.surface) && !contains(s.rephr, s.surface) && !is_completion(s.reading, s.surface)) new_learn_.push_back(learning_->record(s.reading, s.surface, 2, left, lid));
            if (flow && !quiet() && contains(s.sugg_set, s.surface)) flow->record_suggest(s.surface);
            log({"bseg", s.reading, s.surface, u16(), s.cands, s.sel});
        } else {
            confirm_learned(s.reading, s.surface, left, lid, &s.sugg_set);
        }
        if (unknown_eligible(s.reading, s.surface) && !contains(s.sugg_set, s.surface) && !contains(s.rephr, s.surface) &&
            !is_completion(s.reading, s.surface))
            unknown_observe_segment(s.reading, s.surface);
    }
    unknown_save();
    if (on_log) {
        int idx = -1;
        for (size_t i = 0; i < first_cands_.size(); i++) if (first_cands_[i] == t) idx = int(i);
        LogEvent e{"commit", reading, t, ctx_, first_cands_, idx, segs};
        e.extra = first_via_ + ",changed=" + std::to_string(changed);
        log(e);
    }
    kana_ = reading;   // 固定した文節は segs_ に移っているので、全文の読みで控える (確定の取り消し・再変換)
    commit_text(t);
    to_idle();
}

void Composer::commit_front(size_t n) {
    if (n >= segs_.size()) { commit_all(); return; }
    const std::vector<Seg> rest(segs_.begin() + long(n), segs_.end());
    u16 carry = ctx_, done;   // 残りの文節の左の文脈は、いま確定した文まで
    for (size_t i = 0; i < n; i++) { carry += segs_[i].surface; done += segs_[i].reading; }
    segs_.resize(n);
    first_cands_.clear();     // 文全体の候補なので、一部だけの確定の記録には使えない
    const std::string via = first_via_;
    commit_all();
    post_.clear();            // 入力の途中なので、文の流れの続きは出さない
    segs_ = rest;
    for (auto& s : segs_) kana_ += s.reading;
    caret_ = kana_.size();
    ctx_ = tail(carry, options.ctx_max);
    line_head_ = false;
    raw_.clear();             // 打ったキーの並びは文全体の物
    raw_valid_ = false;
    base_.clear();
    for (auto& s : segs_) base_.push_back({s.reading, s.surface});
    // 候補の木は残りの分だけにする (位置は tree_off_ でずらす)。確定した所と残りにまたがる枝があれば使わない
    const int cut = int(done.size()) - tree_off_;
    std::vector<TreeNode> tree;
    bool straddle = false;
    for (auto& t : tree_) {
        int rs = INT32_MAX, re = INT32_MIN;
        for (auto* v : {&t.main, &t.fork})
            for (auto& w : *v) { rs = std::min(rs, w.rs); re = std::max(re, w.re); }
        if (re <= cut) continue;
        straddle |= rs < cut;
        tree.push_back(t);
    }
    tree_ = straddle ? std::vector<TreeNode>() : std::move(tree);
    tree_off_ = -cut;
    first_via_ = via;
    focus_ = 0;
    state_ = State::Convert;
}

void Composer::log(LogEvent e) {
    if (on_log) on_log(e);
}

// 空白キーで変換しない (space_literal) ときの空白の幅: 前後どちらかが半角の英数字・記号なら半角、両側とも全角なら全角。
// 文の終わりの空白は前の字に合わせる。前後に字が無い空白 (何も打っていないときの空白) は打った幅のまま
static u16 settle_spaces(u16 s) {
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != u' ' && s[i] != u'　') continue;
        size_t a = i, b = i + 1;
        while (a > 0 && (s[a - 1] == u' ' || s[a - 1] == u'　')) a--;
        while (b < s.size() && (s[b] == u' ' || s[b] == u'　')) b++;
        if (a == 0 && b == s.size()) continue;
        const bool hp = a > 0 && s[a - 1] < 0x80, hn = b < s.size() && s[b] < 0x80;
        const bool fp = a > 0 && s[a - 1] >= 0x80, fn = b < s.size() && s[b] >= 0x80;
        s[i] = hp || hn ? u' ' : (fp && (fn || b == s.size())) || (a == 0 && fn) ? u'　' : u' ';
    }
    return s;
}

void Composer::commit_text(const u16& t0) {
    const u16 t = options.space_literal ? settle_spaces(t0) : t0;
    if (!t0.empty()) unknown_note_commit();
    commit_ += t;
    if (!t.empty() && !kana_.empty() && t != kana_) last_commit_ = {t, frozen_reading() + kana_};
    else last_commit_ = {};
    last_learn_ = std::move(new_learn_);
    new_learn_.clear();
    last_style_.clear();
    {
        const auto now = std::chrono::steady_clock::now();
        const u16 reading = kana_.empty() ? u16() : frozen_reading() + kana_;
        if (learning_ && !quiet() && retype_.erased && now - retype_.at <= std::chrono::seconds(10) && !t.empty() &&
            reading == retype_.reading && t != retype_.surface) {
            const Learning::Undo u = learning_->demote(retype_.reading, retype_.surface, retype_.left);
            if (!u.reading.empty()) last_learn_.push_back(u);   // この確定を取り消したら戻す
        }
        retype_ = {};
        if (!t.empty() && !reading.empty()) {
            int chars = 0;
            for (char16_t c : t) chars += (c & 0xFC00) != 0xDC00;
            retype_ = {reading, t, ctx_, chars, false, now};
        }
    }
    history_ = tail(history_ + t, options.ctx_max);
    // M5: 確定した文の、かなでも漢字でも書ける語の書き方を、文の種類 (左の文脈から 丁寧・崩れ) と一緒に数える
    // (読みの網の上でたどって語を決める)
    if (style_ && conv_ && !quiet() && !t.empty() && !kana_.empty()) {
        const auto w8 = conv_->style_weight(ctx_);
        for (auto& w : conv_->path_variants(frozen_reading() + kana_, t)) {
            style_->record(w, w8);
            last_style_.push_back({w, w8});
        }
    }
    if (learning_ && options.learn_log && !quiet() && !t.empty() && !kana_.empty())
        learning_->note_commit(frozen_reading() + kana_, t, ctx_);
    // AI学習 (設定でオンのときだけ Converter が学ぶ)。パスワードの欄・学習を止めている間は学ばない
    if (conv_ && !quiet() && !t.empty() && !kana_.empty() && t != kana_) conv_->ai_learn(ctx_, frozen_reading() + kana_, t);
    if (!t.empty() && !kana_.empty() && !quiet()) {   // 再変換のための (表記, 読み)
        recent_.push_back({t, frozen_reading() + kana_});
        if (recent_.size() > 200) recent_.erase(recent_.begin());
    }
    if (flow && !quiet()) {
        flow->feed(t);
        post_ = flow->predict();
        flow->save();   // 節が閉じたときだけ書く (dirty)
    }
    after_emoji_.clear();   // 文の語の絵文字は PC 版では出さない (要らない、ユーザー 2026-10-14)
}

u16 Composer::reading_of(const u16& text) const {
    if (text.empty()) return u16();
    bool kana_only = true;
    for (char16_t c : text) kana_only = kana_only && (is_hira(c) || (c >= 0x309D && c <= 0x309E) || (c >= 0x30A1 && c <= 0x30FE));
    if (kana_only) return to_hiragana(text);
    for (auto it = recent_.rbegin(); it != recent_.rend(); ++it)
        if (it->first == text) return it->second;
    // 覚えが無い文 (ほかの人の文・前に入れた文・確定した文の一部): ユーザー辞書、無ければ変換の辞書から読みを推し量る。
    // 1 回のキーで何度か聞かれる (押す前の確かめと実行) ので、同じ文の答えは取っておく
    if (reading_memo_.first == text) return reading_memo_.second;
    u16 r;
    bool kanji = false;   // 英数字・記号だけの文は読みに戻さない (キーはアプリに渡す)
    for (char16_t c : text) {
        if (c < 0x20) return u16();   // 改行・タブを含む選択は 1 つの文として扱えない
        kanji = kanji || is_hira(c) || (c >= 0x30A1 && c <= 0x30FE) || c == u'々' || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xD800 && c <= 0xFAFF);
    }
    if (kanji && dict_) {
        dict_->refresh();
        for (auto& e : dict_->entries())
            if (e.word == text && e.pos != "abbrev" && e.pos != "kaomoji") { r = e.reading; break; }
    }
    if (kanji && r.empty() && conv_) {
        // 辞書の道の候補 (先頭がいちばん安い道)。いちばん安い道の読みを変換して元の表記が候補に出るならそれを採る。
        // 出ないときだけ、ほかの読みを変換して、元の表記がいちばん上に出る読みを採る (市場 → しじょう・いちば をモデルで選ぶ。12/29)。
        // 両方の読みで元の表記が出るときは、辞書の道を信じる (入れた を はいれた と読まない)
        const std::vector<u16> rs = conv_->readings_of(text);
        int best = INT32_MAX;
        for (size_t k = 0; k < rs.size(); k++) {
            const Conversion c = conv_->convert(u16(), rs[k], 30);
            const auto it = std::find(c.cands.begin(), c.cands.end(), text);
            const int rank = it == c.cands.end() ? 1000 : int(it - c.cands.begin());
            if (rank < best) { best = rank; r = rs[k]; }
            if (k == 0 && rank < 1000) break;
            if (rank == 0) break;
        }
        if (r.empty() && !rs.empty()) r = rs[0];
    }
    reading_memo_ = {text, r};
    return r;
}

bool Composer::start_reconvert(const u16& reading, const u16& original, bool keep_original) {
    if (reading.empty() || state_ != State::Idle) return false;
    unknown_abandon_run();
    start_input();
    insert(reading);
    raw_valid_ = false;   // 打ったキーの並びが無い
    convert_all();
    if (keep_original) show_original(reading, original);
    restore_ = original;
    rebuild_view();
    return true;
}

// 再変換の始まりは、選んだ元の表記のまま見せる (ATOK・MS-IME と同じ。違う語に変わると、何を直そうとしたか分からなくなる)。
// 次の候補から選び直す。漢字の無い文 (かな・ローマ字) は変換するために選んだものなので、変換した形を見せる
void Composer::show_original(const u16& reading, const u16& original) {
    if (state_ != State::Convert || segs_.empty()) return;
    if (std::none_of(original.begin(), original.end(), [](char16_t c) { return c == u'々' || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xD800 && c <= 0xFAFF); })) return;
    u16 shown;
    for (auto& s : segs_) shown += s.surface;
    if (shown != original) {
        // 元の表記になる語の並びを文節に分ける。無ければ (辞書に無い書き方) 全体を 1 つの文節にする
        std::vector<Seg> segs;
        const std::vector<Word> words = conv_ ? conv_->path_pos(reading, original) : std::vector<Word>();
        for (auto& p : group_phrases(words)) {
            Seg s{p.reading, p.surface};
            if (p.head_r < p.reading.size() && p.head_s < p.surface.size()) {
                s.tail_r = p.reading.substr(p.head_r);
                s.tail_s = p.surface.substr(p.head_s);
            }
            segs.push_back(std::move(s));
        }
        if (segs.empty()) segs.push_back(Seg{reading, original});
        segs_ = std::move(segs);
        if (segs_.size() != 1) whole_.clear();
        tree_.clear();   // 木は変換の 1 位の形なので合わない
        first_cands_.insert(first_cands_.begin(), original);
        base_.clear();
        for (auto& s : segs_) base_.push_back({s.reading, s.surface});
        focus_ = 0;
    }
    if (options.always_cands) {   // 見た目が変わらないので、候補の窓を最初から出して変換中だと分かるようにする
        load_cands(focus_);
        cand_open_ = true;
    }
}

// 再変換をやめた: 読みに置き換えた元の文に戻す (元の文は入力欄から消えているので、変換中の文字をそれで確定する)
bool Composer::cancel_reconvert() {
    if (restore_.empty()) return false;
    commit_ += restore_;
    history_ = tail(history_ + restore_, options.ctx_max);
    to_idle();
    return true;
}

void Composer::select_post(int index) {
    if (state_ != State::Idle || index < 0 || index >= int(post_.size())) return;
    const u16 t = post_[size_t(index)];
    commit_text(t);
    rebuild_view();
}

bool Composer::undo_commit() {
    if (last_commit_.first.empty() || state_ != State::Idle) return false;
    const u16 surface = last_commit_.first, reading = last_commit_.second;
    last_commit_ = {};
    retype_ = {};
    // 文脈から取り消した確定を外す
    if (history_.size() >= surface.size() && history_.compare(history_.size() - surface.size(), surface.size(), surface) == 0)
        history_.resize(history_.size() - surface.size());
    log({"undo", reading, surface, history_});
    // その確定で覚えたことも戻す (2026-10-30)。節が閉じて数えた文の流れは戻らない
    std::reverse(last_learn_.begin(), last_learn_.end());   // 新しい順に戻す
    if (learning_) learning_->restore(last_learn_);
    if (style_) style_->unrecord(last_style_);
    last_learn_.clear();
    last_style_.clear();
    if (!recent_.empty() && recent_.back().first == surface) recent_.pop_back();
    if (flow) for (size_t i = 0; i < surface.size(); i++) flow->backspace();
    return start_reconvert(reading, surface, false);   // 確定の取り消しは、今までどおり変換し直す
}

u16 Composer::romaji_reading(const u16& text) const {
    Romaji rom = romaji_;
    rom.reset();
    u16 s;
    for (char16_t c : text) {
        if (c == u' ' || c == u'\t') continue;
        const char16_t lk = c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c;
        if (!is_lower(lk) && lk != u'-' && lk != u'\'') return u16();
        s += lk;
    }
    u16 out;
    for (size_t i = 0; i < s.size(); i++) {
        out += rom.process(s[i]).committed;
        // 文として書かれたローマ字の nn + 母音 は ん + な行 (konnichiha)。打つときの nn → ん とは読み方が違う
        if (s[i] == u'n' && i + 2 < s.size() && s[i + 1] == u'n' && u16(u"aiueoy").find(s[i + 2]) != u16::npos)
            out += rom.process(u'\'').committed;
    }
    out += rom.flush();
    for (char16_t c : out) if (is_lower(c)) return u16();   // ローマ字として読めない綴りが残った
    return out;
}

void Composer::passthrough(const KeyEvent& ev) {
    if (state_ == State::Idle && unknown_.enabled()) {
        if (ev.key == Key::Backspace) {
            if (!unknown_.truncate()) unknown_.abandon_run();
        } else if (ev.key == Key::Enter) {
            unknown_end_run();
        }
    }
    last_commit_ = {};
    // 確定した文字を後ろから消している (確定した分より多く消したり、ほかのキーを押したら打ち直しではない)
    if (ev.key == Key::Backspace && !retype_.surface.empty() && !retype_.erased) {
        if (--retype_.chars <= 0) retype_.erased = true;
    } else {
        retype_ = {};
    }
    if (!flow || state_ != State::Idle) return;
    if (ev.key == Key::Backspace) flow->backspace();
    else if (ev.key == Key::Enter) flow->boundary();
    else flow->reset();   // 矢印・Home など: カーソルが動いた
    post_.clear();
    flow->save();
    rebuild_view();
}

void Composer::reset_history() {
    dismiss_inferred();
    history_.clear();
    post_.clear();
    last_commit_ = {};
    retype_ = {};
    composing_watermark_.clear();
    unknown_end_run();
    if (flow) flow->reset();
}

void Composer::heat_update(const Conversion& c) {
    const std::vector<Word>& words = c.words;
    // 冷め方は時間でなく打った数で (12/15 ユーザー「入力速度に合わせて冷えた方が良い」)。1 打ごとに残す割合は、その字の所の
    // モデルの迷いで決める (同じ日「迷ってるならずっと暖かく、確信を得たなら一気に冷める」):
    // 確信 = 候補の木の 1 位の語の強さ (区切りで迷う所はその確率も) 。1.0 なら 0.5 倍、0.5 以下なら 0.99 倍。木が無ければ 0.95 倍
    heat_.resize(kana_.size(), 0.f);
    std::vector<float> conf(heat_.size(), -1.f);
    for (const TreeNode& n : c.tree)
        for (const TreeWord& w : n.main) {
            const float s = n.fork.empty() ? w.s : std::min(w.s, n.p);
            for (int i = std::max(0, w.rs); i < w.re && size_t(i) < conf.size(); i++) conf[size_t(i)] = s;
        }
    for (size_t i = 0; i < heat_.size(); i++) {
        const float keep = conf[i] < 0 ? 0.95f : 0.5f + 0.49f * std::clamp((1.f - conf[i]) / 0.5f, 0.f, 1.f);
        heat_[i] *= keep;
    }
    // 比べるのは前の変換の最後の語より前だけ (打っている最中の語は、打つたびに伸びて変わるのが普通なので数えない)
    size_t prev_len = 0;
    for (const Word& w : heat_prev_) prev_len += w.reading.size();
    if (!heat_prev_.empty()) prev_len -= heat_prev_.back().reading.size();
    // 前の変換の語 (読みの始め・終わり・表記)
    std::vector<std::tuple<size_t, size_t, u16>> prev;
    {
        size_t q = 0;
        for (const Word& w : heat_prev_) { prev.emplace_back(q, q + w.reading.size(), w.surface); q += w.reading.size(); }
    }
    size_t p = 0;
    const bool quiet = heat_quiet_ > 0;
    if (quiet) heat_quiet_--;
    for (const Word& w : words) {
        if (quiet) break;
        const size_t s = p, e = p + w.reading.size();
        p = e;
        if (s >= prev_len) break;   // 新しく打った所は「変わった」に数えない
        bool same = false;
        for (auto& [ps, pe, sf] : prev) if (ps == s && pe == e && sf == w.surface) { same = true; break; }
        if (same) continue;
        for (size_t i = s; i < std::min({e, prev_len, heat_.size()}); i++) heat_[i] += 34.f;   // 熱は 0〜100 の目盛り (3 回変わると約 100。12/15)
    }
    heat_prev_ = words;
}

void Composer::to_idle() {
    heat_.clear();
    heat_prev_.clear();
    state_ = State::Idle;
    restore_.clear();
    pred_tab_.clear();
    kana_.clear();
    caret_ = 0;
    romaji_.reset();
    segs_.clear();
    whole_.clear();
    first_cands_.clear();
    first_via_.clear();
    cand_open_ = false;
    alpha_run_ = false;
    live_key_.clear();
    live_cands_.clear();
    live_quasi_.clear();
    live_read_.clear();
    live_pending_ = false;
    composing_watermark_.clear();
    live_sugg_.clear();
    sugg_focus_ = -1;
    live_sugg_kinds_.clear();
    prev_segs_.clear();
    frozen_.clear();
    clear_sugg();
}

void Composer::finish() {
    dismiss_inferred();
    if (state_ == State::Input) {
        flush_romaji();
        // ライブ変換で変換した文が見えているなら、それで確定する (Enter と同じ)。英語入力に切り替えたときに、
        // 見えていた変換がかなに戻って確定され、取り消されたように見えた (ユーザー 2026-10-09)
        if ((options.live_display || options.space_literal) && !kana_.empty()) update_live();
        if (live_shown()) {
            log({"commit", kana_, live_top_, ctx_, live_cands_, 0, {}, "live"});
            confirm_live(live_top_);
            unknown_observe_frozen();
            unknown_observe_tail(kana_, live_top_);
            unknown_save();
            commit_text(frozen_surface() + live_top_);
        } else {
            unknown_end_run();
            confirm_frozen();
            confirm_learned(kana_, kana_, conv_ctx());
            commit_text(frozen_surface() + kana_);
        }
        to_idle();
    } else if (state_ == State::Convert) {
        commit_all();
    }
    unknown_end_run();
    rebuild_view();
}

void Composer::cancel() {
    dismiss_inferred();
    to_idle();
    unknown_end_run();
    rebuild_view();
}

// ---------------------------------------------------------------- 見せ方

// ライブ変換で変換した文を見せられるか: 設定がオンで、カーソルが読みの末尾にあり、今の読みの変換が出ている
// (読みの途中にカーソルを動かして直しているときは、かなで見せる)
bool Composer::live_shown() const {
    return (options.live_display || options.space_literal) && state_ == State::Input && !kana_.empty() && caret_ == kana_.size() &&
           !alpha_run_ && !live_top_.empty() && live_key_ == live_key_now();
}

// 変換を待っている間: 前に変換した所はそのまま見せ、後ろに打った字だけを足す (全部かなに戻すとかえってチラつく)
bool Composer::live_stale() const {
    return live_pending_ && options.live_display && state_ == State::Input && caret_ == kana_.size() && !alpha_run_ &&
           !live_top_.empty() && !live_read_.empty() && kana_.compare(0, live_read_.size(), live_read_) == 0;
}

void Composer::rebuild_view() {
    unknown_sync();
    View v;
    v.notice = notice_;
    v.notice_id = notice_id_;
    if (unknown_.has_pending_inferred()) {
        const auto& p = unknown_.pending_inferred();
        if (p.reading != u16()) v.notice_reading = p.reading;
        if (p.surface != u16()) v.notice_surface = p.surface;
    }
    if (state_ == State::Idle) v.post = post_;
    if (state_ == State::Input) {
        const u16& p = romaji_.pending();
        const u16 fz = frozen_surface();   // 固定した前の方 (変換した形で見せる)
        const int f = int(fz.size());
        if (f) v.spans.push_back({0, f, SpanKind::Converted});
        if (live_shown()) {   // ライブ変換: 変換した文 + 打ちかけのローマ字
            // 打ちかけのキーまで英単語の綴りにした変換 (Revolution の n) なら、打ちかけを後ろに重ねない
            u16 pv = p;
            if (!p.empty() && live_key_.find(u'\x02') != u16::npos && live_top_.size() >= p.size()) {
                bool same = true;
                for (size_t q = 0; q < p.size(); q++) {
                    char16_t x = live_top_[live_top_.size() - p.size() + q], y = p[q];
                    if (x >= u'A' && x <= u'Z') x = char16_t(x + 32);
                    if (y >= u'A' && y <= u'Z') y = char16_t(y + 32);
                    if (x != y) same = false;
                }
                if (same) pv.clear();
            }
            v.text = fz + (options.space_literal ? settle_spaces(live_top_) : live_top_) + pv;
            v.caret = int(v.text.size());
            if (!live_top_.empty()) {
                // 打ち間違いを直して 1 位にしたときは、直した所 (打ったままの変換 = 次の候補と違う所) を別の印で見せる
                // (ユーザー 2026-10-23「一瞬 打ち間違えた? と思う。一発で直ってるときはわかるように」)
                const int n = int(live_top_.size());
                int a = 0, b = n;
                if (!typo_top_.empty() && live_top_ == typo_top_) {
                    u16 lit;
                    for (auto& x : live_cands_) if (x != typo_top_) { lit = x; break; }
                    if (!lit.empty()) {
                        while (a < n && size_t(a) < lit.size() && live_top_[size_t(a)] == lit[size_t(a)]) a++;
                        int q = 0;
                        while (q < n - a && size_t(q) < lit.size() - size_t(a) && live_top_[size_t(n - 1 - q)] == lit[lit.size() - 1 - size_t(q)]) q++;
                        b = n - q;
                        if (a >= b) { a = 0; b = n; }
                    }
                    if (a > 0) v.spans.push_back({f, a, SpanKind::Converted});
                    v.spans.push_back({f + a, b - a, SpanKind::Corrected});
                    if (b < n) v.spans.push_back({f + b, n - b, SpanKind::Converted});
                } else {
                    v.spans.push_back({f, n, SpanKind::Converted});
                }
            }
            if (!p.empty()) v.spans.push_back({f + int(live_top_.size()), int(p.size()), SpanKind::Input});
        } else if (live_stale()) {
            const u16 top = options.space_literal ? settle_spaces(live_top_) : live_top_;
            const u16 rest = kana_.substr(live_read_.size()) + p;
            v.text = fz + top + rest;
            v.caret = int(v.text.size());
            v.spans.push_back({f, int(top.size()), SpanKind::Converted});
            if (!rest.empty()) v.spans.push_back({f + int(top.size()), int(rest.size()), SpanKind::Input});
        } else {
            u16 in = kana_.substr(0, caret_) + p + kana_.substr(caret_);
            v.text = fz + in;
            v.caret = f + int(caret_ + p.size());
            if (!in.empty()) v.spans.push_back({f, int(in.size()), SpanKind::Input});
        }
        if (!live_cands_.empty() && options.live) {   // 打っている間の候補の窓は live のときだけ (リアルタイム変換だけでも動く)
            v.cand_open = true;
            v.cands = live_cands_;
            for (auto& x : v.cands) v.cand_notes.push_back(sugg_note(x));
            v.cand_inferred = unknown_.enabled() ? unknown_.inferred_flags(kana_, v.cands) : std::vector<bool>(v.cands.size(), false);
            v.cand_sel = -1;
        }
    } else if (state_ == State::Convert) {
        activate_sugg(segs_[focus_]);
        for (size_t i = 0; i < segs_.size(); i++) {
            int st = int(v.text.size());
            v.text += segs_[i].surface;
            int len = int(segs_[i].surface.size());
            if (len) v.spans.push_back({st, len, i == focus_ ? SpanKind::Focused : SpanKind::Converted});
            if (i == focus_) { v.anchor = st; v.caret = st + len; }
        }
        if (cand_open_) {
            v.cand_open = true;
            v.cands = segs_[focus_].cands;
            const Seg& fs = segs_[focus_];
            for (auto& x : v.cands) v.cand_notes.push_back(contains(fs.rephr, x) ? u16(u"言い換え") : sugg_note(x));
            v.cand_inferred = unknown_.enabled() ? unknown_.inferred_flags(fs.reading, v.cands) : std::vector<bool>(v.cands.size(), false);
            v.cand_sel = segs_[focus_].sel;
            v.cand_short = segs_[focus_].tree_k;
            v.cand_scores = segs_[focus_].scores;
            v.cand_scores.resize(v.cands.size(), -1.f);
            v.cand_fork = segs_[focus_].fork_idx;
        }
        if (options.cand_tree && tree_.empty()) {
            // 木が無い (文 1 つで変換した・固定した前の方がある など): 文節の札だけを並べる (強さは分からない = -1)
            int r = 0;
            for (auto& sg : segs_) {
                TreeNode n;
                TreeWord w;
                w.surface = sg.surface;
                w.rs = r;
                w.re = r += int(sg.reading.size());
                w.s = -1;
                n.main.push_back(std::move(w));
                v.tree.push_back(std::move(n));
            }
            int f = 0;
            for (size_t i = 0; i < focus_; i++) f += int(segs_[i].reading.size());
            v.tree_rs = f;
            v.tree_re = f + int(segs_[focus_].reading.size());
        }
        if (options.cand_tree && !tree_.empty()) {
            // 木の語の区間と同じ文節は、今選んでいる表記で見せる (選び直したら木にも出る)
            v.tree = tree_;
            {   // 固定した前の方の文節 (木の外) も、強さの分からない札として頭に
                std::vector<TreeNode> pre;
                int q = -tree_off_;
                for (auto& sg : segs_) {
                    if (q >= 0) break;
                    TreeNode n;
                    TreeWord w;
                    w.surface = sg.surface;
                    w.rs = q;
                    w.re = q += int(sg.reading.size());
                    w.s = -1;
                    n.main.push_back(std::move(w));
                    pre.push_back(std::move(n));
                }
                v.tree.insert(v.tree.begin(), pre.begin(), pre.end());
            }
            int r = -tree_off_;
            for (size_t i = 0; i < segs_.size(); i++) {
                const int rs = r, re = r + int(segs_[i].reading.size());
                r = re;
                if (i == focus_) { v.tree_rs = rs; v.tree_re = re; }
                // 別の区切りを選んでまとめた文節: 木はそのまま (候補の列の別の区切りの行にケーブルがつながる)
                if (!segs_[i].own_reading.empty()) continue;
                for (auto& n : v.tree)
                    for (auto& w : n.main) {
                        if (w.rs != rs || w.re != re) continue;
                        if (w.surface != segs_[i].surface) {
                            // 別の表記にしたら、その表記と元の 1 位を入れ替える (強さも)
                            auto it = std::find_if(w.alts.begin(), w.alts.end(), [&](auto& a) { return a.first == segs_[i].surface; });
                            float s = it != w.alts.end() ? it->second : 0.f;
                            if (it != w.alts.end()) w.alts.erase(it);
                            w.alts.insert(w.alts.begin(), {w.surface, w.s});
                            w.surface = segs_[i].surface;
                            w.s = s;
                        }
                        if (learning_)   // 消した候補は木の帯にも出さない
                            w.alts.erase(std::remove_if(w.alts.begin(), w.alts.end(), [&](auto& a) { return learning_->hidden(segs_[i].reading, a.first); }), w.alts.end());
                    }
            }
        }
    }
    if (state_ != State::Idle && (!kana_.empty() || !romaji_.pending().empty())) {
        // 打ったままの読みの帯 (入力中はいつも。打ちかけのローマ字はそのまま)。固定した所もキーの並びが分かれば読みに戻して頭に付ける
        const u16 pending = romaji_.pending();
        v.typed = kana_ + pending;
        v.typed_fixed = live_shown() && !typo_top_.empty() && live_top_ == typo_top_;
        size_t off = 0;
        if (raw_valid_ && !raw_.empty()) {
            u16 sim;
            std::vector<int32_t> span;
            simulate_raw(sim, span);
            Romaji rest = romaji_;      // simulate_raw は打ちかけも字にするので、そろえて比べる
            const u16 tail = kana_ + rest.flush();
            if (sim.size() >= tail.size() && sim.compare(sim.size() - tail.size(), tail.size(), tail) == 0) {
                off = sim.size() - tail.size();
                v.typed.insert(0, sim, 0, off);
            }
        }
        // ふりがなの熱: 読みの字に合わせて置く (打ちかけの字は 0)
        if (!heat_.empty()) {
            v.typed_heat.assign(v.typed.size(), 0.f);
            for (size_t i = 0; i < heat_.size() && off + i < v.typed_heat.size(); i++) v.typed_heat[off + i] = heat_[i];
        }
        // 直した字: 直した所の読みの区間
        if (v.typed_fixed && !typo_spans_.empty()) {
            v.typed_mark.assign(v.typed.size(), false);
            for (auto& [a, b] : typo_spans_) {
                if (a < 0 || b <= a || size_t(b) > kana_.size()) continue;
                for (size_t k = off + size_t(a); k < off + size_t(b); k++) v.typed_mark[k] = true;
            }
        }
    }
    view_ = std::move(v);
}

}  // namespace shunti
