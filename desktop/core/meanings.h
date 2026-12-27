// 意味の表示: 変換中に選んでいる候補の意味を引く (desktop/data/kkc_meanings.tsv、tools/make_meanings.py で作る)
// 表は表記のバイト順に並んだ TSV。読み込んで表を組み立てず、置いた場所のまま二分探索で引く (大きいのでメモリに写さない)
#pragma once
#include <cstddef>
#include <string>
#include <vector>

#include "text.h"

namespace shunti {

struct Meaning {
    u16 word;   // 見出し (活用した語は辞書の形。会っ → 会う)
    u16 text;   // 意味 (いくつかあれば改行で区切る)。無ければ空
};

class Meanings {
public:
    // data = kkc_meanings.tsv の中身 (UTF-8)。この物を使うあいだ、呼ぶ側が持っておく
    void attach(const char* data, size_t size) { data_ = data; size_ = size; }
    bool empty() const { return size_ == 0; }
    // 候補 surface (読み reading) の意味。tail_s・tail_r = 付属語の表記と読み (学生です の です)。
    // 同じ表記で読みが違う語 (市場 = しじょう・いちば) は読みで分ける。reading が空なら読みは見ない
    Meaning find(const u16& surface, const u16& reading, const u16& tail_s = {}, const u16& tail_r = {}) const;

private:
    struct Row { std::string readings, text; };
    std::vector<Row> rows(const std::string& word) const;
    bool lookup(const u16& word, const u16& reading, Meaning& out) const;
    bool lookup_stem(const u16& stem, const u16& reading, Meaning& out) const;
    const char* data_ = nullptr;
    size_t size_ = 0;
};

}  // namespace shunti
