// 音声入力 (β、2026-11-23): 音響モデル E2plus2 (音素) → 迷いごと上位 5 列 → 音素を入口にした変換モデル (XS2L) で選び直す
//   PhRecognizer v; v.open(lex_ph, model, e2ph, hear_ops のパス, 表記ゆれの表);  auto r = v.recognize(pcm, n);
// 1 本の音素の列だけを渡すと、音響モデルの迷いが捨てられる。CTC の prefix beam search で上位 N 列を出し、
// それぞれを変換して 合計 = 変換のスコア (−コスト/1000) + LAM × 音の log p の大きい方を選ぶ (作者の文字起こし 211 文で CER 22.7 → 20.4)。
// 確信度 = 候補の合計を softmax した、選んだ文の確率 (同じ文になった列は足す)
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

// E2plus2 の音素の列の並び (vocab.json の ph。0 = blank) と、エンジンの音素の番号 (1〜42、vph::PH の順)
inline const char* E2PH[] = {"_", "N", "a", "b", "by", "ch", "cl", "d", "e", "f", "g", "gy", "h", "hy", "i", "j", "k", "ky", "m", "my",
                             "n", "ny", "o", "p", "py", "r", "ry", "s", "sh", "t", "ts", "u", "v", "w", "y", "z"};
inline const char* ENGPH[] = {"A","E","I","N","O","U","a","b","by","ch","cl","d","dy","e","f","g","gy","h","hy","i","j","k","ky","m","my","n","ny",
                              "o","p","py","r","ry","s","sh","t","ts","ty","u","v","w","y","z"};

class PhRecognizer {
public:
    static constexpr int BEAM = 100, NLIST = 5;
    static constexpr double LAM = 2.0, CUT = -6.907755;   // CUT = log(1e-3): これより小さい音素はそのフレームで伸ばさない

    bool open(const uint8_t* lex, size_t ls, const uint8_t* model, size_t ms, const uint8_t* e2, size_t es, const char* hear_ops,
              const std::u16string& variants) {
        close();
        if (!e2_.load(e2, es) || e2_.nc != 36) return false;
        e_ = kkc_open(lex, ls, model, ms);
        if (!e_) return false;
        if (kkc_voice_hear(hear_ops) <= 0) { close(); return false; }
        if (!variants.empty()) kkc_set_variants(e_, (const uint16_t*)variants.data(), int(variants.size()));
        for (int j = 0; j < 36; j++) {
            map_[j] = 0;
            for (int i = 0; i < 42; i++) if (!std::strcmp(E2PH[j], ENGPH[i])) map_[j] = uint8_t(i + 1);
        }
        return true;
    }
    void close() { if (e_) kkc_close(e_); e_ = nullptr; }
    ~PhRecognizer() { close(); }

