// ほかの配列ソフトの配列定義ファイルを、shunti IME のキー配列の表 (layouts/*.tsv の書き方) に直す (2027-01-01)。
// 読めるもの:
//   - やまぶき・やまぶき R・紅皿 の配列定義ファイル (.yab・.bnz)。[ローマ字シフト無し] などの面、親指シフト・小指シフト・
//     スペースシフト、前置シフト ([ローマ字1プリフィックスシフト] と面の中の半角数字)、文字キーの同時打鍵 (<k>・{k})
//   - DvorakJ の「同時に打鍵する配列」「単打」の配列定義ファイル。[ ] の単打、-shift・-muhenkan・-henkan・-space、
//     相方のキーをスキャンコードで書いた同時打鍵 (-25[ )
//   - Google 日本語入力のローマ字テーブル (タブ区切りの 綴り・出す字・残す字)
//   - shunti IME の表そのもの (#! kind のあるもの) はそのまま
// 英数の面・機能キーの入れ替え・仮想キーコード・修飾キーの出力は読まない (日本語を打つ所だけ)。
// DvorakJ の「順に打鍵する配列」(打った綴りを後の打鍵で書き換える作り) は読めない
#pragma once
#include <string>

namespace shunti {

struct LayoutImport {
    std::string tsv;      // shunti IME の表 (UTF-8)
    std::string format;   // 読んだ形式: "yab"・"dvorakj"・"romaji"・"shunti"
    int rows = 0;         // 表に書いたキーの行の数
};

// text は UTF-8 (BOM はあってよい)。name は表に名前が書いていないときの名前 (ファイル名など)。読めなければ false と err
bool import_layout(const std::string& text, const std::string& name, LayoutImport& out, std::string& err);

}  // namespace shunti
