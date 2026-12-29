// 同じ読みの語を前後の文字列から選び直す表 (entry/src/main/cpp/context_words.h・desktop/data/kkc_context.bin) の試験
//   context_words_test.exe <kkc_lex.bin> <kkc_model.bin> <kkc_context.bin>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../core/converter.h"
#include "../core/text.h"
#include "context_words.h"
#include "engine.h"

using namespace shunti;

static int g_bad = 0;
static void ok(const char* name, bool v) {
    printf("%s %s\n", v ? "ok  " : "FAIL", name);
    if (!v) g_bad++;
}
static std::string slurp(const char* p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string lex = slurp(argv[1]), model = slurp(argv[2]), table = slurp(argv[3]);

    // 壊れた表・途中で切れた表を読んでも落ちない
    context_words::Table t;
    context_words::Table::Group g;
    ok("empty data", !t.open(nullptr, 0) && !t.open("KCW1", 4) && !t.open("abcdefgh", 8) && t.empty() && !t.find(U"こうせい", g));
    ok("too many readings", !t.open("KCW1\xFF\xFF\xFF\x7F", 8));
    ok("the table", t.open(table.data(), table.size()) && t.find(U"こうせい", g) && g.surfaces.size() >= 2 && g.m > 0);
    ok("unknown reading", !t.find(U"ぬぬぬぬぬ", g));
    bool safe = true;
    for (size_t n = 8; n < table.size(); n += table.size() / 97) {
        const std::vector<char> cut(table.begin(), table.begin() + long(n));
        context_words::Table c;
        if (!c.open(cut.data(), cut.size())) continue;
        for (const char32_t* r : {U"こうせい", U"きょうかい", U"はっこう", U"きかい"}) {
            if (!c.find(r, g)) continue;
            std::vector<uint32_t> fs;
            std::vector<float> s;
            context_words::features(U"原稿を書き上げて", U"を頼む", fs);
            context_words::Table::score(g, fs, s);
            safe = safe && s.size() == g.surfaces.size();
        }
    }
    ok("cut data", safe);

    Converter conv;
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 2)) { printf("FAIL open\n"); return 1; }
    conv.set_suggest(true);
    struct Case { const char16_t *ctx, *reading, *want; bool changes; };   // changes = 表が無いと別の語になる
    const Case cases[] = {
#include "context_words_cases.inc"
    };
    const auto top = [&](const Case& c) { const auto v = conv.convert(c.ctx, c.reading, 10).cands; return v.empty() ? u16() : v[0]; };
    std::vector<u16> before;
    for (auto& c : cases) before.push_back(top(c));
    ok("set", kkc_set_context_words(table.data(), table.size()) == 1);
    for (size_t i = 0; i < before.size(); i++) {
        const u16 now = top(cases[i]);
        const bool v = now == cases[i].want && (before[i] != cases[i].want) == cases[i].changes;
        printf("%s %s -> %s\n", v ? "ok  " : "FAIL", to_utf8(before[i]).c_str(), to_utf8(now).c_str());
        if (!v) g_bad++;
    }
    printf(g_bad ? "context words: %d FAILED\n" : "context words: passed\n", g_bad);
    return g_bad ? 1 : 0;
}
