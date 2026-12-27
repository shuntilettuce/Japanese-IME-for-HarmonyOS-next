#include "meanings.h"

#include <algorithm>
#include <cstring>

namespace shunti {

namespace {

bool is_kanji(char16_t c) { return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || c == u'々' || c == u'〆'; }

bool ends_with(const u16& s, const u16& t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }

// 「,」区切りの読みの中に r があるか
bool has_reading(const std::string& list, const std::string& r) {
    size_t st = 0;
    while (st <= list.size()) {
        size_t en = list.find(',', st);
        if (en == std::string::npos) en = list.size();
        if (en - st == r.size() && list.compare(st, en - st, r) == 0) return true;
        st = en + 1;
    }
    return false;
}

// 五段の活用の字 → 辞書の形の字 (会わ・会い・会っ・会え・会お → 会う)。音便は当てはまる行を全部
const char16_t* godan(char16_t c) {
    switch (c) {
        case u'わ': case u'え': case u'お': case u'う': return u"う";
        case u'い': return u"うくぐ";
        case u'か': case u'き': case u'け': case u'こ': return u"く";
        case u'が': case u'ぎ': case u'げ': case u'ご': return u"ぐ";
        case u'さ': case u'し': case u'せ': case u'そ': return u"す";
        case u'た': case u'ち': case u'て': case u'と': return u"つ";
        case u'な': case u'に': case u'ね': case u'の': return u"ぬ";
        case u'ば': case u'び': case u'べ': case u'ぼ': return u"ぶ";
        case u'ま': case u'み': case u'め': case u'も': return u"む";
        case u'ら': case u'り': case u'れ': case u'ろ': return u"る";
        case u'っ': return u"うつるく";
        case u'ん': return u"むぶぬ";
        default: return u"";
    }
}

}  // namespace

std::vector<Meanings::Row> Meanings::rows(const std::string& word) const {
    std::vector<Row> out;
    if (!size_ || word.empty()) return out;
    // 行の頭で比べる二分探索。見出しが word 以上になる最初の行を探す
    auto line_start = [&](size_t p) { while (p > 0 && data_[p - 1] != '\n') p--; return p; };
    auto line_end = [&](size_t p) {
        const void* e = std::memchr(data_ + p, '\n', size_ - p);
        return e ? size_t(static_cast<const char*>(e) - data_) : size_;
    };
    auto compare = [&](size_t st, size_t en) {   // 見出しと word (バイト順)
        const void* t = std::memchr(data_ + st, '\t', en - st);
        const size_t n = t ? size_t(static_cast<const char*>(t) - (data_ + st)) : en - st;
        const int c = std::memcmp(data_ + st, word.data(), std::min(n, word.size()));
        return c ? c : n < word.size() ? -1 : n > word.size() ? 1 : 0;
    };
    size_t lo = 0, hi = size_;
    while (lo < hi) {
        const size_t st = line_start(lo + (hi - lo) / 2), en = line_end(st);
        if (compare(st, en) < 0) lo = std::min(en + 1, size_);
        else hi = st;
    }
    while (lo < size_) {
        const size_t en = line_end(lo);
        if (compare(lo, en) != 0) break;
        const std::string line(data_ + lo, en - lo);
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (b != std::string::npos) out.push_back({line.substr(a + 1, b - a - 1), line.substr(b + 1)});
        lo = std::min(en + 1, size_);
    }
    return out;
}

bool Meanings::lookup(const u16& word, const u16& reading, Meaning& out) const {
    const std::vector<Row> rs = rows(to_utf8(word));
    const std::string r = to_utf8(reading);
    const Row* hit = nullptr;
    for (auto& x : rs) if (r.empty() || has_reading(x.readings, r)) { hit = &x; break; }
    if (!hit) for (auto& x : rs) if (x.readings.empty()) { hit = &x; break; }   // 読みが書いていない項
    if (!hit) return false;
    std::string text = hit->text;
    if (!text.empty() && text[0] == '=') {   // かなの見出しの意味を使う (会う → あう)
        const std::vector<Row> to = rows(text.substr(1));
        text.clear();
        for (auto& x : to) if (!x.text.empty() && x.text[0] != '=') { text = x.text; break; }
        if (text.empty()) return false;
    }
    for (size_t i = 0; (i = text.find("\\n", i)) != std::string::npos; i++) text.replace(i, 2, "\n");
    out.word = word;
    out.text = from_utf8(text);
    return true;
}

// そのままの形か、活用を辞書の形に戻した形で引く
bool Meanings::lookup_stem(const u16& stem, const u16& reading, Meaning& out) const {
    if (stem.empty()) return false;
    if (lookup(stem, reading, out)) return true;
    if (std::none_of(stem.begin(), stem.end(), is_kanji)) return false;   // かなだけの語は活用を戻すと別の語に当たりやすい
    // 終わりの cut を外して add を付けた形。読みも同じように直す (読みの終わりが違えば使わない)
    auto changed = [&](const u16& cut, const u16& add) {
        if (stem.size() <= cut.size() || !ends_with(stem, cut)) return false;
        if (!reading.empty() && !ends_with(reading, cut)) return false;
        return lookup(stem.substr(0, stem.size() - cut.size()) + add,
                      reading.empty() ? reading : reading.substr(0, reading.size() - cut.size()) + add, out);
    };
    if (stem == u"来" && (reading == u"き" || reading == u"こ")) return lookup(u"来る", u"くる", out);
    for (const char16_t* cut : {u"かった", u"かっ", u"くて", u"けれ", u"かろ", u"く", u"さ"})
        if (changed(cut, u"い")) return true;
    const char16_t last = stem.back();
    if (is_hira(last))
        for (const char16_t* p = godan(last); *p; p++)
            if (changed(u16(1, last), u16(1, *p))) return true;
    return changed(u"", u"る") || changed(u"", u"い");   // 食べ → 食べる、高 (高すぎる) → 高い
}

Meaning Meanings::find(const u16& surface, const u16& reading, const u16& tail_s, const u16& tail_r) const {
    Meaning m;
    if (!size_ || surface.empty()) return m;
    if (surface.size() < 3 && std::all_of(surface.begin(), surface.end(), is_hira)) return m;   // そう・して などの短いかな
    if (lookup(surface, reading, m)) return m;
    if (!tail_s.empty() && surface.size() > tail_s.size() && ends_with(surface, tail_s)) {
        const bool r = reading.size() > tail_r.size() && ends_with(reading, tail_r);
        if (reading.empty() || r)
            if (lookup_stem(surface.substr(0, surface.size() - tail_s.size()), r ? reading.substr(0, reading.size() - tail_r.size()) : u16(), m)) return m;
    }
    lookup_stem(surface, reading, m);
    return m;
}

}  // namespace shunti
