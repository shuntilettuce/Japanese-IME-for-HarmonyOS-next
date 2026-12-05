// 声の入力 (12/01): 音響モデル E3b (音素 + キメラ音素の高低) → 迷いつきの入口と極太の直し → XS3L0 (迷いの入口を学んだ変換モデル)
//   HeardRecognizer v; v.open(lex_ph, model, e3, hear_ops のパス, 表記ゆれの表);  auto r = v.recognize(pcm, n);
// 学習側の評価 (shuntllim の kkc/listen/eval_dictation.py の E3b極太) と同じ入口を作る:
//   聞いた音素 = フレームごとの 1 位の切れ目 (前のフレームと違う空白以外の 1 位)。音素ごとに 1 位の q・2 位の音素と q・キメラの 1 位の高低
//   極太の直し = voice_exp/tools/shuntear/s1l_alt.py の alts_one と同じ (q = −log p × 16 を 0〜255 に丸めた値から作る)
// 文節ツリー (r.tree): ラティスのエッジを、そのエッジを通る最良のパスのコストの順に区間ごとに並べたもの。
//   作者の文字起こし 211 文で、文全体の上位 5 に正解 41.2% → 区間ごとに 5 個から区切りも選べると 65.9% (12/01 測定)
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "engine.h"
#include "voice_core.h"
#include "voice_e1.h"

namespace voice {

// 文節ツリー: 音素の位置 0..n の上の区間ごとの候補
struct Tree {
    int n = 0;
    struct Cand { std::u16string text; double marg; };
    std::map<std::pair<int, int>, std::vector<Cand>> span;   // (始め, 終わり) -> 候補 (コストの小さい順、表記の重複なし)
    std::map<std::pair<int, int>, double> span_suf;          // 区間 (s, e) のエッジのうち、そこから最後までの最良のコスト (後ろを並べ直すとき用)
    std::map<std::pair<int, int>, std::u16string> suf_text;  // そのエッジの表記
    // 区間の 1 番の表記: 1 位の文の区切りの上では最良のパスの語、後ろを並べ直した所では後ろが最良になる語
    std::u16string text_of(std::pair<int, int> k) const { auto it = suf_text.find(k); return it == suf_text.end() ? std::u16string() : it->second; }
    // 位置 p から最後までの最良の区切り [(s, e)]。1 位の文の区切りは best_from(0)
    std::vector<std::pair<int, int>> best_from(int p) const {
        std::vector<std::pair<int, int>> out;
        while (p < n) {
            int be = -1; double bc = 1e300;
            for (auto it = span_suf.lower_bound({p, 0}); it != span_suf.end() && it->first.first == p; ++it)
                if (it->second < bc || (it->second == bc && it->first.second > be)) { bc = it->second; be = it->first.second; }
            if (be < 0) break;
            out.push_back({p, be});
            p = be;
        }
        return out;
    }
    // 区間 s から始まる候補のある終わりの位置 (小さい順)
    std::vector<int> ends_from(int s) const {
        std::vector<int> o;
        for (auto it = span.lower_bound({s, 0}); it != span.end() && it->first.first == s; ++it) o.push_back(it->first.second);
        return o;
    }
};

struct HeardResult : Result {
    Tree tree;
    std::vector<uint8_t> heard;   // 聞いた音素 (エンジンの番号 1〜42、試験で学習側と比べる用)
};

class HeardRecognizer {
public:
    static constexpr int BEAM = 5, MAXOUT = 15, NCAND = 6, TREE_K = 10;
    static constexpr double P_MIN = 0.01;           // s1l_alt.py の P_MIN
    static constexpr int ALT_K = 2, ALT_SPAN = 4, ALT_CAP = 20000;   // 学習の --alt 2,4,20000,0,99
    static constexpr double ALT_LAM = 0, ALT_MAX = 99;

    bool open(const uint8_t* lex, size_t ls, const uint8_t* model, size_t ms, const uint8_t* e3, size_t es, const char* hear_ops,
              const std::u16string& variants) {
        close();
        if (!e3_.load(e3, es) || e3_.nc != 36 || e3_.nk2 <= 0) return false;
        e_ = kkc_open(lex, ls, model, ms);
        if (!e_) return false;
        if (kkc_voice_hear(hear_ops) <= 0) { close(); return false; }
        if (!variants.empty()) kkc_set_variants(e_, (const uint16_t*)variants.data(), int(variants.size()));
        for (int j = 0; j < 36; j++) {
            m2p_[j] = 0;
            for (int i = 0; i < 42; i++) if (!std::strcmp(E3PH[j], ENGPH[i])) m2p_[j] = uint8_t(i + 1);
        }
        return true;
    }
    void close() { if (e_) kkc_close(e_); e_ = nullptr; }
    ~HeardRecognizer() { close(); }

