// extract.py の出力から、同じ読みの語を前後の文字列で選ぶ表 (kkc_context.bin) を作る。
//   g++ -O2 -std=c++17 -I../../entry/src/main/cpp train.cpp -lpthread -o train
//   ./train <出力> <大きさの上限 (KB)> <入力…>
// 読みごとに、前後の手がかり (context_words.h の features) から表記を当てる多項ロジスティック回帰を学び、効く手がかりから順に上限まで残す。
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "context_words.h"

using context_words::str;
using std::string;

constexpr int MIN_WORD = 40;        // これより少ない表記は入れない
constexpr int MAX_EXAMPLES = 4000;  // 表記ごとに学ぶ文の数の上限
constexpr int MIN_FEATURE = 4;      // これより少ない手がかりは使わない
constexpr size_t MAX_SURFACES = 12;
constexpr int EPOCHS = 8;
constexpr float RATE = 0.1f, L2 = 2e-4f, MIN_WEIGHT = 0.2f;
constexpr int THREADS = 4;

static str u32(const string& s) {
    str o;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        char32_t v = n == 1 ? c : c & (0xFF >> (n + 1));
        for (int k = 1; k < n; k++) v = v << 6 | (s[i + size_t(k)] & 63);
        o.push_back(v);
        i += size_t(n);
    }
    return o;
}

struct Token { string surface, reading; char pos; };
static void parse(const string& line, std::vector<Token>& out) {
    out.clear();
    for (size_t i = 0; i < line.size();) {
        size_t e = line.find(' ', i);
        if (e == string::npos) e = line.size();
        const size_t b = line.rfind('/', e - 1), a = b == string::npos || b == 0 ? string::npos : line.rfind('/', b - 1);
        if (a != string::npos && a >= i && b > a) out.push_back({line.substr(i, a - i), line.substr(a + 1, b - a - 1), line[b + 1]});
        i = e + 1;
    }
}
static bool content(const Token& t) { return std::strchr("NVAJDs", t.pos) != nullptr; }

struct Example { int y; size_t from; int n; };
struct Group {
    string reading;
    std::vector<string> surfaces;
    std::vector<int> total, used;
    std::vector<Example> examples;
    std::vector<uint32_t> features;
    struct Weight { uint32_t hash; int count; std::vector<float> w; };
    std::vector<Weight> weights;
};

