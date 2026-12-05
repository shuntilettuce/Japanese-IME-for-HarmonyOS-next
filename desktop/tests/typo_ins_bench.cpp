// 1 打の抜けを直すときに入れる字 (engine.cpp typo::g_ins) を替えて、打ち間違いのベンチ・打ち間違いのない読み・速さを比べる (12/06)。
//   typo_ins_bench.exe <dir> <model.bin> <data dir>
//   data dir: b_miss.tsv・b_key.tsv・b_jwtd.tsv・b_clean.tsv (文脈 TAB 読み TAB 正解)、typo_long.tsv (文脈 TAB 読み、1 字ずつ伸ばして速さを測る)
#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "../core/converter.h"
#include "../core/text.h"

using namespace shunti;

static const void* map_file(const std::wstring& p, size_t& size) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER s;
    GetFileSizeEx(f, &s);
    size = size_t(s.QuadPart);
    HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(f);
    if (!m) return nullptr;
    const void* v = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(m);
    return v;
}

struct Case { u16 ctx, kana, gold; };

static std::vector<Case> load(const std::string& path) {
    std::vector<Case> v;
    std::ifstream in(path, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t a = line.find('\t');
        if (a == std::string::npos) continue;
        const size_t b = line.find('\t', a + 1);
        Case c;
        c.ctx = from_utf8(line.substr(0, a));
        c.kana = from_utf8(b == std::string::npos ? line.substr(a + 1) : line.substr(a + 1, b - a - 1));
        if (b != std::string::npos) c.gold = from_utf8(line.substr(b + 1));
        v.push_back(c);
    }
    return v;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 4) { fprintf(stderr, "typo_ins_bench <dir> <model.bin> <data dir>\n"); return 2; }
    const std::wstring dir = std::wstring(argv[1], argv[1] + strlen(argv[1])) + L"\\";
    const std::string model = argv[2], data = std::string(argv[3]) + "/";
    size_t ls = 0, ms = 0;
    const void* lex = map_file(dir + L"kkc_lex.bin", ls);
    const void* mdl = map_file(dir + std::wstring(model.begin(), model.end()), ms);
    if (!lex || !mdl) { fprintf(stderr, "開けない\n"); return 1; }
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex, ls, mdl, ms, 2)) { fprintf(stderr, "エンジンを開けない\n"); return 1; }
    const char* names[] = {"b_miss", "b_key", "b_jwtd", "b_clean"};
    std::vector<std::vector<Case>> sets;
    for (const char* n : names) sets.push_back(load(data + n + ".tsv"));
    const std::vector<Case> longs = load(data + "typo_long.tsv");
    // 比べる字の組 (直前の字の重ねはどれにも入る)。先頭が今の組
    const std::vector<std::pair<const char*, const char*>> ins = {
        {"今 (13 字)", "aiueonxtsrkhy"}, {"母音+n (6 字)", "aiueon"}, {"母音+nxt (8 字)", "aiueonxt"},
        {"上位 5 字 iauxt", "iauxt"}, {"重ねだけ (0 字)", ""}};
    std::vector<std::vector<std::vector<char>>> right(ins.size(), std::vector<std::vector<char>>(sets.size()));
    printf("%-18s", "入れる字");
    for (const char* n : names) printf(" %10s", n);
    printf(" %12s\n", "1 打 (ms)");
    for (size_t k = 0; k < ins.size(); k++) {
        conv.set_typo_ins(ins[k].second);
        printf("%-18s", ins[k].first);
        for (size_t s = 0; s < sets.size(); s++) {
            int ok = 0;
            for (const Case& c : sets[s]) {
                const Conversion r = conv.convert(c.ctx, c.kana, 10);
                const bool hit = !r.cands.empty() && r.cands[0] == c.gold;
                right[k][s].push_back(hit);
                ok += hit;
            }
            printf(" %9.1f%%", 100.0 * ok / sets[s].size());
        }
        double t = 0;
        int nconv = 0;
        for (const Case& c : longs)
            for (size_t n = 1; n <= c.kana.size(); n++) {
                auto a0 = std::chrono::steady_clock::now();
                conv.convert(c.ctx, c.kana.substr(0, n), 30);
                t += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a0).count();
                nconv++;
            }
        printf(" %12.2f\n", t / nconv);
        fflush(stdout);
    }
    // 今の組との対の差: 今だけ正解 / 替えた組だけ正解 (片方だけ当たった数。差の標準誤差は sqrt(b + c) / n)
    printf("\n対の差 (今の組と比べて): 今だけ正解 / こちらだけ正解・差 ± 標準誤差 (ポイント)\n");
    for (size_t k = 1; k < ins.size(); k++) {
        printf("%-18s", ins[k].first);
        for (size_t s = 0; s < sets.size(); s++) {
            int b = 0, c = 0;
            for (size_t i = 0; i < right[0][s].size(); i++) {
                if (right[0][s][i] && !right[k][s][i]) b++;
                if (!right[0][s][i] && right[k][s][i]) c++;
            }
            const double n = double(right[0][s].size());
            printf("  %s %d/%d %+.1f±%.1f", names[s], b, c, 100.0 * (c - b) / n, 100.0 * std::sqrt(double(b + c)) / n);
        }
        printf("\n");
    }
    return 0;
}
