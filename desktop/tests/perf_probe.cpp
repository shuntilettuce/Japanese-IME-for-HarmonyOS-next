// 初期ロードと変換の速さ・メモリを、PC 版の IME と同じ開き方 (ファイルをメモリに写す・索引を使う) で測る (12/06 ユーザー「初期ロードが遅い」
// 「この期に軽量化とかメモリ削減とか測るか」)。1 回の起動で 1 つのモデルを測る (冷えた状態を測るため、比べるときはプロセスを分ける)
//   perf_probe.exe <dir> <model.bin> [lex.bin] [idx]   dir = 辞書とモデルのあるフォルダ。idx = 索引のファイル (無ければ none)
#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "../core/converter.h"
#include "engine.h"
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

static void mem(const char* when) {
    PROCESS_MEMORY_COUNTERS_EX c{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c);
    printf("MEM  %-14s 作業セット %6.1f MB  専用 %6.1f MB\n", when, c.WorkingSetSize / 1048576.0, c.PrivateUsage / 1048576.0);
}

static double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "perf_probe <dir> <model.bin> [lex.bin] [idx|none]\n"); return 2; }
    const std::wstring dir = std::wstring(argv[1], argv[1] + strlen(argv[1])) + L"\\";
    const std::string model = argv[2], lexn = argc > 3 ? argv[3] : "kkc_lex.bin", idxp = argc > 4 ? argv[4] : "none";
    mem("起動");
    auto t0 = std::chrono::steady_clock::now();
    size_t ls = 0, ms = 0, is = 0;
    const void* lex = map_file(dir + std::wstring(lexn.begin(), lexn.end()), ls);
    const void* mdl = map_file(dir + std::wstring(model.begin(), model.end()), ms);
    const void* idx = idxp == "none" ? nullptr : map_file(std::wstring(idxp.begin(), idxp.end()), is);
    if (!lex || !mdl) { fprintf(stderr, "開けない\n"); return 1; }
    if (getenv("PREFETCH")) {
        WIN32_MEMORY_RANGE_ENTRY r[2] = {{const_cast<void*>(mdl), ms}, {const_cast<void*>(lex), ls}};
        PrefetchVirtualMemory(GetCurrentProcess(), 2, r, 0);
    }
    Converter conv;
    conv.set_latin_mid2(true);
    if (!conv.open(lex, ls, mdl, ms, 2, idx, is)) { fprintf(stderr, "エンジンを開けない\n"); return 1; }
    if (getenv("NOTYPO")) conv.set_typo(false, 0);   // 打ち間違いのエッジを作らない場合と比べる
    printf("TIME 開く %.1f ms (索引 %s, 使った %d)  辞書 %.1f MB  モデル %.1f MB\n", ms_since(t0), idx ? "あり" : "なし", conv.index_used(), ls / 1048576.0, ms / 1048576.0);
    mem("開いた後");
    {
        auto t1 = std::chrono::steady_clock::now();
        FILE* f = _wfopen((dir + L"kkc_variants.tsv").c_str(), L"rb");
        if (f) {
            std::string s;
            char b[65536];
            size_t n;
            while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
            fclose(f);
            conv.set_variants(s);
        }
        printf("TIME 表記ゆれの表 %.1f ms\n", ms_since(t1));
    }
    mem("表を入れた後");
    // 打っている途中の読み (1 字ずつ伸ばす)。リアルタイム変換と同じ
    const u16 sent = u"きょうはとてもいいてんきなのでこうえんまでさんぽにいってみようとおもいます";
    double t5[5];
    for (int run = 0; run < 2; run++) {
        double tot = 0, mx = 0, sum5[5] = {0, 0, 0, 0, 0};
        for (size_t n = 1; n <= sent.size(); n++) {
            auto t1 = std::chrono::steady_clock::now();
            conv.convert(u16(), sent.substr(0, n), 30);
            const double d = ms_since(t1);
            conv.last_times(t5);
            for (int i = 0; i < 5; i++) sum5[i] += t5[i];
            if (run == 0 && (n <= 3 || n == 10 || n == 20 || n == sent.size()))
                printf("TIME %2zu 字 %.1f ms  内訳 ラティス %.1f・ドラフト %.1f・エンコーダ %.1f・スコア %.1f・上位 %.1f\n", n, d, t5[0], t5[1], t5[2], t5[3], t5[4]);
            tot += d;
            if (d > mx) mx = d;
        }
        printf("TIME %s: 1 字ずつ %zu 回 平均 %.1f ms 最大 %.1f ms  合計の内訳 ラティス %.0f・ドラフト %.0f・エンコーダ %.0f・スコア %.0f・上位 %.0f (計 %.0f)\n",
               run == 0 ? "1 巡目" : "2 巡目", sent.size(), tot / sent.size(), mx, sum5[0], sum5[1], sum5[2], sum5[3], sum5[4], tot);
    }
    {
        double ty[6];
        kkc_typo_times(ty);
        printf("TYPO 内訳の合計 候補づくり %.0f・かなへ直す %.0f・1 語 %.0f・2 語 %.0f・残り %.0f ms\n", ty[0], ty[1], ty[2], ty[3], ty[5]);
    }
    mem("変換した後");
    return 0;
}