    // 音響モデルの出口から、エンジンに渡す入口を作る (学習側と同じ)。テストからも呼ぶ
    struct Input {
        std::vector<uint8_t> ids, q1, alt, q2, hl;   // 聞いた音素ごと
        std::vector<uint8_t> xs, xc, xi, xic;        // 極太の直し
    };
    // top: フレームごとの上位 4 (E3b の列の番号) と q (−log p × 16 を丸めた値)、chl: フレームごとのキメラの 1 位の高低
    Input make_input(const std::vector<uint8_t>& top, const std::vector<uint8_t>& q, const std::vector<uint8_t>& chl, int F) const {
        Input in;
        int prev = 0;
        for (int f = 0; f < F; f++) {
            const int t = top[size_t(f) * 4];
            if (t && t != prev && m2p_[t]) {
                int al = 0, aq = 255;
                for (int r = 1; r < 4; r++) {
                    const int c = top[size_t(f) * 4 + r];
                    if (c && c != t && m2p_[c]) { al = m2p_[c]; aq = q[size_t(f) * 4 + r]; break; }
                }
                in.ids.push_back(m2p_[t]); in.q1.push_back(q[size_t(f) * 4]); in.alt.push_back(uint8_t(al)); in.q2.push_back(uint8_t(aq));
                in.hl.push_back(chl[size_t(f)]);
            }
            prev = t;
        }
        alts_one(top, q, F, in);
        return in;
    }

    HeardResult recognize(const float* pcm, int n) {
        HeardResult R;
        if (!e_ || n <= 0) return R;
        auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        const double t0 = now();
        std::vector<float> lp, lc;
        const int F = e3_.run(pcm, n, lp, &lc);
        const double t1 = now();
        R.ac_ms = t1 - t0;
        if (F <= 0) return R;
        // フレームごとの上位 4 と q (dump_post_eval.py: topk(4)、q = round(clamp(−lp × 16, 0, 255)))、キメラの 1 位の高低
        std::vector<uint8_t> top(size_t(F) * 4), q(size_t(F) * 4), chl(static_cast<size_t>(F));   // chl(size_t(F)) は関数の宣言と読まれる
        std::string greedy;
        int gprev = 0;
        for (int f = 0; f < F; f++) {
            const float* r = &lp[size_t(f) * 36];
            int ix[36];
            for (int i = 0; i < 36; i++) ix[i] = i;
            std::partial_sort(ix, ix + 4, ix + 36, [&](int a, int b) { return r[a] > r[b] || (r[a] == r[b] && a < b); });
            for (int k = 0; k < 4; k++) {
                top[size_t(f) * 4 + k] = uint8_t(ix[k]);
                q[size_t(f) * 4 + k] = uint8_t(std::lround(std::min(255.0f, std::max(0.0f, -r[ix[k]] * 16.0f))));
            }
            const float* c = &lc[size_t(f) * size_t(e3_.nk2)];
            int cb = 0;
            for (int i = 1; i < e3_.nk2; i++) if (c[i] > c[cb]) cb = i;
            chl[size_t(f)] = uint8_t(e3_.hl2[size_t(cb)]);
            if (ix[0] && ix[0] != gprev) { if (!greedy.empty()) greedy += ' '; greedy += E3PH[ix[0]]; }
            gprev = ix[0];
        }
        R.greedy = std::u16string(greedy.begin(), greedy.end());
        R.base = R.greedy;
        const Input in = make_input(top, q, chl, F);
        if (in.ids.empty()) { R.conv_ms = now() - t1; return R; }
        R.heard = in.ids;
        std::vector<uint16_t> out(1 << 16);
        double cost = 0;
        const int m = kkc_convert_heard(e_, in.ids.data(), in.q1.data(), in.alt.data(), in.q2.data(), in.hl.data(), int(in.ids.size()),
                                        in.xs.data(), in.xc.data(), in.xi.data(), in.xic.data(), ALT_K, ALT_SPAN, ALT_CAP, ALT_LAM, ALT_MAX,
                                        BEAM, MAXOUT, out.data(), int(out.size()), &cost);
        for (int i = 0, k = 0; k < m; k++) {
            std::u16string s;
            while (out[size_t(i)]) s.push_back(char16_t(out[size_t(i++)]));
            i++;
            if (!s.empty() && std::find(R.cands.begin(), R.cands.end(), s) == R.cands.end() && int(R.cands.size()) < NCAND) R.cands.push_back(s);
        }
        if (m > 0) build_tree(R.tree);
        R.conv_ms = now() - t1;
        return R;
    }

private:
    inline static const char* E3PH[] = {"_", "N", "a", "b", "by", "ch", "cl", "d", "e", "f", "g", "gy", "h", "hy", "i", "j", "k", "ky", "m", "my",
                                        "n", "ny", "o", "p", "py", "r", "ry", "s", "sh", "t", "ts", "u", "v", "w", "y", "z"};
    inline static const char* ENGPH[] = {"A","E","I","N","O","U","a","b","by","ch","cl","d","dy","e","f","g","gy","h","hy","i","j","k","ky","m","my","n","ny",
                                         "o","p","py","r","ry","s","sh","t","ts","ty","u","v","w","y","z"};

