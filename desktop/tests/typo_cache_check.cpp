// 打ち間違いの窓の控え (engine.cpp typo::WinCache、12/06 軽量化) を使っても、変換の結果が変わらないことを確かめる。
// 読みを 1 字ずつ伸ばして (打っている途中と同じ)、控えを使うエンジンと使わないエンジンで変換し、候補と提案を全部比べる。
//   typo_cache_check.exe <dir> <model.bin> <cases.tsv (文脈 TAB 読み)> [件数]
#include <windows.h>

#include <chrono>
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

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 4) { fprintf(stderr, "typo_cache_check <dir> <model.bin> <cases.tsv> [件数]\n"); return 2; }
    const std::wstring dir = std::wstring(argv[1], argv[1] + strlen(argv[1])) + L"\\";
    const std::string model = argv[2];
    const int limit = argc > 4 ? atoi(argv[4]) : 1 << 30;
    size_t ls = 0, ms = 0;
    const void* lex = map_file(dir + L"kkc_lex.bin", ls);
    const void* mdl = map_file(dir + std::wstring(model.begin(), model.end()), ms);
    if (!lex || !mdl) { fprintf(stderr, "開けない\n"); return 1; }
    Converter on, off;
    on.set_latin_mid2(true);
    off.set_latin_mid2(true);
    if (!on.open(lex, ls, mdl, ms, 2) || !off.open(lex, ls, mdl, ms, 2)) { fprintf(stderr, "エンジンを開けない\n"); return 1; }
    off.set_typo_cache(false);
    std::ifstream in(argv[3], std::ios::binary);
    std::string line;
    int cases = 0, convs = 0, diff = 0;
    double t_on = 0, t_off = 0;
    while (cases < limit && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const u16 ctx = from_utf8(line.substr(0, tab)), kana = from_utf8(line.substr(tab + 1));
        cases++;
        for (size_t n = 1; n <= kana.size(); n++) {
            const u16 k = kana.substr(0, n);
            auto a0 = std::chrono::steady_clock::now();
            const Conversion b = off.convert(ctx, k, 30);
            auto a1 = std::chrono::steady_clock::now();
            const Conversion a = on.convert(ctx, k, 30);
            auto a2 = std::chrono::steady_clock::now();
            t_off += std::chrono::duration<double, std::milli>(a1 - a0).count();
            t_on += std::chrono::duration<double, std::milli>(a2 - a1).count();
            convs++;
            if (a.cands != b.cands || a.sugg != b.sugg || a.sugg_kinds != b.sugg_kinds) {
                if (diff < 10)
                    printf("DIFF [%s] 控えあり 1 位 [%s] 控えなし 1 位 [%s]\n", to_utf8(k).c_str(), a.cands.empty() ? "" : to_utf8(a.cands[0]).c_str(),
                           b.cands.empty() ? "" : to_utf8(b.cands[0]).c_str());
                diff++;
            }
        }
    }
    printf("%d 件・%d 回の変換で、違ったのは %d 回\n", cases, convs, diff);
    printf("変換 1 回の平均: 控えなし %.2f ms・控えあり %.2f ms\n", t_off / convs, t_on / convs);
    return diff ? 1 : 0;
}
