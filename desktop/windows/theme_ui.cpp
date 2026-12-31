#include "theme_ui.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>

#include "../core/text.h"
#include "strings.h"

namespace shunti {
namespace win {

namespace {

COLORREF color_or(const std::string& s, const std::string& fallback) {
    int r = 0, g = 0, b = 0;
    if (theme_parse_color(s, r, g, b)) return RGB(r, g, b);
    if (theme_parse_color(fallback, r, g, b)) return RGB(r, g, b);
    return 0;
}

// ---- DirectWrite (絵文字を含む字をカラーの絵文字で描く)
struct Dw {
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dw = nullptr;
    ID2D1DCRenderTarget* rt = nullptr;
    ID2D1DCRenderTarget* rt_alpha = nullptr;
    bool ok = false;
    Dw() {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d))) return;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dw)))) return;
        D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.f, 96.f);
        ok = SUCCEEDED(d2d->CreateDCRenderTarget(&p, &rt));
        D2D1_RENDER_TARGET_PROPERTIES pa = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (SUCCEEDED(d2d->CreateDCRenderTarget(&pa, &rt_alpha))) rt_alpha->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
};
Dw& dw() {
    static Dw d;
    return d;
}

IDWriteTextLayout* dw_layout(const wchar_t* s, int n, HFONT font, float max_w, float max_h, DWRITE_TEXT_ALIGNMENT align, bool ellipsis) {
    Dw& d = dw();
    if (!d.ok) return nullptr;
    LOGFONTW lf = {};
    GetObjectW(font, sizeof lf, &lf);
    IDWriteTextFormat* fmt = nullptr;
    if (FAILED(d.dw->CreateTextFormat(lf.lfFaceName, nullptr, DWRITE_FONT_WEIGHT(lf.lfWeight ? lf.lfWeight : 400), DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, float(std::abs(lf.lfHeight)), L"ja-jp", &fmt)))
        return nullptr;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (ellipsis) {
        IDWriteInlineObject* sign = nullptr;
        if (SUCCEEDED(d.dw->CreateEllipsisTrimmingSign(fmt, &sign))) {
            DWRITE_TRIMMING t = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&t, sign);
            sign->Release();
        }
    }
    IDWriteTextLayout* lay = nullptr;
    d.dw->CreateTextLayout(s, UINT32(n), fmt, max_w, max_h, &lay);
    fmt->Release();
    return lay;
}

bool dw_draw(ID2D1DCRenderTarget* rt, HDC dc, const wchar_t* s, int n, RECT r, COLORREF c, HFONT font, DWRITE_TEXT_ALIGNMENT a, bool ellipsis) {
    if (!rt) return false;
    POINT o = {};
    GetViewportOrgEx(dc, &o);
    RECT dev = {r.left + o.x, r.top + o.y, r.right + o.x, r.bottom + o.y};
    IDWriteTextLayout* lay = dw_layout(s, n, font, float(dev.right - dev.left), float(dev.bottom - dev.top), a, ellipsis);
    if (!lay) return false;
    HRESULT hr = E_FAIL;
    if (SUCCEEDED(rt->BindDC(dc, &dev))) {
        ID2D1SolidColorBrush* br = nullptr;
        rt->BeginDraw();
        rt->CreateSolidColorBrush(D2D1::ColorF(GetRValue(c) / 255.f, GetGValue(c) / 255.f, GetBValue(c) / 255.f), &br);
        if (br) rt->DrawTextLayout(D2D1::Point2F(0, 0), lay, br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        hr = rt->EndDraw();
        if (br) br->Release();
    }
    lay->Release();
    return SUCCEEDED(hr);
}

DWRITE_TEXT_ALIGNMENT dw_align(int a) {
    return a == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : a == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
}

HFONT make_font(const ThemeStyle& st, const std::wstring& face, int base_px96, int weight) {
    const int scale = std::clamp(st.set.font_scale, 50, 200);
    const int px = std::max(1, MulDiv(MulDiv(base_px96, scale, 100), st.dpi, 96));
    return CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face.c_str());
}