    // s1l_alt.py の alts_one と同じ (seg・gap は 0 = 空白、1〜42 = エンジンの音素の番号)
    void alts_one(const std::vector<uint8_t>& ids, const std::vector<uint8_t>& q, int F, Input& in) const {
        int nn = 0, prev = 0;
        for (int f = 0; f < F; f++) { const int t = ids[size_t(f) * 4]; if (t && t != prev && m2p_[t]) nn++; prev = t; }
        in.xs.assign(size_t(nn) * 4, 0); in.xc.assign(size_t(nn) * 4, 0); in.xi.assign(size_t(nn + 1) * 2, 0); in.xic.assign(size_t(nn + 1) * 2, 0);
        double seg[43] = {}, gap[43] = {};
        int cur = -1, top = 0, gi = 0;
        prev = 0;
        auto q8 = [](double c) { return uint8_t(c < 0 ? 0 : c > 255 ? 255 : int(c + 0.5)); };
        for (int f = 0; f <= F; f++) {
            const int t = f < F ? ids[size_t(f) * 4] : 0;
            const bool nw = f < F && t != 0 && t != prev && m2p_[t] > 0;
            const bool speech = f < F && t != 0 && m2p_[t] > 0;
            if ((nw || f == F) && cur >= 0) {   // 前の音素を閉じる
                const double pt = std::max(seg[top], 1e-9);
                for (int r = 0; r < 4; r++) {
                    int best = -1; double bp = 0;
                    for (int k = 0; k < 43; k++) if (k != top && seg[k] >= P_MIN && seg[k] > bp) { best = k; bp = seg[k]; }
                    if (best < 0) break;
                    in.xs[size_t(cur) * 4 + r] = uint8_t(best == 0 ? 255 : best);
                    in.xc[size_t(cur) * 4 + r] = q8(16.0 * std::log(pt / bp));
                    seg[best] = -1.0;
                }
                std::fill(seg, seg + 43, 0.0);
            }
            if (nw || f == F) {   // 間を閉じる (gi = 次の聞いた音素の番号)
                for (int r = 0; r < 2; r++) {
                    int best = -1; double bp = 0;
                    for (int k = 1; k < 43; k++) if (gap[k] >= P_MIN && gap[k] > bp) { best = k; bp = gap[k]; }
                    if (best < 0) break;
                    in.xi[size_t(gi) * 2 + r] = uint8_t(best);
                    in.xic[size_t(gi) * 2 + r] = q8(-16.0 * std::log(bp));
                    gap[best] = -1.0;
                }
                std::fill(gap, gap + 43, 0.0);
                if (f == F) break;
                cur++; gi++; top = m2p_[t];
            }
            for (int r = 0; r < 4; r++) {
                const int c = ids[size_t(f) * 4 + r];
                const int k = c == 0 ? 0 : m2p_[c];
                if (c != 0 && k == 0) continue;
                const double p = std::exp(-q[size_t(f) * 4 + r] / 16.0);
                if ((cur >= 0 && speech && t == prev) || nw) { if (p > seg[k]) seg[k] = p; }
                else if (k != 0) { if (p > gap[k]) gap[k] = p; }
            }
            prev = t;
        }
    }

    void build_tree(Tree& T) const {
        std::vector<int32_t> s(1 << 18), en(1 << 18);
        std::vector<double> mg(1 << 18), sf(1 << 18);
        std::vector<uint16_t> sb(1 << 22);
        const int m = kkc_ph_edges(e_, s.data(), en.data(), mg.data(), sf.data(), int(s.size()), sb.data(), int(sb.size()));
        if (m <= 0) return;
        std::map<std::pair<int, int>, std::map<std::u16string, double>> acc;
        for (int i = 0, w = 0; i < m; i++) {
            std::u16string t;
            while (sb[size_t(w)]) t.push_back(char16_t(sb[size_t(w++)]));
            w++;
            T.n = std::max(T.n, int(en[size_t(i)]));
            if (t.empty() || en[size_t(i)] <= s[size_t(i)] || mg[size_t(i)] >= 1e29) continue;
            const std::pair<int, int> key{s[size_t(i)], en[size_t(i)]};
            auto& a = acc[key];
            auto it = a.find(t);
            if (it == a.end() || mg[size_t(i)] < it->second) a[t] = mg[size_t(i)];
            auto js = T.span_suf.find(key);
            if (js == T.span_suf.end() || sf[size_t(i)] < js->second) { T.span_suf[key] = sf[size_t(i)]; T.suf_text[key] = t; }
        }
        for (auto& kv : acc) {
            std::vector<Tree::Cand> v;
            for (auto& x : kv.second) v.push_back({x.first, x.second});
            std::sort(v.begin(), v.end(), [](const Tree::Cand& a, const Tree::Cand& b) { return a.marg < b.marg || (a.marg == b.marg && a.text < b.text); });
            if (int(v.size()) > TREE_K) v.resize(TREE_K);
            T.span[kv.first] = std::move(v);
        }
    }

    kkc_engine* e_ = nullptr;
    E1 e3_;
    uint8_t m2p_[36] = {};
};

}  // namespace voice
