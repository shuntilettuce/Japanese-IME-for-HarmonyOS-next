// 候補の窓・読みの帯・モードの表示・新語追加の共通の見た目 (色・角の丸み・フォント・不透明度)。
// 実際の窓 (cand_window.cpp・mode_tip.h) と設定の見た目の編集 (settings_app.cpp) が同じ描画を使う。
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "../core/settings.h"

namespace shunti {
namespace win {

struct ThemeStyle {
    ThemeSet set;
    int dpi = 96;
    bool dark = false;
    COLORREF bg = 0, border = 0, text = 0, sub = 0, sel_bg = 0, sel_text = 0, accent = 0,
             accent_soft = 0, accent_strong = 0, chip = 0, strip_bg = 0, card = 0,
             tip_bg = 0, tip_border = 0, tip_text = 0;
    int radius = 0;        // set.radius を px にしたもの (既定 8)
    int chip_radius = 0;   // 候補の行・木の札の角 (旧 MulDiv(8,dpi,96))
    int button_radius = 0; // 新語追加のボタン・提案の札の角 (旧 MulDiv(10,dpi,96))
    int spacing = 0;       // 候補の行の間 (px)
    BYTE alpha = 255;      // 窓の不透明度 (0〜255)
    std::wstring face;     // 候補の窓などのフォントの名前
    std::wstring tip_face; // あ/A の表示のフォントの名前
};

ThemeStyle theme_style(const ThemeSet& set, int dpi, bool dark = false);
ThemeStyle resolved_theme_style(const std::string& theme, const ThemeCustom& custom, bool system_dark, int dpi);
const wchar_t* theme_default_face();
HFONT theme_font(const ThemeStyle& st, int base_px96, int weight);
// 窓をテーマに合わせる: DWM の角の丸み (corners = true のとき) と層の不透明度。
// 不透明なら WS_EX_LAYERED を付けない (影が残る原因になるため)。窓の領域は切らない
void apply_theme_window(HWND hwnd, const ThemeStyle& st, bool corners = true);
// 窓の地と枠を描く (旧来の四角い塗り + 1px 枠。角は DWM に丸めさせる)
void paint_window_panel(HDC dc, const RECT& rc, const ThemeStyle& st, COLORREF bg);

// 字の幅と描画 (絵文字を含む字は DirectWrite でカラーの絵文字に)
bool theme_has_emoji(const wchar_t* s, int n);
int theme_text_width(HDC dc, const wchar_t* s, int n);
void theme_draw_text(HDC dc, const wchar_t* s, int n, RECT r, UINT fmt);
int theme_dw_width(HDC dc, HFONT font, const wchar_t* s, int n);
// align: 0 = 左、1 = 中央、2 = 右。透明度つきの絵 (候補の木) に描く
bool theme_dw_draw_alpha(HDC dc, const wchar_t* s, int n, RECT r, COLORREF c, HFONT font, int align, bool ellipsis);

// 候補 1 行 (選んだ行の地・番号・推し量りの点・候補の字・種類の字)
struct ThemeRowPaint {
    RECT chip;   // 行の四角 (選んだ行は sel_bg の丸い地)
    RECT num;    // 番号の欄
    RECT text;   // 候補の字の欄 (推し量りの点の分はこの中で左をずらす)
    const wchar_t* text_ptr = nullptr;
    int text_len = 0;
    const wchar_t* note_ptr = nullptr;
    int note_len = 0;
    int number = 1;
    bool selected = false;
    bool inferred = false;
};
void paint_candidate_row(HDC dc, const ThemeRowPaint& p, const ThemeStyle& st, HFONT font, HFONT small_font);

// 候補の一覧の寸法 (余白・番号の幅・行の高さ・下の行の高さ)。候補の窓と見本で同じ式を使う
struct CandidateMetrics {
    int pad = 0;
    int num_w = 0;
    int row_h = 0;
    int footer_h = 0;
};
CandidateMetrics theme_candidate_metrics(HDC dc, const ThemeStyle& st, HFONT font, HFONT small_font);

// 候補の一覧の行 (番号は first_number から。selected は rows の中の添字、-1 = 選んでいない)
struct CandidateRowsPaint {
    struct Row {
        const wchar_t* text = nullptr;
        int text_len = 0;
        const wchar_t* note = nullptr;
        int note_len = 0;
        bool inferred = false;
    };
    const Row* rows = nullptr;
    int count = 0;
    int first_number = 1;
    int selected = -1;
};
// 候補の行を rc の上から並べて描く (地は paint_window_panel で先に描く。実物の候補の窓と見本が同じ関数を使う)
void paint_candidate_rows(HDC dc, const RECT& rc, const CandidateRowsPaint& p, const ThemeStyle& st, HFONT font, HFONT small_font);
// 候補の窓の下の行の右の字 (「1 / 33」など)
void paint_candidate_foot(HDC dc, const RECT& rc, const wchar_t* text, int len, const ThemeStyle& st, HFONT small_font);

// 新語追加の知らせ (題・本文・キャンセル/追加/編集のカプセル)
struct NoticePaint {
    RECT title = {};
    RECT body = {};
    RECT cancel_btn = {};
    RECT add_btn = {};
    RECT edit_btn = {};
    const wchar_t* title_text = nullptr;
    const wchar_t* body1 = nullptr;
    int body1_len = 0;
    const wchar_t* body2 = nullptr;
    int body2_len = 0;
    const wchar_t* cancel_text = nullptr;
    const wchar_t* add_text = nullptr;
    const wchar_t* edit_text = nullptr;
};
void paint_notice(HDC dc, const NoticePaint& p, const ThemeStyle& st, HFONT font, HFONT small_font);

// 打った綴りの帯の字 (地と枠は paint_window_panel で先に描く)
struct StripPaint {
    const wchar_t* text = nullptr;
    int text_len = 0;
    bool fixed = false;
    const std::vector<bool>* mark = nullptr;
    const std::vector<float>* heat = nullptr;
};
void paint_strip_text(HDC dc, const RECT& rc, const StripPaint& p, const ThemeStyle& st, HFONT font);
void paint_key_strip(HDC dc, const RECT& rc, const StripPaint& p, const ThemeStyle& st, HFONT font);

// モードの表示 (あ/A)。地と枠も描く
int mode_tip_arc(const ThemeStyle& st);   // 角の円の直径
void paint_mode_tip_text(HDC dc, const RECT& rc, bool open, const ThemeStyle& st);
void paint_mode_tip_content(HDC dc, const RECT& rc, bool open, const ThemeStyle& st);   // 見本用 (地と縁も描く)

// 設定の「見た目の編集」の見本: 候補 5 つ (1 つ選んだ)・読みの帯・新語追加・モードの表示
void paint_theme_preview(HDC dc, const RECT& rc, const ThemeSet& set, bool dark, int dpi);

}  // namespace win
}  // namespace shunti