// 見本の窓の角: 実物の DWM の角 (ROUNDSMALL は 4px、ROUND は 8px) に合わせる
int preview_corner(const ThemeStyle& st) {
    const int r = std::clamp(st.set.radius, 0, 32);
    if (r <= 0) return 0;
    return MulDiv(r <= 8 ? 4 : 8, st.dpi, 96);
}

}  // namespace

const wchar_t* theme_default_face() {
    static const wchar_t* face = [] {
        LOGFONTW lf = {};
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(lf.lfFaceName, L"BIZ UDPGothic");
        bool found = false;
        HDC dc = GetDC(nullptr);
        EnumFontFamiliesExW(dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *reinterpret_cast<bool*>(p) = true; return 0; },
                            LPARAM(&found), 0);
        ReleaseDC(nullptr, dc);
        return found ? L"BIZ UDPGothic" : L"Yu Gothic UI";
    }();
    return face;
}

ThemeStyle theme_style(const ThemeSet& set, int dpi, bool dark) {
    ThemeStyle st;
    st.set = set;
    st.dpi = std::max(48, dpi);
    st.dark = dark;
    const ThemeSet& def = default_theme_set(dark);
    st.bg = color_or(set.bg, def.bg);
    st.chip = color_or(set.chip, def.chip);
    st.strip_bg = color_or(set.strip_bg, def.strip_bg);
    st.card = color_or(set.card, def.card);
    st.accent = color_or(set.accent, def.accent);
    st.accent_soft = color_or(set.accent_soft, def.accent_soft);
    st.accent_strong = color_or(set.accent_strong, def.accent_strong);
    st.text = color_or(set.text, def.text);
    st.sub = color_or(set.sub, def.sub);
    st.sel_bg = color_or(set.sel_bg, def.sel_bg);
    st.sel_text = color_or(set.sel_text, def.sel_text);
    st.border = color_or(set.border, def.border);
    st.tip_bg = color_or(set.tip_bg, def.tip_bg);
    st.tip_border = color_or(set.tip_border, def.tip_border);
    st.tip_text = color_or(set.tip_text, def.tip_text);
    const int r = std::clamp(set.radius, 0, 32);
    st.radius = MulDiv(r, st.dpi, 96);
    st.chip_radius = st.radius;
    const int br96 = int(std::lround(r * 10.0 / 8.0));
    st.button_radius = MulDiv(br96, st.dpi, 96);
    st.spacing = MulDiv(std::clamp(set.row_spacing, 0, 24), st.dpi, 96);
    st.alpha = BYTE(std::clamp(set.opacity, 20, 100) * 255 / 100);
    if (!set.font.empty()) {
        const u16 w = from_utf8(set.font);
        st.face.assign(w.begin(), w.end());
    }
    st.tip_face = st.face.empty() ? std::wstring(L"Yu Gothic UI") : st.face;
    if (st.face.empty()) st.face = theme_default_face();
    return st;
}

ThemeStyle resolved_theme_style(const std::string& theme, const ThemeCustom& custom, bool system_dark, int dpi) {
    const bool dark = theme_is_dark(theme, system_dark);
    return theme_style(active_theme_set(theme, custom, system_dark), dpi, dark);
}

HFONT theme_font(const ThemeStyle& st, int base_px96, int weight) {
    return make_font(st, st.face, base_px96, weight);
}

void apply_theme_window(HWND hwnd, const ThemeStyle& st, bool corners) {
    if (!hwnd) return;
    if (corners) {
        const int r = std::clamp(st.set.radius, 0, 32);
        const DWORD pref = r <= 0 ? 1 : r <= 8 ? 3 : 2;   // DWMWCP_DONOTROUND / ROUNDSMALL / ROUND
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof pref);
    }
    // 角は DWM に丸めさせる。窓の領域 (SetWindowRgn) と常に重ねる窓 (WS_EX_LAYERED) は、
    // CS_DROPSHADOW の影が消えずに画面に残る原因になるので、透かすときだけ重ねる窓にする
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool want = st.alpha < 255;
    if (want != bool(ex & WS_EX_LAYERED)) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want ? (ex | WS_EX_LAYERED) : (ex & ~LONG_PTR(WS_EX_LAYERED)));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    if (want) SetLayeredWindowAttributes(hwnd, 0, st.alpha, LWA_ALPHA);
}

