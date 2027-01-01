// 日本語入力のオン・オフのキーを、字を受け取らない所 (リモート デスクトップの画面など) でアプリに渡すかの試験。
// できた DLL を読み込み、Windows の TSF (msctf.dll) につないだ試験用の欄で、キーの受け口を直接呼ぶ (キーは送らない)。
//   field_keys_test.exe shunti_ime_x64.dll    環境変数 SHUNTI_IME_DATA_DIR = 試験用の設定のフォルダ (必ず要る)
#include <windows.h>
#include <msctf.h>
#include <olectl.h>
#include <textstor.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>

#include "../windows/globals.h"

using Microsoft::WRL::ComPtr;

static int g_bad = 0;
static void ok(const std::string& name, bool v) {
    printf("%s field keys: %s\n", v ? "ok  " : "FAIL", name.c_str());
    fflush(stdout);
    if (!v) g_bad++;
}

// 決まった字を返すだけの欄
class Store : public ITextStoreACP {
public:
    bool read_only = false;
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
    STDMETHODIMP GetStatus(TS_STATUS* s) override { *s = {read_only ? DWORD(TS_SD_READONLY) : 0, 0}; return S_OK; }
    STDMETHODIMP QueryInsert(LONG a, LONG b, ULONG, LONG* x, LONG* y) override { *x = a; *y = b; return S_OK; }
    STDMETHODIMP GetSelection(ULONG i, ULONG n, TS_SELECTION_ACP* s, ULONG* got) override {
        *got = 0;
        if (n && (i == TS_DEFAULT_SELECTION || i == 0)) { s[0] = {1, 1, {TS_AE_END, FALSE}}; *got = 1; }
        return S_OK;
    }
    STDMETHODIMP SetSelection(ULONG, const TS_SELECTION_ACP*) override { return S_OK; }
    STDMETHODIMP GetText(LONG a, LONG b, WCHAR* p, ULONG np, ULONG* gp, TS_RUNINFO* r, ULONG nr, ULONG* gr, LONG* next) override {
        static const wchar_t DOC[] = L"試験";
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
    STDMETHODIMP RequestSupportedAttrs(DWORD, ULONG, const TS_ATTRID*) override { return S_OK; }
    STDMETHODIMP RequestAttrsAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
    STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
    STDMETHODIMP FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG* n, BOOL* f, LONG* o) override { *n = 0; *f = FALSE; *o = 0; return S_OK; }
    STDMETHODIMP RetrieveRequestedAttrs(ULONG, TS_ATTRVAL*, ULONG* got) override { *got = 0; return S_OK; }
    STDMETHODIMP GetEndACP(LONG* p) override { *p = 2; return S_OK; }
    STDMETHODIMP GetActiveView(TsViewCookie* c) override { *c = 1; return S_OK; }
    STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP GetTextExt(TsViewCookie, LONG, LONG, RECT* r, BOOL* c) override { *r = {10, 10, 30, 30}; *c = FALSE; return S_OK; }
    STDMETHODIMP GetScreenExt(TsViewCookie, RECT* r) override { *r = {0, 0, 500, 500}; return S_OK; }
    STDMETHODIMP GetWnd(TsViewCookie, HWND* h) override { *h = wnd; return S_OK; }

private:
    ComPtr<ITextStoreACPSink> sink_;
};

static ComPtr<ITfThreadMgr> tm;
static TfClientId cid = 0;

