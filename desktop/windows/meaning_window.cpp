#include "meaning_window.h"

#include <algorithm>

#include "globals.h"
#include "theme_ui.h"

namespace shunti {
namespace win {

namespace {
constexpr wchar_t CLASS_NAME[] = L"ShuntiImeMeaning";
constexpr int TEXT_W = 280;      // 意味の字の幅 (96dpi)
constexpr int MAX_LINES = 14;    // これより長い意味は終わりを省く
constexpr UINT BODY_FMT = DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL | DT_END_ELLIPSIS;
}  // namespace

MeaningWindow::~MeaningWindow() { destroy(); }

void MeaningWindow::destroy() {
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    for (HFONT* f : {&head_, &body_}) {
        if (*f) DeleteObject(*f);
        *f = nullptr;
    }
    dpi_ = 0;
}

void MeaningWindow::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

LRESULT CALLBACK MeaningWindow::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<MeaningWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_ERASEBKGND: return 1;
        case WM_NCDESTROY:   // 持ち主の窓と一緒に消えた
            if (self && self->hwnd_ == h) self->hwnd_ = nullptr;
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (self) self->paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

void MeaningWindow::show(const u16& word, const u16& text, const RECT& beside, const RECT& anchor, HWND owner, const std::string& theme,
                         const ThemeCustom& custom) {
    if (text.empty() || beside.right <= beside.left) { hide(); return; }
    if (hwnd_ && owner_ != owner) DestroyWindow(hwnd_), hwnd_ = nullptr;
    if (!hwnd_) {
        static bool reg = false;
        if (!reg) {
            WNDCLASSEXW wc = {sizeof wc};
            wc.style = CS_IME | CS_DROPSHADOW;
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = g_inst;
            wc.lpszClassName = CLASS_NAME;
            reg = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }
        owner_ = owner;
        hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, CLASS_NAME, L"", WS_POPUP, 0, 0, 1, 1, owner, nullptr,
                                g_inst, nullptr);
        if (!hwnd_) return;
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&MeaningWindow::proc));
    }
    theme_ = theme;
    custom_ = custom;
    UINT dpi = owner ? GetDpiForWindow(owner) : 96;
    if (!dpi) dpi = 96;
    const ThemeStyle st = resolved_theme_style(theme_, custom_, apps_dark(), int(dpi));
    if (dpi != dpi_ || !body_ || st.face != face_ || st.set.font_scale != font_scale_) {
        for (HFONT f : {head_, body_}) if (f) DeleteObject(f);
        head_ = theme_font(st, 14, FW_SEMIBOLD);
        body_ = theme_font(st, 13, FW_NORMAL);
        dpi_ = dpi;
        face_ = st.face;
        font_scale_ = st.set.font_scale;
    }
    word_.assign(word.begin(), word.end());
    text_.assign(text.begin(), text.end());

    // 大きさ: 意味の字の幅は決めておき、短ければ縮める
    auto d = [&](int v) { return MulDiv(v, int(dpi_), 96); };
    pad_ = d(10);
    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, head_);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    SIZE hs = {};
    GetTextExtentPoint32W(dc, word_.c_str(), int(word_.size()), &hs);
    head_h_ = tm.tmHeight + d(4);
    SelectObject(dc, body_);
    GetTextMetricsW(dc, &tm);
    RECT r = {0, 0, MulDiv(d(TEXT_W), std::max(font_scale_, 100), 100), 0};
    DrawTextW(dc, text_.c_str(), int(text_.size()), &r, (BODY_FMT & ~DT_END_ELLIPSIS) | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);
    w_ = std::max(int(r.right), int(hs.cx)) + pad_ * 2;
    h_ = head_h_ + std::min(int(r.bottom), int(tm.tmHeight) * MAX_LINES) + pad_ * 2 - d(4);

    // 場所: 候補の窓の右、入らなければ左、それも入らなければ下・上。どこにも入らなければ出さない
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromRect(&beside, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    const int gap = d(4);
    auto place = [&](int x, int y) {
        x = std::clamp(x, int(wa.left), std::max(int(wa.left), int(wa.right) - w_));
        y = std::clamp(y, int(wa.top), std::max(int(wa.top), int(wa.bottom) - h_));
        const RECT me = {x, y, x + w_, y + h_};
        RECT o;
        if (IntersectRect(&o, &me, &beside) || IntersectRect(&o, &me, &anchor)) return false;
        const ThemeStyle s = resolved_theme_style(theme_, custom_, apps_dark(), int(dpi_));
        apply_theme_window(hwnd_, s, true);
        SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w_, h_, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    };
    if (place(beside.right + gap, beside.top) || place(beside.left - gap - w_, beside.top) || place(beside.left, beside.bottom + gap) ||
        place(beside.left, beside.top - gap - h_)) return;
    hide();
}

void MeaningWindow::paint(HDC dc) {
    const ThemeStyle st = resolved_theme_style(theme_, custom_, apps_dark(), dpi_ ? int(dpi_) : 96);
    const RECT rc = {0, 0, w_, h_};
    HDC mdc = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w_, h_);
    HGDIOBJ ob = SelectObject(mdc, bmp);
    paint_window_panel(mdc, rc, st, st.bg);
    SetBkMode(mdc, TRANSPARENT);
    HGDIOBJ of = SelectObject(mdc, head_);
    SetTextColor(mdc, st.text);
    RECT hr = {pad_, pad_ - MulDiv(2, int(dpi_), 96), w_ - pad_, pad_ + head_h_};
    DrawTextW(mdc, word_.c_str(), int(word_.size()), &hr, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(mdc, body_);
    RECT br = {pad_, pad_ + head_h_ - MulDiv(2, int(dpi_), 96), w_ - pad_, h_ - pad_ + MulDiv(2, int(dpi_), 96)};
    DrawTextW(mdc, text_.c_str(), int(text_.size()), &br, BODY_FMT);
    SelectObject(mdc, of);
    BitBlt(dc, 0, 0, w_, h_, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, ob);
    DeleteObject(bmp);
    DeleteDC(mdc);
}

}  // namespace win
}  // namespace shunti