void paint_window_panel(HDC dc, const RECT& rc, const ThemeStyle& st, COLORREF bg) {
    HBRUSH b = CreateSolidBrush(bg);
    FillRect(dc, &rc, b);
    DeleteObject(b);
    HBRUSH border = CreateSolidBrush(st.border);
    FrameRect(dc, &rc, border);
    DeleteObject(border);
}

bool theme_has_emoji(const wchar_t* s, int n) {
    for (int i = 0; i < n; i++) {
        const unsigned c = s[i];
        if ((c >= 0xD800 && c <= 0xDBFF) || c == 0xFE0F || c == 0x200D || c == 0x20E3 || (c >= 0x2300 && c <= 0x23FF) ||
            (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2B00 && c <= 0x2BFF))
            return true;
    }
    return false;
}

int theme_text_width(HDC dc, const wchar_t* s, int n) {
    if (theme_has_emoji(s, n)) {
        if (IDWriteTextLayout* lay = dw_layout(s, n, HFONT(GetCurrentObject(dc, OBJ_FONT)), 100000.f, 1000.f, DWRITE_TEXT_ALIGNMENT_LEADING, false)) {
            DWRITE_TEXT_METRICS m = {};
            lay->GetMetrics(&m);
            lay->Release();
            return int(std::ceil(m.widthIncludingTrailingWhitespace));
        }
    }
    SIZE z = {};
    GetTextExtentPoint32W(dc, s, n, &z);
    return z.cx;
}

void theme_draw_text(HDC dc, const wchar_t* s, int n, RECT r, UINT fmt) {
    if (theme_has_emoji(s, n) && dw().ok) {
        DWRITE_TEXT_ALIGNMENT a = (fmt & DT_CENTER) ? DWRITE_TEXT_ALIGNMENT_CENTER : (fmt & DT_RIGHT) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;
        if (dw_draw(dw().rt, dc, s, n, r, GetTextColor(dc), HFONT(GetCurrentObject(dc, OBJ_FONT)), a, (fmt & DT_END_ELLIPSIS) != 0)) return;
    }
    DrawTextW(dc, s, n, &r, fmt);
}

int theme_dw_width(HDC dc, HFONT font, const wchar_t* s, int n) {
    (void)dc;
    if (IDWriteTextLayout* lay = dw_layout(s, n, font, 100000.f, 1000.f, DWRITE_TEXT_ALIGNMENT_LEADING, false)) {
        DWRITE_TEXT_METRICS m = {};
        lay->GetMetrics(&m);
        lay->Release();
        return int(std::ceil(m.widthIncludingTrailingWhitespace));
    }
    return -1;
}

bool theme_dw_draw_alpha(HDC dc, const wchar_t* s, int n, RECT r, COLORREF c, HFONT font, int align, bool ellipsis) {
    if (!dw().ok) return false;
    return dw_draw(dw().rt_alpha, dc, s, n, r, c, font, dw_align(align), ellipsis);
}