    Result recognize(const float* pcm, int n) {
        Result R;
        if (!e_ || n <= 0) return R;
        auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        const double t0 = now();
        std::vector<float> lp;
        const int TT = e2_.run(pcm, n, lp);
        const double t1 = now();
        R.ac_ms = t1 - t0;
        if (TT <= 0) return R;
        const auto hy = beam(lp, TT);
        struct C { std::u16string text; double score; std::vector<std::u16string> all; };
        std::vector<C> cs;
        std::vector<uint16_t> out(1 << 15);
        for (size_t h = 0; h < hy.size() && int(h) < NLIST; h++) {
            std::vector<uint8_t> ids;
            for (int s : hy[h].first) if (map_[s]) ids.push_back(map_[s]);
            double cost = 0;
            const int m = kkc_convert_phones(e_, ids.data(), int(ids.size()), 10, out.data(), int(out.size()), &cost);
            std::string ph;
            for (int s : hy[h].first) { if (!ph.empty()) ph += ' '; ph += E2PH[s]; }
            const std::u16string ph16(ph.begin(), ph.end());
            if (h == 0) { R.base = ph16; R.greedy = ph16; }
            if (m <= 0) continue;
            C c;
            for (int i = 0, k = 0; k < m; k++) {
                std::u16string s;
                while (out[size_t(i)]) s.push_back(char16_t(out[size_t(i++)]));
                i++;
                c.all.push_back(s);
            }
            c.text = c.all[0];
            c.score = -cost / 1000.0 + LAM * hy[h].second;
            R.alts.push_back({ph16, hy[h].second, c.score, int32_t(std::min(cost, 2e9))});
            cs.push_back(std::move(c));
        }
        R.conv_ms = now() - t1;
        if (cs.empty()) return R;
        // 確信度: 合計の softmax を、同じ文になった列で足す
        double mx = -1e300;
        for (auto& c : cs) mx = std::max(mx, c.score);
        std::map<std::u16string, double> agg;
        double z = 0;
        for (auto& c : cs) { const double p = std::exp(c.score - mx); agg[c.text] += p; z += p; }
        size_t best = 0;
        for (size_t i = 1; i < cs.size(); i++) if (cs[i].score > cs[best].score) best = i;
        R.conf = agg[cs[best].text] / z;
        // 候補: 選んだ文、ほかの列の 1 位 (合計の順)、選んだ列の 2 位以下
        std::vector<size_t> ord(cs.size());
        for (size_t i = 0; i < ord.size(); i++) ord[i] = i;
        std::stable_sort(ord.begin(), ord.end(), [&](size_t a, size_t b) { return cs[a].score > cs[b].score; });
        auto add = [&](const std::u16string& s) { if (!s.empty() && std::find(R.cands.begin(), R.cands.end(), s) == R.cands.end()) R.cands.push_back(s); };
        for (size_t i : ord) add(cs[i].text);
        for (auto& s : cs[best].all) add(s);
        return R;
    }

private:
    // CTC の prefix beam search。返り値 = (音素の列 (E2 の番号), log p) を log p の大きい順に
    std::vector<std::pair<std::vector<int>, double>> beam(const std::vector<float>& lp, int TT) const {
        struct P { double b, nb; };
        const double NEG = -1e30;
        auto lae = [](double a, double b) { if (a < b) std::swap(a, b); return b <= -1e29 ? a : a + std::log1p(std::exp(b - a)); };
        std::map<std::vector<int>, P> B;
        B[{}] = {0.0, NEG};
        const int V = 36;
        for (int t = 0; t < TT; t++) {
            const float* row = &lp[size_t(t) * V];
            if (row[0] > -1e-3f) {   // ほぼ blank: どの接頭辞も blank を足すだけ
                for (auto& kv : B) kv.second = {lae(kv.second.b, kv.second.nb) + row[0], NEG};
                continue;
            }
            std::vector<int> cand;
            for (int s = 1; s < V; s++) if (row[s] > CUT) cand.push_back(s);
            std::map<std::vector<int>, P> nb;
            auto put = [&](const std::vector<int>& k, double b, double n) {
                auto it = nb.find(k);
                if (it == nb.end()) nb[k] = {b, n};
                else { it->second.b = lae(it->second.b, b); it->second.nb = lae(it->second.nb, n); }
            };
            for (auto& kv : B) {
                const std::vector<int>& k = kv.first;
                const double pb = kv.second.b, pn = kv.second.nb, tot = lae(pb, pn);
                put(k, tot + row[0], NEG);
                const int last = k.empty() ? -1 : k.back();
                for (int s : cand) {
                    std::vector<int> k2 = k;
                    k2.push_back(s);
                    if (s == last) { put(k, NEG, pn + row[s]); put(k2, NEG, pb + row[s]); }
                    else put(k2, NEG, tot + row[s]);
                }
            }
            std::vector<std::pair<double, const std::vector<int>*>> v;
            for (auto& kv : nb) v.push_back({lae(kv.second.b, kv.second.nb), &kv.first});
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
            std::map<std::vector<int>, P> keep;
            for (size_t i = 0; i < v.size() && int(i) < BEAM; i++) keep[*v[i].second] = nb[*v[i].second];
            B.swap(keep);
        }
        std::vector<std::pair<std::vector<int>, double>> r;
        for (auto& kv : B) r.push_back({kv.first, lae(kv.second.b, kv.second.nb)});
        std::sort(r.begin(), r.end(), [](auto& a, auto& b) { return a.second > b.second; });
        return r;
    }

    kkc_engine* e_ = nullptr;
    E1 e2_;
    uint8_t map_[36] = {};
};

}  // namespace voice
