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

COLORREF to_colorref(const std::string& s, COLORREF fallback) {
    int r = 0, g = 0, b = 0;
    if (!theme_parse_color(s, r, g, b)) return fallback;
    return RGB(r, g, b);
}

void fill_round_rect(HDC dc, const RECT& rc, int radius, COLORREF fill) {
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    const int r = std::max(0, std::min(radius, std::min(w, h) / 2));
    HBRUSH br = CreateSolidBrush(fill);
    if (r <= 0) {
        FillRect(dc, &rc, br);
        DeleteObject(br);
        return;
    }
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 2 * r, 2 * r);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(br);
}

void stroke_round_rect(HDC dc, const RECT& rc, int radius, COLORREF border, int width = 1) {
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    const int r = std::max(0, std::min(radius, std::min(w, h) / 2));
    RECT ir = {rc.left, rc.top, rc.right - 1, rc.bottom - 1};
    HPEN pen = CreatePen(PS_SOLID, width, border);
    HGDIOBJ op = SelectObject(dc, pen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    const int irr = std::max(0, r - 1);
    RoundRect(dc, ir.left, ir.top, ir.right, ir.bottom, 2 * irr, 2 * irr);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(pen);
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
    st.bg = to_colorref(set.bg, RGB(0xE3, 0xE4, 0xE6));
    st.chip = to_colorref(set.chip, RGB(0xED, 0xEE, 0xF0));
    st.strip_bg = to_colorref(set.strip_bg, RGB(0xDA, 0xDB, 0xDD));
    st.card = to_colorref(set.card, RGB(0xF4, 0xF2, 0xF0));
    st.accent = to_colorref(set.accent, RGB(0x2F, 0x6F, 0xED));
    st.accent_soft = to_colorref(set.accent_soft, RGB(0xDC, 0xE7, 0xFD));
    st.accent_strong = to_colorref(set.accent_strong, RGB(0x1E, 0x54, 0xC7));
    st.text = to_colorref(set.text, RGB(0x1C, 0x1C, 0x1E));
    st.sub = to_colorref(set.sub, RGB(0x7A, 0x7F, 0x87));
    st.sel_bg = to_colorref(set.sel_bg, RGB(0x2F, 0x6F, 0xED));
    st.sel_text = to_colorref(set.sel_text, RGB(255, 255, 255));
    st.border = to_colorref(set.border, RGB(0xD7, 0xD8, 0xDB));
    st.radius = MulDiv(std::clamp(set.radius, 0, 32), st.dpi, 96);
    const int cr = set.radius <= 0 ? 0 : std::max(1, int(std::lround(set.radius * 8.0 / 14.0)));
    st.chip_radius = MulDiv(cr, st.dpi, 96);
    st.spacing = MulDiv(std::clamp(set.row_spacing, 0, 24), st.dpi, 96);
    st.alpha = BYTE(std::clamp(set.opacity, 20, 100) * 255 / 100);
    if (!set.font.empty()) {
        const u16 w = from_utf8(set.font);
        st.face.assign(w.begin(), w.end());
    }
    if (st.face.empty()) {
        const wchar_t* def = theme_default_face();
        if (set.font.empty() || st.face.empty()) st.face = def;
    }
    return st;
}

ThemeStyle resolved_theme_style(const std::string& theme, const ThemeCustom& custom, bool system_dark, int dpi) {
    const bool dark = theme_is_dark(theme, system_dark);
    return theme_style(active_theme_set(theme, custom, system_dark), dpi, dark);
}

HFONT theme_font(const ThemeStyle& st, int base_px96, int weight) {
    const int scale = std::clamp(st.set.font_scale, 50, 200);
    const int px = std::max(1, MulDiv(MulDiv(base_px96, scale, 100), st.dpi, 96));
    return CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, st.face.c_str());
}

void apply_theme_window(HWND hwnd, const ThemeStyle& st) {
    if (!hwnd) return;
    const DWORD pref = st.radius >= std::max(4, MulDiv(4, st.dpi, 96)) ? 2 : 1;   // DWMWCP_ROUND / DWMWCP_DONOTROUND
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof pref);
    RECT wr = {};
    GetWindowRect(hwnd, &wr);
    const int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (w > 0 && h > 0) {
        if (st.radius > 0) {
            const int r = std::min(st.radius, std::min(w, h) / 2);
            HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, 2 * r, 2 * r);
            SetWindowRgn(hwnd, rgn, TRUE);
        } else {
            SetWindowRgn(hwnd, nullptr, TRUE);
        }
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (!(ex & WS_EX_LAYERED)) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    SetLayeredWindowAttributes(hwnd, 0, st.alpha, LWA_ALPHA);
}