static void put(IUnknown* owner, const GUID& g, LONG v) {
    ComPtr<ITfCompartmentMgr> m;
    ComPtr<ITfCompartment> c;
    VARIANT x;
    x.vt = VT_I4;
    x.lVal = v;
    if (FAILED(owner->QueryInterface(IID_PPV_ARGS(&m))) || FAILED(m->GetCompartment(g, &c)) || FAILED(c->SetValue(cid, &x))) ok("set compartment", false);
}
static bool is_open() {
    ComPtr<ITfCompartmentMgr> m;
    ComPtr<ITfCompartment> c;
    VARIANT x;
    VariantInit(&x);
    return SUCCEEDED(tm.As(&m)) && SUCCEEDED(m->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &c)) && c->GetValue(&x) == S_OK && x.vt == VT_I4 && x.lVal != 0;
}
static void set_ctrl(bool down) {   // このスレッドの GetKeyState だけ変える
    BYTE k[256] = {};
    if (down) k[VK_CONTROL] = k[VK_LCONTROL] = 0x80;
    SetKeyboardState(k);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2 || !_wgetenv(L"SHUNTI_IME_DATA_DIR")) { printf("FAIL field keys: usage\n"); return 2; }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HMODULE dll = LoadLibraryW(argv[1]);
    auto get = dll ? reinterpret_cast<HRESULT(WINAPI*)(REFCLSID, REFIID, void**)>(GetProcAddress(dll, "DllGetClassObject")) : nullptr;
    ComPtr<IClassFactory> cf;
    ComPtr<ITfTextInputProcessorEx> tip;
    ComPtr<ITfKeyEventSink> keys;
    ComPtr<ITfThreadMgrEx> tmx;
    if (!get || FAILED(get(shunti::win::CLSID_TextService, IID_PPV_ARGS(&cf))) || FAILED(cf->CreateInstance(nullptr, IID_PPV_ARGS(&tip))) || FAILED(tip.As(&keys)) ||
        FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tm))) || FAILED(tm.As(&tmx)) ||
        FAILED(tmx->ActivateEx(&cid, TF_TMAE_NOACTIVATETIP)) || FAILED(tip->ActivateEx(tm.Get(), cid, 0))) {   // 入れてある IME は動かさない
        printf("FAIL field keys: start\n");
        return 2;
    }

    enum Kind { Text, Disabled, Empty, ReadOnly, None };
    const char* names[] = {"text field", "disabled", "empty context", "read only", "no context"};
    Store stores[4];
    ComPtr<ITfDocumentMgr> docs[4];
    ComPtr<ITfContext> ctx[5];
    for (int i = 0; i < 4; i++) {
        TfEditCookie ec;
        stores[i].read_only = i == ReadOnly;
        if (FAILED(tm->CreateDocumentMgr(&docs[i])) || FAILED(docs[i]->CreateContext(cid, 0, static_cast<ITextStoreACP*>(&stores[i]), &ctx[i], &ec)) || FAILED(docs[i]->Push(ctx[i].Get()))) {
            printf("FAIL field keys: context\n");
            return 2;
        }
    }
    put(ctx[Disabled].Get(), GUID_COMPARTMENT_KEYBOARD_DISABLED, 1);
    put(ctx[Empty].Get(), GUID_COMPARTMENT_EMPTYCONTEXT, 1);

    // {キー, Ctrl, 押す前のオン・オフ, 入力欄で押した後のオン・オフ}
    struct { const char* name; WPARAM vk; bool ctrl, before, after; } cases[] = {
        {"henkan off", VK_CONVERT, false, false, true},
        {"muhenkan on", VK_NONCONVERT, false, true, false},
        {"ctrl+space off", VK_SPACE, true, false, true},
        {"ctrl+space on", VK_SPACE, true, true, false},
    };
    for (int f = Text; f <= None; f++) {
        ITfContext* c = ctx[f].Get();
        for (auto& k : cases) {
            put(tm.Get(), GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, k.before);
            set_ctrl(k.ctrl);
            BOOL test = -1, down = -1, up = -1;
            keys->OnTestKeyDown(c, k.vk, 1, &test);
            keys->OnKeyDown(c, k.vk, 1, &down);
            const bool after = is_open();
            keys->OnKeyUp(c, k.vk, LPARAM(0xC0000001), &up);
            set_ctrl(false);
            const bool eat = f == Text;
            ok(std::string(names[f]) + ", " + k.name, (test == TRUE) == eat && (down == TRUE) == eat && after == (eat ? k.after : k.before));
        }
        for (int before = 0; before < 2; before++) {   // 半角/全角
            put(tm.Get(), GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, before);
            BOOL eaten = -1;
            keys->OnPreservedKey(c, GUID_NULL, &eaten);
            ok(std::string(names[f]) + ", hankaku/zenkaku " + (before ? "on" : "off"), (eaten == TRUE) == (f == Text) && is_open() == (f == Text ? !before : !!before));
        }
        // 字は今までどおり: オンなら入力欄でだけ受け取る
        put(tm.Get(), GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, 1);
        BOOL a = -1;
        keys->OnTestKeyDown(c, 'A', 0x1E0001, &a);
        ok(std::string(names[f]) + ", letter", (a == TRUE) == (f == Text));
    }
    fflush(stdout);
    ExitProcess(g_bad ? 1 : 0);   // エンジンのスレッドを待たない
}