void paint_candidate_row(HDC dc, const ThemeRowPaint& p, const ThemeStyle& st, HFONT font, HFONT small_font) {
    const int d = st.dpi;
    if (!p.selected && st.chip != st.bg) {
        HBRUSH cb = CreateSolidBrush(st.chip);
        FillRect(dc, &p.chip, cb);
        DeleteObject(cb);
    }
    if (p.selected) {
        HBRUSH sb = CreateSolidBrush(st.sel_bg);
        HGDIOBJ ob = SelectObject(dc, sb);
        HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
        const int r = st.chip_radius;
        RoundRect(dc, p.chip.left, p.chip.top + 1, p.chip.right, p.chip.bottom - 1, r, r);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(sb);
    }
    HGDIOBJ oldf = SelectObject(dc, font);
    wchar_t num[4] = {};
    const int num_len = swprintf(num, 4, L"%d", p.number);
    RECT nr = p.num;
    SetTextColor(dc, p.selected ? st.accent : st.sub);
    DrawTextW(dc, num, num_len, &nr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    RECT tr = p.text;
    if (p.inferred) {
        const int dd = MulDiv(6, d, 96);
        const int cx = tr.left + MulDiv(4, d, 96);
        const int cy = p.chip.top + (p.chip.bottom - p.chip.top) / 2;
        HBRUSH db = CreateSolidBrush(st.accent);
        HGDIOBJ ob2 = SelectObject(dc, db);
        HGDIOBJ op2 = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, cx, cy - dd / 2, cx + dd, cy + dd / 2);
        SelectObject(dc, ob2);
        SelectObject(dc, op2);
        DeleteObject(db);
        tr.left += MulDiv(11, d, 96);
    }
    if (p.text_ptr && p.text_len > 0) {
        SetTextColor(dc, p.selected ? st.sel_text : st.text);
        theme_draw_text(dc, p.text_ptr, p.text_len, tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    if (small_font && p.note_ptr && p.note_len > 0) {
        SelectObject(dc, small_font);
        SetTextColor(dc, p.selected ? st.sel_text : st.sub);
        RECT nrc = tr;
        DrawTextW(dc, p.note_ptr, p.note_len, &nrc, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
        SelectObject(dc, font);
    }
    SelectObject(dc, oldf);
}

CandidateMetrics theme_candidate_metrics(HDC dc, const ThemeStyle& st, HFONT font, HFONT small_font) {
    CandidateMetrics m;
    const int d = st.dpi;
    HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    m.row_h = tm.tmHeight + st.spacing;
    m.pad = MulDiv(8, d, 96);
    SIZE sz = {};
    GetTextExtentPoint32W(dc, L"9", 1, &sz);
    m.num_w = sz.cx + MulDiv(12, d, 96);
    SelectObject(dc, small_font);
    GetTextMetricsW(dc, &tm);
    m.footer_h = tm.tmHeight + MulDiv(6, d, 96);
    SelectObject(dc, old);
    return m;
}

void paint_candidate_rows(HDC dc, const RECT& rc, const CandidateRowsPaint& p, const ThemeStyle& st, HFONT font, HFONT small_font) {
    const CandidateMetrics m = theme_candidate_metrics(dc, st, font, small_font);
    const int inset = MulDiv(3, st.dpi, 96);
    for (int i = 0; i < p.count && p.rows; i++) {
        const int top = rc.top + m.pad / 2 + i * m.row_h;
        ThemeRowPaint rp;
        rp.chip = {rc.left + inset, top, rc.right - inset, top + m.row_h};
        rp.num = {rc.left + m.pad, top, rc.left + m.pad + m.num_w, top + m.row_h};
        rp.text = {rc.left + m.pad + m.num_w, top, rc.right - m.pad, top + m.row_h};
        rp.text_ptr = p.rows[i].text;
        rp.text_len = p.rows[i].text_len;
        rp.note_ptr = p.rows[i].note;
        rp.note_len = p.rows[i].note_len;
        rp.number = p.first_number + i;
        rp.selected = i == p.selected;
        rp.inferred = p.rows[i].inferred;
        paint_candidate_row(dc, rp, st, font, small_font);
    }
}

void paint_candidate_foot(HDC dc, const RECT& rc, const wchar_t* text, int len, const ThemeStyle& st, HFONT small_font) {
    if (!text || len <= 0) return;
    HGDIOBJ oldf = SelectObject(dc, small_font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, st.sub);
    RECT r = rc;
    DrawTextW(dc, text, len, &r, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    SelectObject(dc, oldf);
}

void paint_notice(HDC dc, const NoticePaint& p, const ThemeStyle& st, HFONT font, HFONT small_font) {
    HGDIOBJ oldf = SelectObject(dc, small_font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, st.accent);
    if (p.title_text) {
        RECT tr = p.title;
        DrawTextW(dc, p.title_text, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(dc, font);
    SetTextColor(dc, st.text);
    if (p.body2 && p.body2_len > 0) {
        RECT r1 = p.body, r2 = p.body;
        r1.bottom = r1.top + (r1.bottom - r1.top) / 2;
        r2.top = r1.bottom;
        if (p.body1) DrawTextW(dc, p.body1, p.body1_len, &r1, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        DrawTextW(dc, p.body2, p.body2_len, &r2, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    } else if (p.body1) {
        RECT br = p.body;
        DrawTextW(dc, p.body1, p.body1_len, &br, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    }
    SelectObject(dc, small_font);
    auto button = [&](const RECT& r, const wchar_t* label, bool primary, bool outline) {
        if (!label) return;
        HBRUSH br = CreateSolidBrush(primary ? st.accent : st.card);
        HPEN pen = CreatePen(PS_SOLID, 1, primary ? st.accent : outline ? st.accent : st.border);
        HGDIOBJ ob = SelectObject(dc, br);
        HGDIOBJ op = SelectObject(dc, pen);
        const int rad = st.button_radius;
        RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(br);
        DeleteObject(pen);
        SetTextColor(dc, primary ? st.sel_text : outline ? st.accent : st.text);
        RECT tr = r;
        DrawTextW(dc, label, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    };
    button(p.cancel_btn, p.cancel_text, false, false);
    button(p.add_btn, p.add_text, true, false);
    button(p.edit_btn, p.edit_text, false, true);
    SelectObject(dc, oldf);
}

void paint_strip_text(HDC dc, const RECT& rc, const StripPaint& p, const ThemeStyle& st, HFONT font) {
    if (!p.text || p.text_len <= 0) return;
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    const bool any = p.mark && std::find(p.mark->begin(), p.mark->end(), true) != p.mark->end();
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    int x = rc.left + MulDiv(5, st.dpi, 96);
    const int y = rc.top + (rc.bottom - rc.top - tm.tmHeight) / 2;
    auto heat_color = [&](size_t i, COLORREF base) {
        const float t = std::min(1.f, (p.heat && i < p.heat->size() ? (*p.heat)[size_t(i)] : 0.f) / 100.f);
        if (t <= 0.02f) return base;
        const int r = int(GetRValue(base) + (20 - GetRValue(base)) * t), g = int(GetGValue(base) + (100 - GetGValue(base)) * t),
                  b = int(GetBValue(base) + (235 - GetBValue(base)) * t);
        return RGB(r, g, b);
    };
    for (int i = 0; i < p.text_len;) {
        const bool m = p.mark && size_t(i) < p.mark->size() && (*p.mark)[size_t(i)];
        int j = i + 1;
        if (!p.heat || p.heat->empty()) while (j < p.text_len && (p.mark && size_t(j) < p.mark->size() && (*p.mark)[size_t(j)]) == m) j++;
        SetTextColor(dc, m ? RGB(220, 40, 40) : (p.fixed && !any) ? RGB(230, 90, 30) : heat_color(size_t(i), st.sub));
        TextOutW(dc, x, y, p.text + i, j - i);
        SIZE sz = {};
        GetTextExtentPoint32W(dc, p.text + i, j - i, &sz);
        x += sz.cx;
        i = j;
    }
    SelectObject(dc, old);
}

void paint_key_strip(HDC dc, const RECT& rc, const StripPaint& p, const ThemeStyle& st, HFONT font) {
    paint_window_panel(dc, rc, st, st.strip_bg);
    paint_strip_text(dc, rc, p, st, font);
}

int mode_tip_arc(const ThemeStyle& st) { return std::clamp(st.set.radius, 0, 32) == 8 ? 10 : st.button_radius; }

void paint_mode_tip_content(HDC dc, const RECT& rc, bool open, const ThemeStyle& st) {
    HBRUSH br = CreateSolidBrush(st.tip_bg);
    HPEN pen = CreatePen(PS_SOLID, 1, st.tip_border);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    const int arc = mode_tip_arc(st);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, arc, arc);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
    paint_mode_tip_text(dc, rc, open, st);
}

void paint_mode_tip_text(HDC dc, const RECT& rc, bool open, const ThemeStyle& st) {
    HFONT f = make_font(st, st.tip_face, 20, FW_SEMIBOLD);
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, st.tip_text);
    RECT tr = rc;
    DrawTextW(dc, open ? L"あ" : L"A", -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, of);
    DeleteObject(f);
}

void paint_theme_preview(HDC dc, const RECT& rc, const ThemeSet& set, bool dark, int dpi) {
    {
        HBRUSH back = CreateSolidBrush(RGB(0xE9, 0xEA, 0xEC));
        FillRect(dc, &rc, back);
        DeleteObject(back);
    }
    const int rw = rc.right - rc.left, rh = rc.bottom - rc.top;
    if (rw < 40 || rh < 40) return;
    const double fs = std::clamp(set.font_scale, 50, 200) / 100.0;
    const double baseW = 420.0 * dpi / 96.0, baseH = 370.0 * std::max(1.0, fs) * dpi / 96.0;
    const double sc = std::min({1.0, rw / baseW, rh / baseH});
    const int edpi = std::max(48, int(std::lround(dpi * sc)));
    const ThemeStyle st = theme_style(set, edpi, dark);
    auto D = [&](int v) { return MulDiv(v, edpi, 96); };

    HFONT f16 = theme_font(st, 16, FW_NORMAL);
    HFONT f12 = theme_font(st, 12, FW_NORMAL);
    HGDIOBJ oldf = SelectObject(dc, f16);
    TEXTMETRICW tm16 = {};
    GetTextMetricsW(dc, &tm16);
    SelectObject(dc, f12);
    TEXTMETRICW tm12 = {};
    GetTextMetricsW(dc, &tm12);

    const CandidateMetrics cm = theme_candidate_metrics(dc, st, f16, f12);
    const int pad = cm.pad;
    const int n_gap = D(8);
    const int footer_h = cm.footer_h;
    const int cand_w = D(372);
    constexpr int CAND_ROWS = 5;
    const int cand_h = pad / 2 + cm.row_h * CAND_ROWS + footer_h;
    const int strip_h = tm12.tmHeight + D(2);
    const int strip_w = theme_text_width(dc, L"きょうは", 4) + D(10);
    const int tip_sz = D(34);
    const int top_h = std::max(strip_h, tip_sz);
    const int n_title_h = tm12.tmHeight, n_body_h = tm16.tmHeight;
    const int n_btn_h = tm12.tmHeight + D(10);
    wchar_t body[256] = L"";
    swprintf_s(body, 256, T(316), T(352), T(353));
    std::wstring body1 = body, body2;
    int body_lines = 1;
    SelectObject(dc, f16);
    if (theme_text_width(dc, body1.c_str(), int(body1.size())) > cand_w - pad * 2 && body1.size() > 1) {
        const int max_w = cand_w - pad * 2;
        size_t split = 1;
        for (size_t n = 1; n < body1.size(); n++) {
            if (theme_text_width(dc, body1.c_str(), int(n)) > max_w) break;
            split = n;
        }
        if (split >= body1.size()) split = body1.size() - 1;
        body2 = body1.substr(split);
        body1 = body1.substr(0, split);
        body_lines = 2;
    }
    SelectObject(dc, f12);
    const wchar_t* labels[3] = {T(317), T(318), T(319)};
    int btn_w[3] = {0, 0, 0};
    int btn_total = 0;
    for (int i = 0; i < 3; i++) {
        btn_w[i] = theme_text_width(dc, labels[i], int(wcslen(labels[i]))) + D(24);
        btn_total += btn_w[i] + (i ? n_gap : 0);
    }
    const int notice_h = pad + n_title_h + n_gap + n_body_h * body_lines + n_gap + n_btn_h + pad;
    const int gap = D(14);
    const int total_h = top_h + gap + cand_h + gap + notice_h;
    const int x0 = rc.left + (rw - D(420)) / 2;
    const int y0 = rc.top + (rh - total_h) / 2;

    // 読みの帯とモードの表示 (実物と同じ描き方)
    RECT strip_rc = {x0 + D(24), y0 + (top_h - strip_h) / 2, x0 + D(24) + strip_w, y0 + (top_h - strip_h) / 2 + strip_h};
    const wchar_t* strip_text = T(351);
    StripPaint sp;
    sp.text = strip_text;
    sp.text_len = int(wcslen(strip_text));
    paint_key_strip(dc, strip_rc, sp, st, f12);
    RECT tip_rc = {x0 + D(420) - D(24) - tip_sz, y0, x0 + D(420) - D(24), y0 + tip_sz};
    paint_mode_tip_content(dc, tip_rc, true, st);

    // 候補の窓 (5 つ、1 つ目を選んだ)。実物の候補の窓と同じ描き方 (paint_candidate_rows / paint_candidate_foot)
    RECT cand_rc = {x0 + D(24), y0 + top_h + gap, x0 + D(24) + cand_w, y0 + top_h + gap + cand_h};
    {
        const int saved = SaveDC(dc);
        const int rad = preview_corner(st);
        if (rad > 0) {
            if (HRGN clip = CreateRoundRectRgn(cand_rc.left, cand_rc.top, cand_rc.right, cand_rc.bottom, 2 * rad, 2 * rad)) {
                SelectClipRgn(dc, clip);
                DeleteObject(clip);
            }
        }
        paint_window_panel(dc, cand_rc, st, st.bg);
        const wchar_t* row_texts[CAND_ROWS] = {T(349), T(350), T(351), T(352), L":-)"};
        const wchar_t* row_notes[CAND_ROWS] = {L"", L"", L"", L"", T(3)};  // 注釈は顔文字の候補に付ける
        CandidateRowsPaint::Row rows_p[CAND_ROWS];
        for (int i = 0; i < CAND_ROWS; i++) {
            rows_p[i].text = row_texts[i];
            rows_p[i].text_len = int(wcslen(row_texts[i]));
            rows_p[i].note = row_notes[i];
            rows_p[i].note_len = int(wcslen(row_notes[i]));
        }
        CandidateRowsPaint cp;
        cp.rows = rows_p;
        cp.count = CAND_ROWS;
        cp.first_number = 1;
        cp.selected = 0;
        paint_candidate_rows(dc, cand_rc, cp, st, f16, f12);
        RECT fr = {cand_rc.left + pad, cand_rc.bottom - footer_h, cand_rc.right - pad, cand_rc.bottom - D(3)};
        const std::wstring foot = L"1 / " + std::to_wstring(CAND_ROWS);
        paint_candidate_foot(dc, fr, foot.c_str(), int(foot.size()), st, f12);
        RestoreDC(dc, saved);
    }

    // 新語追加の知らせ (実物と同じ描き方)
    RECT notice_rc = {x0 + D(24), cand_rc.bottom + gap, x0 + D(24) + cand_w, cand_rc.bottom + gap + notice_h};
    {
        const int saved = SaveDC(dc);
        const int rad = preview_corner(st);
        if (rad > 0) {
            if (HRGN clip = CreateRoundRectRgn(notice_rc.left, notice_rc.top, notice_rc.right, notice_rc.bottom, 2 * rad, 2 * rad)) {
                SelectClipRgn(dc, clip);
                DeleteObject(clip);
            }
        }
        paint_window_panel(dc, notice_rc, st, st.bg);
        NoticePaint np;
        np.title_text = T(315);
        np.cancel_text = T(317);
        np.add_text = T(318);
        np.edit_text = T(319);
        np.body1 = body1.c_str();
        np.body1_len = int(body1.size());
        if (!body2.empty()) {
            np.body2 = body2.c_str();
            np.body2_len = int(body2.size());
        }
        int y = notice_rc.top + pad;
        np.title = {notice_rc.left + pad, y, notice_rc.right - pad, y + n_title_h};
        y += n_title_h + n_gap;
        np.body = {notice_rc.left + pad, y, notice_rc.right - pad, y + n_body_h * body_lines};
        y += n_body_h * body_lines + n_gap;
        int bx = std::max(notice_rc.left + pad, notice_rc.right - pad - btn_total);
        np.cancel_btn = {bx, y, bx + btn_w[0], y + n_btn_h};
        bx += btn_w[0] + n_gap;
        np.add_btn = {bx, y, bx + btn_w[1], y + n_btn_h};
        bx += btn_w[1] + n_gap;
        np.edit_btn = {bx, y, bx + btn_w[2], y + n_btn_h};
        paint_notice(dc, np, st, f16, f12);
        RestoreDC(dc, saved);
    }

    SelectObject(dc, oldf);
    DeleteObject(f16);
    DeleteObject(f12);
}

}  // namespace win
}  // namespace shunti