void paint_rounded_panel(HDC dc, const RECT& rc, const ThemeStyle& st, COLORREF bg) {
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    fill_round_rect(dc, rc, st.radius, bg);
    stroke_round_rect(dc, rc, st.radius, st.border);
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
    fill_round_rect(dc, p.chip, st.chip_radius, p.selected ? st.sel_bg : st.chip);
    HGDIOBJ oldf = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    const int d = st.dpi;
    const std::wstring num = std::to_wstring(p.number);
    SetTextColor(dc, p.selected ? st.sel_text : st.sub);
    RECT nr = p.num;
    DrawTextW(dc, num.c_str(), int(num.size()), &nr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    RECT tr = p.text;
    if (p.inferred) {
        const int dd = MulDiv(6, d, 96);
        const int cx = tr.left + MulDiv(4, d, 96);
        const int cy = (tr.top + tr.bottom) / 2;
        HBRUSH db = CreateSolidBrush(p.selected ? st.sel_text : st.accent);
        HGDIOBJ ob = SelectObject(dc, db);
        HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, cx, cy - dd / 2, cx + dd, cy + dd / 2);
        SelectObject(dc, op);
        SelectObject(dc, ob);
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
    }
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
    auto button = [&](const RECT& r, const wchar_t* label, COLORREF fill, COLORREF border, COLORREF ink) {
        if (!label) return;
        const int rad = (r.bottom - r.top) / 2;
        fill_round_rect(dc, r, rad, fill);
        if (border != fill) stroke_round_rect(dc, r, rad, border);
        SetTextColor(dc, ink);
        RECT tr = r;
        DrawTextW(dc, label, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    };
    button(p.cancel_btn, p.cancel_text, st.card, st.border, st.text);
    button(p.add_btn, p.add_text, st.accent, st.accent, st.sel_text);
    button(p.edit_btn, p.edit_text, st.card, st.accent, st.accent);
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
        if (!p.heat) while (j < p.text_len && (p.mark && size_t(j) < p.mark->size() && (*p.mark)[size_t(j)]) == m) j++;
        SetTextColor(dc, m ? RGB(220, 40, 40) : (p.fixed && !any) ? RGB(230, 90, 30) : heat_color(size_t(i), st.sub));
        TextOutW(dc, x, y, p.text + i, j - i);
        SIZE sz = {};
        GetTextExtentPoint32W(dc, p.text + i, j - i, &sz);
        x += sz.cx;
        i = j;
    }
    SelectObject(dc, old);
}

void paint_key_strip(HDC dc, const RECT& rc, const StripPaint& p, const ThemeStyle& st) {
    paint_rounded_panel(dc, rc, st, st.strip_bg);
    HFONT f = theme_font(st, 12, FW_NORMAL);
    paint_strip_text(dc, rc, p, st, f);
    DeleteObject(f);
}

void paint_mode_tip_content(HDC dc, const RECT& rc, bool open, const ThemeStyle& st) {
    paint_rounded_panel(dc, rc, st, st.bg);
    HFONT f = theme_font(st, 20, FW_SEMIBOLD);
    HGDIOBJ old = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, st.text);
    RECT tr = rc;
    DrawTextW(dc, open ? L"あ" : L"A", -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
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
    const double baseW = 420.0 * dpi / 96.0, baseH = 320.0 * std::max(1.0, fs) * dpi / 96.0;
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

    const int pad = D(8);
    const int n_gap = D(8);
    const int row_h = tm16.tmHeight + st.spacing;
    SIZE nine = {};
    GetTextExtentPoint32W(dc, L"9", 1, &nine);
    const int num_w = nine.cx + D(12);
    const int footer_h = tm12.tmHeight + D(6);
    const int cand_w = D(372);
    const int cand_h = pad / 2 + row_h * 3 + footer_h;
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

    // 読みの帯とモードの表示
    RECT strip_rc = {x0 + D(24), y0 + (top_h - strip_h) / 2, x0 + D(24) + strip_w, y0 + (top_h - strip_h) / 2 + strip_h};
    paint_rounded_panel(dc, strip_rc, st, st.strip_bg);
    const wchar_t* strip_text = T(351);
    StripPaint sp;
    sp.text = strip_text;
    sp.text_len = int(wcslen(strip_text));
    sp.fixed = false;
    paint_strip_text(dc, strip_rc, sp, st, f12);
    RECT tip_rc = {x0 + D(420) - D(24) - tip_sz, y0, x0 + D(420) - D(24), y0 + tip_sz};
    paint_mode_tip_content(dc, tip_rc, true, st);

    // 候補の窓 (3 つ、2 つ目を選んだ)
    RECT cand_rc = {x0 + D(24), y0 + top_h + gap, x0 + D(24) + cand_w, y0 + top_h + gap + cand_h};
    paint_rounded_panel(dc, cand_rc, st, st.bg);
    const wchar_t* row_texts[3] = {T(349), T(350), T(351)};
    const wchar_t* row_notes[3] = {T(32), L"", L""};
    const int row_note_lens[3] = {int(wcslen(row_notes[0])), 0, 0};
    SelectObject(dc, f16);
    for (int i = 0; i < 3; i++) {
        const int top = cand_rc.top + pad / 2 + i * row_h;
        ThemeRowPaint rp;
        rp.chip = {cand_rc.left + D(3), top + 1, cand_rc.right - D(3), top + row_h - 1};
        rp.num = {cand_rc.left + pad, top, cand_rc.left + pad + num_w, top + row_h};
        rp.text = {cand_rc.left + pad + num_w, top, cand_rc.right - pad, top + row_h};
        rp.text_ptr = row_texts[i];
        rp.text_len = int(wcslen(row_texts[i]));
        rp.note_ptr = row_notes[i];
        rp.note_len = row_note_lens[i];
        rp.number = i + 1;
        rp.selected = i == 1;
        rp.inferred = i == 2;
        paint_candidate_row(dc, rp, st, f16, f12);
        SelectObject(dc, f16);
    }
    SelectObject(dc, f12);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, st.sub);
    RECT fr = {cand_rc.left + pad, cand_rc.bottom - footer_h, cand_rc.right - pad, cand_rc.bottom};
    DrawTextW(dc, L"2 / 3", -1, &fr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);

    // 新語追加の知らせ
    RECT notice_rc = {x0 + D(24), cand_rc.bottom + gap, x0 + D(24) + cand_w, cand_rc.bottom + gap + notice_h};
    paint_rounded_panel(dc, notice_rc, st, st.bg);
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

    SelectObject(dc, oldf);
    DeleteObject(f16);
    DeleteObject(f12);
}

}  // namespace win
}  // namespace shunti
