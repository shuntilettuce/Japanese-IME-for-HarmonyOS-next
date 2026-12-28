// 縦書きの入力欄での候補の窓の位置 (windows/vertical_pos.h・cand_window.cpp) の試験。
// 縦書きかどうかの判定は、Windows の TSF (msctf.dll) に試験用の欄をつないで本当に問い合わせる
#include <windows.h>
#include <msctf.h>
#include <olectl.h>
#include <textstor.h>
#include <wrl/client.h>

#include <cstdio>
#include <functional>
#include <vector>

#include "../windows/cand_window.h"
#include "../windows/globals.h"
#include "../windows/vertical_pos.h"

using Microsoft::WRL::ComPtr;
using namespace shunti;
using namespace shunti::win;

// globals.cpp の代わり (変換エンジンを持ち込まない)
namespace shunti {
namespace win {
HINSTANCE g_inst = nullptr;
bool apps_dark() { return false; }
SettingsFile& user_settings() { static SettingsFile f(L"vertical_test_no_settings.json"); return f; }
}  // namespace win
}  // namespace shunti

static int g_bad = 0, g_all = 0;
static void ok(const char* name, bool v) {
    g_all++;
    if (!v) { g_bad++; printf("FAIL %s\n", name); fflush(stdout); }
}
static bool overlap(const RECT& a, const RECT& b) { RECT r; return IntersectRect(&r, &a, &b) != FALSE; }
static bool inside(const RECT& a, const RECT& w) { return a.left >= w.left && a.top >= w.top && a.right <= w.right && a.bottom <= w.bottom; }
static RECT at(POINT p, int w, int h) { return {p.x, p.y, p.x + w, p.y + h}; }

