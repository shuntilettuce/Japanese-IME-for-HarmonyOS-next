// 同じ読みの語 (教会・協会、発酵・発光) を、前後の文字列から選び直すための表。
// 表は FineWeb-2 の日本語 (ウェブの文章) の文から数えて学んだもので、語ごとの決め打ちは無い (作り方は tools/context_words)。
// 表の形 (リトルエンディアン): "KCW1"・組の数・{読みのハッシュ, 位置} の並び (ハッシュの順)。位置から先は
//   読み・表記の数 K・表記 (どれも 1 バイトの長さ + UTF-16)・手がかりの数 m・手がかりのハッシュ 24 ビット × m (小さい順)・
//   重み 4 ビット × K を 1 行 (バイトに切り上げ) として m 行
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace context_words {

using str = std::u32string;

constexpr float SCALE = 0.4f;   // 重みの 1 目盛り (4 ビットの -7〜7)

inline bool is_kanji(char32_t c) { return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || c == 0x3005; }
inline bool is_kata(char32_t c) { return (c >= 0x30A1 && c <= 0x30FA) || c == 0x30FC; }
inline uint32_t mix(uint32_t h, uint32_t v) { h ^= v; h *= 16777619u; h ^= h >> 13; return h; }
inline uint32_t hash_reading(const str& r) { uint32_t h = 2166136261u; for (char32_t c : r) h = mix(h, uint32_t(c)); return h; }

// 語の前の文 pre と後ろの文 post の手がかり (ハッシュ 24 ビット)。学習と変換で同じものを使う:
//   - すぐ前・すぐ後ろの 1〜4 字の並び
//   - 前 20 字・後ろ 14 字にある漢字の 2 字の並びとカタカナの語。語からの近さで 3 段に分ける (6 字以内の前・後ろ、それより遠く)
inline void features(const str& pre, const str& post, std::vector<uint32_t>& out) {
    out.clear();
    for (size_t n = 1; n <= 4; n++) {
        if (pre.size() >= n) { uint32_t h = 2166136261u ^ uint32_t(0x11 * n); for (size_t i = pre.size() - n; i < pre.size(); i++) h = mix(h, uint32_t(pre[i])); out.push_back(h & 0xFFFFFF); }
        if (post.size() >= n) { uint32_t h = 2166136261u ^ uint32_t(0x1111 * n); for (size_t i = 0; i < n; i++) h = mix(h, uint32_t(post[i])); out.push_back(h & 0xFFFFFF); }
    }
    const size_t bag_from = out.size();
    const auto bag = [&](const str& s, bool before) {
        for (size_t i = 0; i + 1 < s.size(); i++) {
            uint32_t h = 0;
            size_t len = 2;
            if (is_kanji(s[i])) h = mix(mix(0x77777777u, uint32_t(s[i])), uint32_t(s[i + 1]));
            else if (is_kata(s[i]) && (i == 0 || !is_kata(s[i - 1]))) {
                size_t j = i;
                h = 0x33333333u;
                while (j < s.size() && is_kata(s[j])) h = mix(h, uint32_t(s[j++]));
                len = j - i;
                if (len < 2) h = 0;
            }
            if (!h) continue;
            const size_t dist = before ? s.size() - i - len : i;
            h = mix(h, dist <= 6 ? (before ? 1 : 2) : 3) & 0xFFFFFF;
            bool have = false;   // 同じ語が 2 度出ても 1 つと数える
            for (size_t q = bag_from; q < out.size(); q++) have = have || out[q] == h;
            if (!have) out.push_back(h);
        }
    };
    bag(pre.size() > 20 ? pre.substr(pre.size() - 20) : pre, true);
    bag(post.substr(0, 14), false);
}

class Table {
public:
    struct Group {
        std::vector<str> surfaces;
        const uint8_t* hashes = nullptr;
        const uint8_t* weights = nullptr;
        uint32_t m = 0;
    };

    // data は使い終わるまで持っておくこと。形が違えば false (表は空のまま)
    bool open(const void* data, size_t size) {
        p_ = nullptr;
        const uint8_t* p = static_cast<const uint8_t*>(data);
        if (!p || size < 8 || std::memcmp(p, "KCW1", 4) != 0) return false;
        const uint32_t n = u32(p + 4);
        if (n > (size - 8) / 8) return false;
        p_ = p; size_ = size; n_ = n;
        return true;
    }
    bool empty() const { return !p_ || !n_; }

    bool find(const str& reading, Group& g) const {
        if (empty()) return false;
        const uint32_t h = hash_reading(reading);
        uint32_t lo = 0, hi = n_;
        while (lo < hi) { const uint32_t mid = (lo + hi) / 2; if (u32(p_ + 8 + size_t(mid) * 8) < h) lo = mid + 1; else hi = mid; }
        for (; lo < n_ && u32(p_ + 8 + size_t(lo) * 8) == h; lo++) {
            size_t at = u32(p_ + 12 + size_t(lo) * 8);
            str r;
            if (!text(at, r) || r != reading || at >= size_) continue;
            const int k = p_[at++];
            g.surfaces.assign(size_t(k), str());
            bool ok = true;
            for (int i = 0; ok && i < k; i++) ok = text(at, g.surfaces[size_t(i)]);
            if (!ok || at + 4 > size_) return false;
            g.m = u32(p_ + at);
            at += 4;
            if (g.m > size_ || at + size_t(g.m) * (3 + row(size_t(k))) > size_) return false;
            g.hashes = p_ + at;
            g.weights = g.hashes + size_t(g.m) * 3;
            return true;
        }
        return false;
    }

    // 表記ごとの点数。大きいほど、その前後に出やすい。手がかりが 1 つも無ければ全部 0
    static void score(const Group& g, const std::vector<uint32_t>& fs, std::vector<float>& out) {
        const size_t k = g.surfaces.size(), w = row(k);
        out.assign(k, 0.0f);
        for (const uint32_t h : fs) {
            uint32_t lo = 0, hi = g.m;
            while (lo < hi) { const uint32_t mid = (lo + hi) / 2; if (u24(g.hashes + size_t(mid) * 3) < h) lo = mid + 1; else hi = mid; }
            if (lo >= g.m || u24(g.hashes + size_t(lo) * 3) != h) continue;
            const uint8_t* r = g.weights + size_t(lo) * w;
            for (size_t i = 0; i < k; i++) out[i] += SCALE * float(int((r[i / 2] >> (i % 2 * 4)) & 15) - 8);
        }
    }
    static size_t row(size_t k) { return (k + 1) / 2; }

private:
    static uint32_t u24(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }
    static uint32_t u32(const uint8_t* p) { return u24(p) | uint32_t(p[3]) << 24; }
    bool text(size_t& at, str& s) const {
        if (at >= size_) return false;
        const size_t n = p_[at++];
        if (at + n * 2 > size_) return false;
        s.resize(n);
        for (size_t i = 0; i < n; i++) s[i] = char32_t(p_[at + i * 2] | p_[at + i * 2 + 1] << 8);
        at += n * 2;
        return true;
    }
    const uint8_t* p_ = nullptr;
    size_t size_ = 0;
    uint32_t n_ = 0;
};

}  // namespace context_words