static void train(Group& g) {
    const size_t K = g.surfaces.size();
    std::unordered_map<uint32_t, int> count, id;
    for (uint32_t h : g.features) count[h]++;
    for (auto& c : count) if (c.second >= MIN_FEATURE) { const int n = int(id.size()); id[c.first] = n; }
    std::vector<std::vector<int>> fs(g.examples.size());
    for (size_t i = 0; i < fs.size(); i++)
        for (int j = 0; j < g.examples[i].n; j++) {
            const auto it = id.find(g.features[g.examples[i].from + size_t(j)]);
            if (it != id.end()) fs[i].push_back(it->second);
        }
    std::vector<float> w(id.size() * K, 0), gw(id.size() * K, 1e-3f), b(K, 0), gb(K, 1e-3f), p(K), scale(K);
    for (size_t k = 0; k < K; k++) scale[k] = std::sqrt(float(g.examples.size()) / float(K) / float(std::max(1, g.used[k])));   // 多い表記に寄らないように
    std::vector<size_t> order(g.examples.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::mt19937 rng(7);
    std::shuffle(order.begin(), order.end(), rng);
    for (int ep = 0; ep < EPOCHS; ep++)
        for (size_t i : order) {
            float top = -1e9f, sum = 0;
            for (size_t k = 0; k < K; k++) {
                p[k] = b[k];
                for (int f : fs[i]) p[k] += w[size_t(f) * K + k];
                top = std::max(top, p[k]);
            }
            for (size_t k = 0; k < K; k++) sum += p[k] = std::exp(p[k] - top);
            const int y = g.examples[i].y;
            for (size_t k = 0; k < K; k++) {
                const float d = (p[k] / sum - float(int(k) == y)) * scale[size_t(y)];
                gb[k] += d * d;
                b[k] -= RATE * d / std::sqrt(gb[k]);
                for (int f : fs[i]) {
                    float& x = w[size_t(f) * K + k];
                    float& a = gw[size_t(f) * K + k];
                    const float e = d + L2 * x;
                    a += e * e;
                    x -= RATE * e / std::sqrt(a);
                }
            }
        }
    for (auto& f : id) {   // 切片 b は表に入れない (よく出る表記に寄せるのはモデルの役目)
        std::vector<float> r(w.begin() + long(size_t(f.second) * K), w.begin() + long(size_t(f.second + 1) * K));
        const float mean = std::accumulate(r.begin(), r.end(), 0.0f) / float(K);
        float most = 0;
        for (float& x : r) { x -= mean; most = std::max(most, std::fabs(x)); }
        if (most >= MIN_WEIGHT) g.weights.push_back({f.first, count[f.first], std::move(r)});
    }
    std::vector<Example>().swap(g.examples);
    std::vector<uint32_t>().swap(g.features);
}

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "train <out> <KB> <inputs...>\n"); return 2; }
    const std::vector<string> inputs(argv + 3, argv + argc);
    const auto parallel = [](const auto& f) {
        std::vector<std::thread> t;
        for (int i = 0; i < THREADS; i++) t.emplace_back(f, i);
        for (auto& x : t) x.join();
    };

    // 1. 同じ読みの表記を数える
    std::vector<std::unordered_map<string, int>> part(THREADS);
    parallel([&](int t) {
        std::vector<Token> ts;
        string line;
        for (size_t i = size_t(t); i < inputs.size(); i += THREADS) {
            std::ifstream f(inputs[i]);
            while (std::getline(f, line)) {
                parse(line, ts);
                for (auto& x : ts) {
                    if (!content(x) || x.reading.size() < 6) continue;
                    const str s = u32(x.surface);
                    if (std::any_of(s.begin(), s.end(), context_words::is_kanji) && std::all_of(s.begin(), s.end(), [](char32_t c) { return c < 0x10000; }))
                        part[size_t(t)][x.reading + "\t" + x.surface]++;
                }
            }
        }
    });
    std::map<string, int> all;
    for (auto& m : part) for (auto& x : m) all[x.first] += x.second;
    std::map<string, std::vector<std::pair<int, string>>> by_reading;
    for (auto& x : all) if (x.second >= MIN_WORD) { const size_t a = x.first.find('\t'); by_reading[x.first.substr(0, a)].push_back({x.second, x.first.substr(a + 1)}); }
    std::vector<Group> groups;
    std::unordered_map<string, size_t> index;
    for (auto& x : by_reading) {
        if (x.second.size() < 2) continue;
        std::sort(x.second.rbegin(), x.second.rend());
        Group g;
        g.reading = x.first;
        for (size_t i = 0; i < x.second.size() && i < MAX_SURFACES; i++) { g.surfaces.push_back(x.second[i].second); g.total.push_back(x.second[i].first); g.used.push_back(0); }
        index[g.reading] = groups.size();
        groups.push_back(std::move(g));
    }

    // 2. 学ぶ文を集める (入力のファイルを 1 行ずつ交互に読む)
    {
        std::vector<std::ifstream> in;
        for (auto& p : inputs) in.emplace_back(p);
        std::vector<Token> ts;
        std::vector<uint32_t> fs;
        std::mt19937 rng(1);
        string line;
        for (bool any = true; any;) {
            any = false;
            for (auto& f : in) {
                if (!std::getline(f, line)) continue;
                any = true;
                parse(line, ts);
                str text;
                std::vector<size_t> at;
                for (auto& x : ts) { at.push_back(text.size()); text += u32(x.surface); }
                at.push_back(text.size());
                for (size_t i = 0; i < ts.size(); i++) {
                    const auto it = content(ts[i]) ? index.find(ts[i].reading) : index.end();
                    if (it == index.end()) continue;
                    Group& g = groups[it->second];
                    const size_t y = size_t(std::find(g.surfaces.begin(), g.surfaces.end(), ts[i].surface) - g.surfaces.begin());
                    if (y == g.surfaces.size() || g.used[y] >= MAX_EXAMPLES) continue;
                    if (g.total[y] > MAX_EXAMPLES && int(rng() % unsigned(g.total[y])) >= MAX_EXAMPLES) continue;
                    g.used[y]++;
                    context_words::features(text.substr(0, at[i]), text.substr(at[i + 1]), fs);
                    g.examples.push_back({int(y), g.features.size(), int(fs.size())});
                    g.features.insert(g.features.end(), fs.begin(), fs.end());
                }
            }
        }
    }

    // 3. 読みごとに学ぶ
    std::atomic<size_t> next{0};
    parallel([&](int) { for (size_t i; (i = next++) < groups.size();) train(groups[i]); });

    // 4. 効く手がかり (重みの大きさ × 出た回数の平方根) から順に、上限まで残す
    struct Rank { float v; size_t g, i, bytes; };
    std::vector<Rank> rank;
    size_t size = 8;
    for (size_t g = 0; g < groups.size(); g++) {
        size += 8 + 1 + u32(groups[g].reading).size() * 2 + 1 + 4;
        for (auto& s : groups[g].surfaces) size += 1 + u32(s).size() * 2;
        for (size_t i = 0; i < groups[g].weights.size(); i++) {
            float most = 0;
            for (float x : groups[g].weights[i].w) most = std::max(most, std::fabs(x));
            rank.push_back({most * std::sqrt(float(groups[g].weights[i].count)), g, i, 3 + context_words::Table::row(groups[g].surfaces.size())});
        }
    }
    std::sort(rank.begin(), rank.end(), [](const Rank& a, const Rank& b) { return a.v != b.v ? a.v > b.v : a.g != b.g ? a.g < b.g : a.i < b.i; });
    const size_t limit = size_t(std::atoi(argv[2])) * 1000;
    std::vector<std::vector<size_t>> keep(groups.size());
    size_t kept = 0;
    for (auto& r : rank) {
        if (size + r.bytes > limit) break;
        size += r.bytes;
        keep[r.g].push_back(r.i);
        kept++;
    }

    // 5. 書く (形は context_words.h の頭)
    std::vector<uint8_t> out = {'K', 'C', 'W', '1'};
    const auto put = [&](uint32_t x, int n) { for (int k = 0; k < n; k++) out.push_back(uint8_t(x >> (8 * k))); };
    const auto put_text = [&](const string& s) { const str u = u32(s); put(uint32_t(u.size()), 1); for (char32_t c : u) put(uint32_t(c), 2); };
    std::vector<std::pair<uint32_t, size_t>> order;
    for (size_t g = 0; g < groups.size(); g++) order.push_back({context_words::hash_reading(u32(groups[g].reading)), g});
    std::sort(order.begin(), order.end());
    put(uint32_t(groups.size()), 4);
    const size_t table = out.size();
    out.resize(table + groups.size() * 8);
    for (size_t z = 0; z < order.size(); z++) {
        const Group& g = groups[order[z].second];
        auto& ks = keep[order[z].second];
        for (int k = 0; k < 4; k++) { out[table + z * 8 + size_t(k)] = uint8_t(order[z].first >> (8 * k)); out[table + z * 8 + 4 + size_t(k)] = uint8_t(out.size() >> (8 * k)); }
        put_text(g.reading);
        put(uint32_t(g.surfaces.size()), 1);
        for (auto& s : g.surfaces) put_text(s);
        std::sort(ks.begin(), ks.end(), [&](size_t a, size_t b) { return g.weights[a].hash < g.weights[b].hash; });
        put(uint32_t(ks.size()), 4);
        for (size_t i : ks) put(g.weights[i].hash, 3);
        for (size_t i : ks) {
            const auto& w = g.weights[i].w;
            const auto q = [&](size_t k) { return k < w.size() ? uint32_t(int(std::clamp(std::round(w[k] / context_words::SCALE), -7.0f, 7.0f)) + 8) : 8u; };
            for (size_t k = 0; k < w.size(); k += 2) put(q(k) | q(k + 1) << 4, 1);
        }
    }
    FILE* f = fopen(argv[1], "wb");
    if (!f || fwrite(out.data(), 1, out.size(), f) != out.size() || fclose(f) != 0) { fprintf(stderr, "write failed\n"); return 1; }
    printf("readings %zu, features %zu / %zu, %zu bytes\n", groups.size(), kept, rank.size(), out.size());
}