// 縦書きの問い合わせに決まった答えを返すだけの欄
class Store : public ITextStoreACP {
public:
    enum class Answer { None, No, Yes, One };   // None = 答えない、One = VARIANT_TRUE (-1) でなく 1 (Chromium)
    Answer answer = Answer::None;
    HWND wnd = nullptr;

    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        *p = IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, IID_ITextStoreACP) ? static_cast<ITextStoreACP*>(this) : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }   // main の中に置くので数えない
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP AdviseSink(REFIID, IUnknown* u, DWORD) override { return u->QueryInterface(IID_PPV_ARGS(&sink_)); }
    STDMETHODIMP UnadviseSink(IUnknown*) override { sink_.Reset(); return S_OK; }
    STDMETHODIMP RequestLock(DWORD f, HRESULT* hr) override {
        if (!sink_) return E_UNEXPECTED;
        *hr = sink_->OnLockGranted(f & ~DWORD(TS_LF_SYNC));
        return S_OK;
    }
    STDMETHODIMP GetStatus(TS_STATUS* s) override { *s = {0, 0}; return S_OK; }
    STDMETHODIMP QueryInsert(LONG a, LONG b, ULONG, LONG* x, LONG* y) override { *x = a; *y = b; return S_OK; }
    STDMETHODIMP GetSelection(ULONG i, ULONG n, TS_SELECTION_ACP* s, ULONG* got) override {
        *got = 0;
        if (n && (i == TS_DEFAULT_SELECTION || i == 0)) { s[0] = {1, 1, {TS_AE_END, FALSE}}; *got = 1; }
        return S_OK;
    }
    STDMETHODIMP SetSelection(ULONG, const TS_SELECTION_ACP*) override { return S_OK; }
    STDMETHODIMP GetText(LONG a, LONG b, WCHAR* p, ULONG np, ULONG* gp, TS_RUNINFO* r, ULONG nr, ULONG* gr, LONG* next) override {
        static const wchar_t DOC[] = L"縦書";
        if (b < 0 || b > 2) b = 2;
        *gp = 0;
        while (a < b && *gp < np) p[(*gp)++] = DOC[a++];
        *gr = 0;
        if (nr && *gp) { r[0] = {*gp, TS_RT_PLAIN}; *gr = 1; }
        *next = a;
        return S_OK;
    }
    STDMETHODIMP SetText(DWORD, LONG, LONG, const WCHAR*, ULONG, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
    STDMETHODIMP GetFormattedText(LONG, LONG, IDataObject**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEmbedded(LONG, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
    STDMETHODIMP QueryInsertEmbedded(const GUID*, const FORMATETC*, BOOL* b) override { *b = FALSE; return S_OK; }
    STDMETHODIMP InsertEmbedded(DWORD, LONG, LONG, IDataObject*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
    STDMETHODIMP InsertTextAtSelection(DWORD, const WCHAR*, ULONG, LONG*, LONG*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
    STDMETHODIMP InsertEmbeddedAtSelection(DWORD, IDataObject*, LONG*, LONG*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
    STDMETHODIMP RequestSupportedAttrs(DWORD, ULONG n, const TS_ATTRID* a) override { attrs_.assign(a, a + n); return S_OK; }
    STDMETHODIMP RequestAttrsAtPosition(LONG, ULONG n, const TS_ATTRID* a, DWORD) override { attrs_.assign(a, a + n); return S_OK; }
    STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
    STDMETHODIMP FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG* n, BOOL* f, LONG* o) override { *n = 0; *f = FALSE; *o = 0; return S_OK; }
    STDMETHODIMP RetrieveRequestedAttrs(ULONG n, TS_ATTRVAL* v, ULONG* got) override {
        // tsattrs.h の TSATTRID_Text_VerticalWriting
        static const GUID VERTICAL = {0x6bba8195, 0x046f, 0x4ea9, {0xb3, 0x11, 0x97, 0xfd, 0x66, 0xc4, 0x27, 0x4b}};
        *got = 0;
        for (auto& g : attrs_) {
            if (*got >= n) break;
            if (!IsEqualGUID(g, VERTICAL) || answer == Answer::None) continue;
            v[*got].idAttr = g;
            v[*got].dwOverlapId = 0;
            v[*got].varValue.vt = VT_BOOL;
            v[*got].varValue.boolVal = answer == Answer::Yes ? VARIANT_TRUE : answer == Answer::One ? VARIANT_BOOL(1) : VARIANT_FALSE;
            (*got)++;
        }
        return S_OK;
    }
    STDMETHODIMP GetEndACP(LONG* p) override { *p = 2; return S_OK; }
    STDMETHODIMP GetActiveView(TsViewCookie* c) override { *c = 1; return S_OK; }
    STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP GetTextExt(TsViewCookie, LONG, LONG, RECT* r, BOOL* c) override { *r = {10, 10, 30, 30}; *c = FALSE; return S_OK; }
    STDMETHODIMP GetScreenExt(TsViewCookie, RECT* r) override { *r = {0, 0, 500, 500}; return S_OK; }
    STDMETHODIMP GetWnd(TsViewCookie, HWND* h) override { *h = wnd; return S_OK; }

private:
    ComPtr<ITextStoreACPSink> sink_;
    std::vector<TS_ATTRID> attrs_;
};

class Edit : public ITfEditSession {
public:
    explicit Edit(std::function<void(TfEditCookie)> f) : f_(std::move(f)) {}
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        *p = IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, IID_ITfEditSession) ? static_cast<ITfEditSession*>(this) : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override { f_(ec); return S_OK; }

private:
    std::function<void(TfEditCookie)> f_;
};

static void test_place() {
    const RECT wa = {0, 0, 1000, 800}, none = {};
    const RECT ch = {500, 100, 520, 120};   // 縦書きの行の 1 字
    const RECT line = {500, 100, 520, 400};
    RECT r = at(place_beside(ch, 200, 150, wa, none, 4), 200, 150);
    ok("left of the line", r.right == 496 && r.top == 100);
    ok("does not cover the rest of the line", !overlap(r, line));

    r = at(place_beside({500, 100, 520, 800}, 200, 150, wa, none, 4), 200, 150);
    ok("same place for the whole line", r.right == 496 && r.top == 100);

    r = at(place_beside({60, 100, 80, 120}, 200, 150, wa, none, 4), 200, 150);
    ok("right when the left has no room", r.left == 84 && r.top == 100);

    r = at(place_beside({500, 760, 520, 780}, 200, 150, wa, none, 4), 200, 150);
    ok("moves up at the bottom of the screen", r.right == 496 && r.bottom == 800);

    const RECT strip = at(place_beside(ch, 120, 18, wa, none, 4), 120, 18);
    r = at(place_beside(ch, 200, 150, wa, strip, 4), 200, 150);
    ok("below the strip", r.right == 496 && r.top == strip.bottom + 4);

    const RECT low = {500, 700, 520, 720};
    const RECT low_strip = at(place_beside(low, 120, 18, wa, none, 4), 120, 18);
    r = at(place_beside(low, 200, 150, wa, low_strip, 4), 200, 150);
    ok("clear of the strip near the bottom", !overlap(r, low_strip) && !overlap(r, low) && inside(r, wa));

    // 左のモニタ (座標が負)
    const RECT wa2 = {-1000, -200, 0, 600};
    r = at(place_beside({-500, -100, -480, -80}, 200, 150, wa2, none, 4), 200, 150);
    ok("monitor on the left", r.right == -504 && r.top == -100);

    // 窓が大きすぎてどちらにも入らなくても、画面の中に置く
    r = at(place_beside({480, 100, 500, 120}, 700, 150, wa, none, 4), 700, 150);
    ok("stays on the screen", inside(r, wa));

    // 次の列へ折り返した入力
    RECT w = widen_to_columns({500, 600, 520, 620}, {470, 100, 520, 780});
    ok("avoids the wrapped column", w.left == 470 && w.right == 520 && w.top == 600 && w.bottom == 620);
    w = widen_to_columns(ch, {0, 700, 10, 710});
    ok("ignores a far rect", w.left == ch.left && w.right == ch.right);
    w = widen_to_columns(ch, none);
    ok("ignores an empty rect", w.left == ch.left && w.right == ch.right);
}

static void test_windows() {
    HWND owner = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_inst, nullptr);
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT wa = mi.rcWork;
    const LONG cx = (wa.left + wa.right) / 2;
    const RECT ch = {cx, wa.top + 60, cx + 24, wa.top + 84}, line = {cx, ch.top, cx + 24, wa.bottom};
    CandWindow cand;
    KeyStrip strip;
    const std::vector<u16> cands = {u"記事の構成を", u"記事の校正を", u"記事の公正を", u"生地の構成を"};

    cand.vertical = strip.vertical = true;
    strip.show(u"kijinokouseiwo", false, {}, ch, owner);
    cand.avoid = strip.shown_rect();
    cand.show(cands, 0, ch, owner);
    RECT c = cand.shown_rect(), s = strip.shown_rect();
    ok("windows are shown", c.right > c.left && s.right > s.left);
    ok("candidates clear of the vertical line", !overlap(c, line));
    ok("strip clear of the vertical line", !overlap(s, line));
    ok("candidates clear of the strip", !overlap(c, s));
    ok("both on the screen", inside(c, wa) && inside(s, wa));

    // 横書きは今までどおり、候補が字の下、帯が字の上
    cand.vertical = strip.vertical = false;
    strip.show(u"kijinokouseiwo", false, {}, ch, owner);
    cand.avoid = strip.shown_rect();
    cand.show(cands, 0, ch, owner);
    c = cand.shown_rect();
    s = strip.shown_rect();
    ok("horizontal: candidates below", c.top >= ch.bottom && c.left < ch.right && c.right > ch.left);
    ok("horizontal: strip above", s.bottom <= ch.top);
    cand.destroy();
    strip.destroy();
    DestroyWindow(owner);
}

static void test_detect() {
    ComPtr<ITfThreadMgr> tm;
    TfClientId cid = 0;
    ok("thread manager", SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tm))) && SUCCEEDED(tm->Activate(&cid)));
    if (!tm) return;
    HWND wnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_inst, nullptr);
    Store store;
    store.wnd = wnd;
    ComPtr<ITfDocumentMgr> dm;
    ComPtr<ITfContext> ctx;
    TfEditCookie own = 0;
    ok("context", SUCCEEDED(tm->CreateDocumentMgr(&dm)) && SUCCEEDED(dm->CreateContext(cid, 0, static_cast<ITextStoreACP*>(&store), &ctx, &own)) &&
                      SUCCEEDED(dm->Push(ctx.Get())));
    if (ctx) {
        const auto ask = [&](Store::Answer a, HWND h) {
            store.answer = a;
            int got = -1;
            Edit e([&](TfEditCookie ec) { got = is_vertical_writing(ec, ctx.Get(), h) ? 1 : 0; });
            HRESULT hr = E_FAIL;
            if (FAILED(ctx->RequestEditSession(cid, &e, TF_ES_SYNC | TF_ES_READ, &hr)) || FAILED(hr)) return -1;
            return got;
        };
        ok("vertical", ask(Store::Answer::Yes, nullptr) == 1);
        ok("vertical (1 as true)", ask(Store::Answer::One, nullptr) == 1);
        ok("horizontal", ask(Store::Answer::No, nullptr) == 0);
        ok("no answer", ask(Store::Answer::None, wnd) == 0);

        // TSF で答えないアプリ: IMM32 の入力中の字のフォント
        if (HIMC himc = ImmGetContext(wnd)) {
            LOGFONTW f = {};
            f.lfHeight = -20;
            f.lfEscapement = f.lfOrientation = 2700;
            wcscpy_s(f.lfFaceName, L"@MS Mincho");
            const BOOL set = ImmSetCompositionFontW(himc, &f);
            ImmReleaseContext(wnd, himc);
            if (set) {
                ok("vertical by the IMM font", ask(Store::Answer::None, wnd) == 1);
                ok("the answer of TSF wins", ask(Store::Answer::No, wnd) == 0);
            } else {
                printf("skip: ImmSetCompositionFont\n");
            }
        } else {
            printf("skip: no HIMC\n");
        }
        dm->Pop(TF_POPF_ALL);
    }
    ctx.Reset();
    dm.Reset();
    tm->Deactivate();
    DestroyWindow(wnd);
}

int main() {
    g_inst = GetModuleHandleW(nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    test_place();
    test_windows();
    test_detect();
    printf("vertical: %d checks, %d failed\n", g_all, g_bad);
    return g_bad ? 1 : 0;
}
