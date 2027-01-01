#include "text_service.h"
#include "mode_tip.h"

#include <oleacc.h>
#pragma comment(lib, "oleacc.lib")
#include <imm.h>
#pragma comment(lib, "imm32.lib")

#include <inputscope.h>
#include <chrono>
#include <shellapi.h>
#include <wrl/client.h>

#include "display_attr.h"
#include "globals.h"
#include "input_log.h"
#include "kana_field.h"
#include "langbar.h"
#include "shortcut_key.h"
#include "strings.h"
#include "vertical_pos.h"
#include "voice_target.h"

#ifdef SHUNTI_INPUT_LOG
// 試験用 (デバッグ版だけ): 設定のフォルダに layout_trace.on があるときだけ、配列が受け取ったキーと時刻を layout_trace.txt に書く
static void layout_trace(const char* op, const std::string& k, uint64_t t) {
    static int on = -1;
    if (on < 0) { std::error_code ec; on = std::filesystem::exists(shunti::win::user_dir() / L"layout_trace.on", ec) ? 1 : 0; }
    if (!on) return;
    FILE* f = _wfopen((shunti::win::user_dir() / L"layout_trace.txt").c_str(), L"ab");
    if (!f) return;
    fprintf(f, "%llu %s %s\n", (unsigned long long)t, op, k.c_str());
    fclose(f);
}
#else
static void layout_trace(const char*, const std::string&, uint64_t) {}
#endif

// 配列の同時押しの判定に使う時刻 (ms)。GetTickCount64 は約 16ms 刻みで重なりを測るには粗いので、性能カウンタで
static uint64_t layout_now_ms() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return uint64_t(c.QuadPart * 1000 / freq.QuadPart);
}


using Microsoft::WRL::ComPtr;

namespace shunti {
namespace win {

namespace {
constexpr LONG CTX_CHARS = CTX_LIMIT;   // 変換の文脈に読むカーソルの左の字数 (詳細設定の字数の上限。使う字数は Composer が切る)
constexpr ULONGLONG CARRY_MS = 500;
constexpr UINT FOCUS_WAIT_MS = 100;   // 打ちかけで入力欄がなくなったとき、同じ欄に戻るのを待つ時間 (focus_wait)

const wchar_t* W(const u16& s) { return reinterpret_cast<const wchar_t*>(s.c_str()); }

std::wstring format_notice(const View& v) {
    if (v.notice.empty()) return {};
    if (v.notice_surface.empty() || v.notice_reading.empty()) return std::wstring(v.notice.begin(), v.notice.end());
    std::wstring f = T(316);
    if (f.empty() || f[0] == L'#') return std::wstring(v.notice.begin(), v.notice.end());
    const std::wstring surface(v.notice_surface.begin(), v.notice_surface.end());
    const std::wstring reading(v.notice_reading.begin(), v.notice_reading.end());
    size_t p = f.find(L"%s");
    if (p == std::wstring::npos) return f;
    f.replace(p, 2, surface);
    p = f.find(L"%s", p + surface.size());
    if (p != std::wstring::npos) f.replace(p, 2, reading);
    return f;
}

struct WordEditState {
    HWND hwnd = nullptr, reading = nullptr, word = nullptr;
    bool accepted = false;
    std::wstring reading_text, word_text;
};

std::wstring window_text(HWND h) {
    const int n = GetWindowTextLengthW(h);
    std::wstring s(size_t(n) + 1, L'\0');
    s.resize(size_t(GetWindowTextW(h, s.data(), n + 1)));
    return s;
}

LRESULT CALLBACK word_edit_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* st = reinterpret_cast<WordEditState*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
            SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(cs->lpCreateParams));
            return 0;
        }
        case WM_COMMAND:
            if (st && LOWORD(w) == IDOK) {
                st->reading_text = window_text(st->reading);
                st->word_text = window_text(st->word);
                if (st->reading_text.empty() || st->word_text.empty()) {
                    MessageBeep(MB_ICONWARNING);
                    return 0;
                }
                st->accepted = true;
                DestroyWindow(h);
                return 0;
            }
            if (st && LOWORD(w) == IDCANCEL) {
                st->accepted = false;
                DestroyWindow(h);
                return 0;
            }
            break;
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, m, w, l);
}

bool show_word_edit_dialog(const u16& reading, const u16& surface, u16& out_reading, u16& out_surface) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {sizeof wc};
        wc.lpfnWndProc = word_edit_proc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"ShuntiImeNewWordEdit";
        RegisterClassExW(&wc);
        reg = true;
    }
    HWND owner = GetForegroundWindow();
    UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    if (!dpi) dpi = 96;
    auto S = [dpi](int v) { return MulDiv(v, int(dpi), 96); };
    RECT r = {0, 0, S(380), S(160)};
    AdjustWindowRectExForDpi(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, dpi);
    WordEditState st;
    st.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, L"ShuntiImeNewWordEdit", T(315),
                              WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                              owner, nullptr, g_inst, &st);
    if (!st.hwnd) return false;
    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
        HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), st.hwnd,
                                 reinterpret_cast<HMENU>(INT_PTR(id)), g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, WPARAM(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return c;
    };
    make(L"STATIC", T(118), 0, 16, 18, 60, 22, 0);
    st.reading = make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 80, 16, 280, 24, 101);
    make(L"STATIC", T(119), 0, 16, 54, 60, 22, 0);
    st.word = make(L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 80, 52, 280, 24, 102);
    make(L"BUTTON", T(273), BS_DEFPUSHBUTTON | WS_TABSTOP, 190, 100, 80, 28, IDOK);
    make(L"BUTTON", T(317), BS_PUSHBUTTON | WS_TABSTOP, 280, 100, 80, 28, IDCANCEL);
    const std::wstring rd(reading.begin(), reading.end()), sf(surface.begin(), surface.end());
    SetWindowTextW(st.reading, rd.c_str());
    SetWindowTextW(st.word, sf.c_str());
    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(st.hwnd, SW_SHOW);
    SetForegroundWindow(st.hwnd);
    SetFocus(st.reading);
    SendMessageW(st.reading, EM_SETSEL, 0, -1);
    MSG msg;
    while (IsWindow(st.hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(st.hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (!st.accepted) return false;
    out_reading = u16(st.reading_text.begin(), st.reading_text.end());
    out_surface = u16(st.word_text.begin(), st.word_text.end());
    return true;
}

// 関数を 1 つ持つだけの編集の枠 (TSF では入力欄の文字を触るのはこの中だけ)
class EditSession : public ITfEditSession {
public:
    EditSession(IUnknown* owner, std::function<void(TfEditCookie)> f) : owner_(owner), f_(std::move(f)) { dll_add_ref(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) *ppv = static_cast<ITfEditSession*>(this);
        if (!*ppv) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ULONG(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG n = InterlockedDecrement(&refs_);
        if (!n) delete this;
        return ULONG(n);
    }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        f_(ec);
        return S_OK;
    }

private:
    ~EditSession() { dll_release(); }
    LONG refs_ = 1;
    ComPtr<IUnknown> owner_;   // 後から走る編集のあいだ TextService を解放させない
    std::function<void(TfEditCookie)> f_;
};

// 日本語入力のオン・オフを切り替えるキー (半角/全角・漢字・Alt+`)
struct Preserved { const GUID guid; UINT vk; UINT mods; };
// {5A9F1B06-7C3E-4E0B-9E8D-2B6A1F4C7D11} など。この IME の中だけで使う印
const Preserved PRESERVED[] = {
    {{0x5a9f1b06, 0x7c3e, 0x4e0b, {0x9e, 0x8d, 0x2b, 0x6a, 0x1f, 0x4c, 0x7d, 0x11}}, VK_KANJI, TF_MOD_IGNORE_ALL_MODIFIER},
    {{0x5a9f1b07, 0x7c3e, 0x4e0b, {0x9e, 0x8d, 0x2b, 0x6a, 0x1f, 0x4c, 0x7d, 0x11}}, VK_OEM_AUTO, TF_MOD_IGNORE_ALL_MODIFIER},
    {{0x5a9f1b08, 0x7c3e, 0x4e0b, {0x9e, 0x8d, 0x2b, 0x6a, 0x1f, 0x4c, 0x7d, 0x11}}, VK_OEM_ENLW, TF_MOD_IGNORE_ALL_MODIFIER},
    {{0x5a9f1b09, 0x7c3e, 0x4e0b, {0x9e, 0x8d, 0x2b, 0x6a, 0x1f, 0x4c, 0x7d, 0x11}}, VK_OEM_3, TF_MOD_ALT},
};

// 起動する exe に渡す引数を "" で囲む (CommandLineToArgvW が元の字に戻す形)
std::wstring quote_arg(const std::wstring& s) {
    std::wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : s) {
        if (c == L'\\') { bs++; continue; }
        o.append(c == L'"' ? bs * 2 + 1 : bs, L'\\');
        bs = 0;
        o += c;
    }
    o.append(bs * 2, L'\\');
    return o + L"\"";
}

// ショートカットキーの「入力中だけ効く」機能 -> 押したときと同じ KeyEvent (composer に渡す)。知らない id は false
bool shortcut_compose_event(const std::string& id, KeyEvent& ev) {
    ev = KeyEvent();
    struct { const char* id; Key key; bool shift; bool ctrl; } funcs[] = {
        {"confirm", Key::Enter, false, false},
        {"cancel", Key::Escape, false, false},
        {"convert", Key::Space, false, false},
        {"prev_cand", Key::Up, false, false},
        {"hiragana", Key::F6, false, false},
        {"katakana", Key::F7, false, false},
        {"halfkana", Key::F8, false, false},
        {"zen_alpha", Key::F9, false, false},
        {"han_alpha", Key::F10, false, false},
        {"seg_shrink", Key::Left, true, false},
        {"seg_grow", Key::Right, true, false},
        {"seg_commit", Key::CommitSeg, false, false},
        {"seg_prev", Key::Left, false, false},
        {"seg_next", Key::Right, false, false},
        {"cand_delete", Key::Delete, false, true},
        {"backspace", Key::Backspace, false, false},
        {"delete_char", Key::Delete, false, false},
        {"seg_first", Key::Home, false, false},
        {"seg_last", Key::End, false, false},
        {"page_next", Key::PageDown, false, false},
        {"page_prev", Key::PageUp, false, false},
        {"sugg_next", Key::Tab, false, false},
        {"sugg_prev", Key::Tab, true, false},
        {"sugg_commit", Key::Enter, true, false},
        {"kana_cycle", Key::Muhenkan, false, false},
        {"next_cand_down", Key::Down, false, false},
    };
    for (auto& f : funcs) {
        if (id == f.id) { ev.key = f.key; ev.shift = f.shift; ev.ctrl = f.ctrl; return true; }
    }
    return false;
}
}  // namespace

TextService::TextService() { dll_add_ref(); }
TextService::~TextService() { pos_stop(); dll_release(); }

// ---------------------------------------------------------------- IUnknown

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor) || IsEqualIID(riid, IID_ITfTextInputProcessorEx))
        *ppv = static_cast<ITfTextInputProcessorEx*>(this);
    else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink))
        *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    else if (IsEqualIID(riid, IID_ITfKeyEventSink))
        *ppv = static_cast<ITfKeyEventSink*>(this);
    else if (IsEqualIID(riid, IID_ITfCompositionSink))
        *ppv = static_cast<ITfCompositionSink*>(this);
    else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider))
        *ppv = static_cast<ITfDisplayAttributeProvider*>(this);
    else if (IsEqualIID(riid, IID_ITfCompartmentEventSink))
        *ppv = static_cast<ITfCompartmentEventSink*>(this);
    if (!*ppv) return E_NOINTERFACE;
    AddRef();
    return S_OK;
}
STDMETHODIMP_(ULONG) TextService::AddRef() { return ULONG(InterlockedIncrement(&refs_)); }
STDMETHODIMP_(ULONG) TextService::Release() {
    LONG n = InterlockedDecrement(&refs_);
    if (!n) delete this;
    return ULONG(n);
}

// ---------------------------------------------------------------- 始まりと終わり

// このスレッドの窓に「shunti IME が働いている」印を付ける・外す。
// shunti_clip は前面の窓のこの印を見て、ほかの IME で使っているときはクリップボードを書き換えない
static BOOL CALLBACK mark_window(HWND w, LPARAM on) {
    if (on) SetPropW(w, L"shunti_ime_on", reinterpret_cast<HANDLE>(1));
    else RemovePropW(w, L"shunti_ime_on");
    return TRUE;
}
static void mark_thread(bool on) { EnumThreadWindows(GetCurrentThreadId(), mark_window, on ? 1 : 0); }

STDMETHODIMP TextService::Activate(ITfThreadMgr* tm, TfClientId cid) { return ActivateEx(tm, cid, 0); }

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* tm, TfClientId cid, DWORD) {
    tm_ = tm;
    tm_->AddRef();
    mark_thread(true);
    cid_ = cid;

    // 辞書・モデル・学習の読み込み (Core) と Composer は、最初にキーを打ったときに作る (ensure_composer)。
    // IME はアプリが起動して入力の仕組みに加わるたびに読み込まれるので、ここで作ると入力しないアプリまで起動が遅くなった (ブログの報告 2026-10-18)
    cand_.on_click = [this](int i) { on_candidate_clicked(i); };
    cand_.on_sugg_click = [this](int i) { on_suggestion_clicked(i); };
    cand_.on_notice_cancel = [this] { notice_action(0); };
    cand_.on_notice_add = [this] { notice_action(1); };
    cand_.on_notice_edit = [this] { notice_action(2); };
    cand_.on_notice_timeout = [this] { notice_action(0); };

    ComPtr<ITfSource> src;
    if (SUCCEEDED(tm_->QueryInterface(IID_PPV_ARGS(&src))))
        src->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this), &tm_sink_cookie_);
    init_key_sink();
    init_preserved_keys();

    ComPtr<ITfCategoryMgr> cat;
    HRESULT cat_hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&cat));
    if (FAILED(cat_hr)) {   // COM を初期化していないアプリ。msctf.lib は SDK に無いので DLL から取る
        using CreateCat = HRESULT(WINAPI*)(ITfCategoryMgr**);
        HMODULE msctf = GetModuleHandleW(L"msctf.dll");
        if (auto create = msctf ? reinterpret_cast<CreateCat>(GetProcAddress(msctf, "TF_CreateCategoryMgr")) : nullptr) cat_hr = create(&cat);
    }
    if (SUCCEEDED(cat_hr)) {
        cat->RegisterGUID(GUID_AttrInput, &atom_input_);
        cat->RegisterGUID(GUID_AttrConverted, &atom_converted_);
        cat->RegisterGUID(GUID_AttrFocused, &atom_focused_);
        cat->RegisterGUID(GUID_AttrCorrected, &atom_corrected_);
    }

    advise_compartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, open_cookie_);
    advise_compartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conv_cookie_);

    langbar_ = new LangBarButton(this);
    ComPtr<ITfLangBarItemMgr> lbm;
    if (SUCCEEDED(tm_->QueryInterface(IID_PPV_ARGS(&lbm)))) lbm->AddItem(langbar_);
    create_voice_inbox();
    preload_voice();

    // このソフトで前に使ったときの状態 (終了時・切り替え時に覚える)。初めてのソフトは設定 (初めて使うソフト: オン/オフ)
    Settings st;   // Core はまだ作らない (起動を軽く) ので、設定は直接読む
    load_settings(user_dir() / L"settings.json", st);
    set_open(app_open_state(st.app_default_open));
    // クリップボードの履歴の記録と書き換え (常駐していなければ 1 回だけ起動)。書き換えは clip_rules.json の enabled (無ければオン)
    std::string cr;
    const bool rewrite = !read_file(user_dir() / L"clip_rules.json", cr) || cr.find("\"enabled\": false") == std::string::npos;
    clip_wanted_ = st.clip_history || rewrite;
    if (HWND f = GetFocus()) SetPropW(GetAncestor(f, GA_ROOT), L"shunti_ime_on", reinterpret_cast<HANDLE>(1));   // 後から開いた窓にも印を付ける
    if (clip_wanted_) start_clip_listener();
    return S_OK;
}

// アプリ (実行ファイルの名前) ごとの日本語入力のオン・オフ。shunti IME の設定のフォルダの app_open.tsv に覚える
// 実行ファイルの名前の大文字小文字をそろえる (app_open.tsv の古い行は Claude.exe のように大文字まじり)
static std::string lower_ascii(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

std::wstring TextService::app_name() {
    wchar_t path[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    size_t k = s.find_last_of(L"\\/");
    std::wstring name = k == std::wstring::npos ? s : s.substr(k + 1);
    for (auto& c : name) c = wchar_t(towlower(c));   // Claude.exe と claude.exe を同じソフトとして覚える
    return name;
}

// app_open.tsv の 1 行: 名前 	 オン(1)/オフ(0) [	 窓の名前 [	 印]]。印 "noshortcut" = このソフトではショートカットを使わない
// (ゲームの Ctrl+Space など。ユーザー 2026-10-22: Minecraft で Ctrl+Space が日本語入力の切り替えとぶつかる)
struct AppRow { std::string name, title, flags; bool open = false; bool found = false; bool has_flags = false; };   // has_flags = 印の欄がある (0.7.1 から)
static std::vector<std::string> split_tab(const std::string& line) {
    std::vector<std::string> f;
    size_t a = 0;
    for (;;) {
        size_t b = line.find('\t', a);
        f.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return f;
}

static AppRow read_app_row(const std::string& t, const std::string& me) {
    AppRow r;
    size_t i = 0;
    while (i < t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        std::string line = t.substr(i, j - i);
        i = j + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto f = split_tab(line);
        if (f.size() < 2 || lower_ascii(f[0]) != me) continue;
        r.found = true;
        r.name = me;
        r.open = f[1].substr(0, 1) == "1";
        r.title = f.size() > 2 ? f[2] : "";
        r.flags = f.size() > 3 ? f[3] : "";
        r.has_flags = f.size() > 3;
    }
    return r;
}

// このソフトの今の窓の名前 (一覧で javaw.exe が Minecraft だと分かるように)。前に出ている窓がこのソフトのものなら
static std::string own_window_title() {
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (!h || !GetWindowThreadProcessId(h, &pid) || pid != GetCurrentProcessId()) return "";
    wchar_t buf[200] = L"";
    GetWindowTextW(h, buf, 200);
    std::string t = to_utf8(u16(reinterpret_cast<const char16_t*>(buf)));
    for (auto& c : t) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return t;
}

// Java で動くソフト (Minecraft など) は、初めて使うときからショートカットを使わない (ゲームのキーとぶつかるので)
static bool default_no_shortcut(const std::wstring& name) { return name == L"javaw.exe" || name == L"java.exe"; }

static std::filesystem::file_time_type app_open_time() {
    std::error_code ec;
    auto t = std::filesystem::last_write_time(user_dir() / L"app_open.tsv", ec);
    return ec ? std::filesystem::file_time_type{} : t;
}

bool TextService::app_open_state(bool def) {
    std::string t;
    app_open_seen_ = app_open_time();
    read_file(user_dir() / L"app_open.tsv", t);
    const std::string me = to_utf8(u16(reinterpret_cast<const char16_t*>(app_name().c_str())));
    const AppRow r = read_app_row(t, me);
    // 印の欄の無い古い行 (0.7.0 まで) のソフトも、Java のソフトなら使わないにする (前から使っていた Minecraft も直るように)
    no_shortcuts_ = r.has_flags ? r.flags.find("noshortcut") != std::string::npos : default_no_shortcut(app_name());
    saved_open_ = r.found ? int(r.open) : -1;
    if (no_shortcuts_) return false;   // 常にオフ: いつもオフで始める
    return r.found ? r.open : def;
}

// 同じソフトの別の窓・別の起動 (別のスレッド) で切り替えた分を、この窓に入ったときに合わせる。
// 前は起動したときに読むだけで、切り替えはソフトを閉じたときにしか書かなかったので、強制終了・電源を切ったとき・
// 窓ごとにスレッドの違うソフトでは覚えなかった (ブログの報告 2026-11-02「ソフトごとのオンオフが効かない時がある」)
void TextService::sync_app_open() {
    if (no_shortcuts_ || app_open_time() == app_open_seen_) return;   // 常にオフのソフトは起動したときだけ (その場でオンにした分を戻さない)
    Settings st;
    load_settings(user_dir() / L"settings.json", st);
    const bool want = app_open_state(st.app_default_open);
    if (want != is_open()) set_open(want);
}

void TextService::remember_app_open(bool open, bool keep_newer) {
    // 同時に閉じるアプリが互いの行を消さないように、読むところから書くまで 1 本ずつ
    HANDLE lock = CreateMutexW(nullptr, FALSE, L"Local\\shunti-ime-app-open");
    if (lock) WaitForSingleObject(lock, 1000);
    std::string t, out;
    read_file(user_dir() / L"app_open.tsv", t);
    const std::string me = to_utf8(u16(reinterpret_cast<const char16_t*>(app_name().c_str())));
    const AppRow old = read_app_row(t, me);
    // 窓の名前はページの題名やファイル名になるので、一覧で見分けが要るソフトの分だけ
    std::string title = default_no_shortcut(app_name()) ? own_window_title() : "";
    if (title.empty() && default_no_shortcut(app_name())) title = old.title;
    std::string flags = old.has_flags ? old.flags : (no_shortcuts_ ? "noshortcut" : "");
    // keep_newer: 同じソフトの別の窓 (別のスレッド) が後から切り替えて書いた行を、この窓の古い状態で上書きしない。
    // 行が同じなら書かない (切り替えのキーと OnChange の両方から呼ばれる)
    const bool newer = keep_newer && old.found && int(old.open) != saved_open_;
    const bool same = old.found && old.has_flags && old.open == open && old.title == title && old.flags == flags;
    if (newer || same) {
        if (same) saved_open_ = int(open);
        if (lock) { ReleaseMutex(lock); CloseHandle(lock); }
        return;
    }
    size_t i = 0;
    while (i < t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        std::string line = t.substr(i, j - i);
        i = j + 1;
        if (line.empty() || lower_ascii(line.substr(0, line.find('\t'))) == me) continue;   // 大文字小文字の違う古い行も置き換える
        out += line + "\n";
    }
    out += me + "\t" + (open ? "1" : "0") + "\t" + title + "\t" + flags + "\n";
    save_user_file(L"app_open.tsv", out);
    saved_open_ = int(open);
    app_open_seen_ = app_open_time();
    if (lock) { ReleaseMutex(lock); CloseHandle(lock); }
}

STDMETHODIMP TextService::Deactivate() {
    mark_thread(false);
    if (tm_) remember_app_open(is_open(), true);   // ソフトの終了・IME の切り替え: このソフトでの状態を覚える (次に起動したとき戻す)
    focus_wait_stop();
    finish_composition(TF_ES_SYNC);   // 後回しにすると下の composer_.reset() の後に動いて確定できない
    live_stop();
    layout_stop();
    press_reset();
    pos_stop();
    voice_target::withdraw(voice_inbox_);
    if (voice_.active) {
        ComPtr<ITfContext> vctx(comp_ctx_);
        if (vctx) voice_cancel(vctx.Get());
        else voice_drop_state(true);
    }
    voice_target_ctx_.Reset();
    voice_target_root_ = nullptr;
    destroy_voice_inbox();
    cand_.destroy();
    strip_.destroy();
    if (langbar_) {
        ComPtr<ITfLangBarItemMgr> lbm;
        if (tm_ && SUCCEEDED(tm_->QueryInterface(IID_PPV_ARGS(&lbm)))) lbm->RemoveItem(langbar_);
        langbar_->detach();
        langbar_->Release();
        langbar_ = nullptr;
    }
    unadvise_compartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, open_cookie_);
    unadvise_compartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conv_cookie_);
    uninit_preserved_keys();
    uninit_key_sink();
    if (tm_ && tm_sink_cookie_ != TF_INVALID_COOKIE) {
        ComPtr<ITfSource> src;
        if (SUCCEEDED(tm_->QueryInterface(IID_PPV_ARGS(&src)))) src->UnadviseSink(tm_sink_cookie_);
        tm_sink_cookie_ = TF_INVALID_COOKIE;
    }
    if (comp_) { comp_->Release(); comp_ = nullptr; }
    if (comp_ctx_) { comp_ctx_->Release(); comp_ctx_ = nullptr; }
    composer_.reset();
    if (tm_) { tm_->Release(); tm_ = nullptr; }
    cid_ = TF_CLIENTID_NULL;
    return S_OK;
}

bool TextService::init_key_sink() {
    ComPtr<ITfKeystrokeMgr> km;
    if (FAILED(tm_->QueryInterface(IID_PPV_ARGS(&km)))) return false;
    return SUCCEEDED(km->AdviseKeyEventSink(cid_, static_cast<ITfKeyEventSink*>(this), TRUE));
}

void TextService::uninit_key_sink() {
    ComPtr<ITfKeystrokeMgr> km;
    if (tm_ && SUCCEEDED(tm_->QueryInterface(IID_PPV_ARGS(&km)))) km->UnadviseKeyEventSink(cid_);
}

bool TextService::init_preserved_keys() {
    ComPtr<ITfKeystrokeMgr> km;
    if (FAILED(tm_->QueryInterface(IID_PPV_ARGS(&km)))) return false;
    for (auto& p : PRESERVED) {
        TF_PRESERVEDKEY k = {p.vk, p.mods};
        km->PreserveKey(cid_, p.guid, &k, L"", 0);
    }
    return true;
}

void TextService::uninit_preserved_keys() {
    ComPtr<ITfKeystrokeMgr> km;
    if (!tm_ || FAILED(tm_->QueryInterface(IID_PPV_ARGS(&km)))) return;
    for (auto& p : PRESERVED) {
        TF_PRESERVEDKEY k = {p.vk, p.mods};
        km->UnpreserveKey(p.guid, &k);
    }
}

// ---------------------------------------------------------------- オン・オフ (コンパートメント)

bool TextService::advise_compartment(const GUID& g, DWORD& cookie) {
    ComPtr<ITfCompartmentMgr> cm;
    ComPtr<ITfCompartment> c;
    ComPtr<ITfSource> src;
    if (FAILED(tm_->QueryInterface(IID_PPV_ARGS(&cm))) || FAILED(cm->GetCompartment(g, &c)) || FAILED(c.As(&src))) return false;
    return SUCCEEDED(src->AdviseSink(IID_ITfCompartmentEventSink, static_cast<ITfCompartmentEventSink*>(this), &cookie));
}

void TextService::unadvise_compartment(const GUID& g, DWORD& cookie) {
    if (!tm_ || cookie == TF_INVALID_COOKIE) return;
    ComPtr<ITfCompartmentMgr> cm;
    ComPtr<ITfCompartment> c;
    ComPtr<ITfSource> src;
    if (SUCCEEDED(tm_->QueryInterface(IID_PPV_ARGS(&cm))) && SUCCEEDED(cm->GetCompartment(g, &c)) && SUCCEEDED(c.As(&src)))
        src->UnadviseSink(cookie);
    cookie = TF_INVALID_COOKIE;
}

void TextService::set_compartment(const GUID& g, DWORD v) {
    ComPtr<ITfCompartmentMgr> cm;
    ComPtr<ITfCompartment> c;
    if (!tm_ || FAILED(tm_->QueryInterface(IID_PPV_ARGS(&cm))) || FAILED(cm->GetCompartment(g, &c))) return;
    VARIANT var;
    VariantInit(&var);
    var.vt = VT_I4;
    var.lVal = LONG(v);
    c->SetValue(cid_, &var);
}

DWORD TextService::get_compartment(const GUID& g, bool* ok) {
    if (ok) *ok = false;
    ComPtr<ITfCompartmentMgr> cm;
    ComPtr<ITfCompartment> c;
    if (!tm_ || FAILED(tm_->QueryInterface(IID_PPV_ARGS(&cm))) || FAILED(cm->GetCompartment(g, &c))) return 0;
    VARIANT var;
    VariantInit(&var);
    if (c->GetValue(&var) != S_OK || var.vt != VT_I4) return 0;
    if (ok) *ok = true;
    return DWORD(var.lVal);
}

bool TextService::is_open() { return get_compartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE) != 0; }

void TextService::set_open(bool open) {
    if (!open) finish_composition();
    set_compartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, open ? 1 : 0);
    update_mode_ui();
}

// かな・英数を切り替えた時の「あ」「A」の表示。カーソルの四角が取れなければマウスの近くに出す
void TextService::show_mode_tip(ITfContext* ctx) {
    RECT rc = {};
    bool ok = false;
    if (ctx) edit(ctx, TF_ES_SYNC | TF_ES_READ, [this, ctx, &rc, &ok](TfEditCookie ec) {
        ComPtr<ITfContextView> view;
        TF_SELECTION sel = {};
        ULONG n = 0;
        BOOL clipped = FALSE;
        if (SUCCEEDED(ctx->GetActiveView(&view)) && SUCCEEDED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) && n == 1) {
            ok = view->GetTextExt(ec, sel.range, &rc, &clipped) == S_OK && (rc.right > rc.left || rc.bottom > rc.top);
            sel.range->Release();
            if (ok) remember_caret(ec, ctx, view.Get(), rc);
        }
    });
    if (user_settings().get().mode_tip) mode_tip::show(is_open(), ok ? &rc : nullptr);
}

void TextService::update_mode_ui() {
    if (is_open()) {
        // タスクバーの表示は変換モードも見る: ひらがな (全角・ローマ字)
        const DWORD want = TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_FULLSHAPE | TF_CONVERSIONMODE_ROMAN;
        bool ok = false;
        if (get_compartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &ok) != want || !ok)
            set_compartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, want);
    }
    if (langbar_) langbar_->update();
}

STDMETHODIMP TextService::OnChange(REFGUID guid) {
    PerfScope perf("on_change");
    if (IsEqualGUID(guid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) {
        if (!is_open()) finish_composition();
        update_mode_ui();
        // 切り替えたらすぐ覚える (閉じたときだけだと、強制終了・電源を切ったときに忘れた)。常にオフのソフトは起動時いつもオフなので書かない
        if (!no_shortcuts_ && saved_open_ != int(is_open())) remember_app_open(is_open());
    } else if (IsEqualGUID(guid, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION)) {
        // タスクバーの入力モードのメニューで「半角英数」などを選んだ: 日本語入力を切る
        bool ok = false;
        DWORD m = get_compartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &ok);
        if (ok && !(m & TF_CONVERSIONMODE_NATIVE) && is_open()) set_open(false);
        else if (ok && (m & TF_CONVERSIONMODE_NATIVE) && !is_open()) set_open(true);
    }
    return S_OK;
}

// ---------------------------------------------------------------- キー

void TextService::apply_settings() {
    SettingsFile& sf = user_settings();
    sf.refresh();
    const Settings& s = sf.get();
    if (s.layout != layout_name_) { layout_load(s.layout); romaji_layout_dirty_ = true; }
    layout_.window_ms = uint64_t(s.layout_window);
    layout_.overlap_ratio = s.layout_overlap / 100.0;
    layout_.thumbs = s.layout_thumbs;
    layout_.continuous = s.layout_continuous;
    layout_.thumb_tap = s.layout_thumb_tap;
    layout_.repeat = s.layout_repeat;
    Composer::PAGE = s.page_size;   // 候補の窓の 1 ページの数 (常駐のプロセスも同じ設定から読む)
    // 変換エンジンの設定は、変換をこのプロセスでするときだけ (常駐のプロセスは自分で設定を読む)
    if (composer_ && !composer_->remote()) core().apply(s);
    if (composer_) {
        composer_->layout_name = layout_name_;
        composer_->options.live = s.live;
        composer_->options.live_commit = s.live_commit;
        composer_->options.live_display = s.live_display;
        composer_->options.infer_readings = s.infer_readings;
        composer_->options.learn_unknown_words = s.learn_unknown_words;
        composer_->options.live_wait = s.live_wait;
        composer_->options.cand_tree = s.cand_tree;
        composer_->options.rephrase = s.rephrase;
        composer_->options.proofread = s.proofread;
        composer_->options.space_literal = s.space_literal;
        composer_->options.punct_commit = s.punct_commit;
        composer_->options.learn_log = s.learn_log;
        composer_->options.caps_alpha = s.caps_alpha;
        composer_->options.space_fullwidth = s.space_fullwidth;
        composer_->options.punct = s.punct;
        composer_->options.digits_fullwidth = s.digits_fullwidth;
        composer_->options.half_symbols = from_utf8(s.half_symbols);
        composer_->options.numpad = s.numpad;
        composer_->options.private_mode = s.private_mode;
        composer_->options.ctx_max = size_t(std::clamp(s.ctx_left, 0, CTX_LIMIT));
        composer_->options.rctx_max = size_t(std::clamp(s.ctx_right, 0, CTX_LIMIT));
        // ローマ字の表に足す綴り (shunti IME の設定のフォルダの romaji.tsv: 綴り<TAB>かな、# で始まる行は説明)
        std::string rt;
        std::error_code tec;
        const auto rstamp = std::filesystem::last_write_time(user_dir() / L"romaji.tsv", tec);
        const bool rchanged = tec ? romaji_stamp_ != std::filesystem::file_time_type{} : rstamp != romaji_stamp_;
        bool rebuild = romaji_layout_dirty_, have_rt = false;
        if (rchanged && tec) {   // ファイルを消した: 元の表に戻す
            romaji_stamp_ = {};
            rebuild = true;
        }
        if (!tec && (rchanged || rebuild)) {
            have_rt = read_file(user_dir() / L"romaji.tsv", rt);
            if (have_rt) { romaji_stamp_ = rstamp; rebuild = true; }   // 読めたときだけ (保存の途中で読めなかったら次の打鍵でもう一度)
            else romaji_stamp_ = {};
        }
        // 元の表 → 配列の綴り (AZIK など) → 自分で足した綴り の順に重ねる (後のものが上書き)
        std::vector<std::pair<u16, u16>> pairs;
        const bool ext = layout_.kind() == shunti::Layout::Kind::Romaji;
        if (rebuild) {
            romaji_layout_dirty_ = false;
            if (ext) for (const auto& [k, v] : layout_.romaji_pairs()) pairs.emplace_back(k, v);
        }
        if (rebuild && have_rt) {
            size_t i = 0;
            while (i < rt.size()) {
                size_t j = rt.find('\n', i);
                if (j == std::string::npos) j = rt.size();
                std::string line = rt.substr(i, j - i);
                i = j + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                size_t tab = line.find('\t');
                if (line.empty() || line[0] == '#' || tab == std::string::npos) continue;
                pairs.emplace_back(from_utf8(line.substr(0, tab)), from_utf8(line.substr(tab + 1)));
            }
        }
        if (rebuild) composer_->set_romaji(ext, ext && layout_.romaji_base_empty(), pairs);
    }
    cand_.theme = s.theme;
    cand_.custom_theme = s.theme_custom;
    strip_.theme = s.theme;
    strip_.custom_theme = s.theme_custom;
}

bool TextService::to_key_event(WPARAM vk, LPARAM lp, KeyEvent& ev) {
    ev = KeyEvent();
    ev.shift = GetKeyState(VK_SHIFT) < 0;
    ev.ctrl = GetKeyState(VK_CONTROL) < 0;
    ev.alt = GetKeyState(VK_MENU) < 0;
    switch (vk) {
        case VK_SPACE: ev.key = Key::Space; return true;
        case VK_RETURN: ev.key = Key::Enter; return true;
        case VK_BACK: ev.key = Key::Backspace; return true;
        case VK_DELETE: ev.key = Key::Delete; return true;
        case VK_ESCAPE: ev.key = Key::Escape; return true;
        case VK_LEFT: case VK_RIGHT:
            ev.key = vk == VK_LEFT ? Key::Left : Key::Right;
            // ATOK の型: 変換中は ←→ だけで文節を伸び縮み、Shift+←→ で文節を移る (Shift の意味を入れ替える)
            if (composer_ && composer_->converting() && !ev.ctrl && !ev.alt && user_settings().get().keymap == "atok") ev.shift = !ev.shift;
            return true;
        case VK_UP: ev.key = Key::Up; return true;
        case VK_DOWN: ev.key = Key::Down; return true;
        case VK_HOME: ev.key = Key::Home; return true;
        case VK_END: ev.key = Key::End; return true;
        case VK_TAB: ev.key = Key::Tab; return true;
        case VK_PRIOR: ev.key = Key::PageUp; return true;
        case VK_NEXT: ev.key = Key::PageDown; return true;
        case VK_F6: ev.key = Key::F6; return true;
        case VK_F7: ev.key = Key::F7; return true;
        case VK_F8: ev.key = Key::F8; return true;
        case VK_F9: ev.key = Key::F9; return true;
        case VK_F10: ev.key = Key::F10; return true;
        case VK_CONVERT: ev.key = Key::Henkan; return true;
        case VK_NONCONVERT: ev.key = Key::Muhenkan; return true;
        case VK_KANA:
        case 0xF1:
        case 0xF2:
            if (!composer_ || !composer_->composing() || ev.ctrl || ev.alt) return false;
            ev.key = Key::F7;
            return true;
        case VK_CAPITAL:
        case VK_OEM_ATTN:
            if (ev.shift || ev.ctrl || ev.alt || !composer_ || !composer_->composing()) return false;
            ev.key = Key::Eisu;
            return true;
        case VK_MULTIPLY: ev.ch = u'*'; break;
        case VK_ADD: ev.ch = u'+'; break;
        case VK_SUBTRACT: ev.ch = u'-'; break;
        case VK_DECIMAL: ev.ch = u'.'; break;
        case VK_DIVIDE: ev.ch = u'/'; break;
        default:
            if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) ev.ch = char16_t(u'0' + (vk - VK_NUMPAD0));
            break;
    }
    ev.key = Key::Char;
    if (ev.ch) {   // テンキー: 打ったまま (かなや全角にしない)
        ev.raw = true;
        return true;
    }
    if (ev.ctrl || ev.alt) return false;
    BYTE ks[256];
    if (!GetKeyboardState(ks)) return false;
    WCHAR buf[4];
    int n = ToUnicodeEx(UINT(vk), UINT((lp >> 16) & 0xFF), ks, buf, 4, 0x4 /* キーボードの状態を変えない */, GetKeyboardLayout(0));
    if (n != 1 || buf[0] < 0x20 || buf[0] == 0x7F) return false;
    ev.ch = char16_t(buf[0]);
    return true;
}


// 選んでいる文字の読み (再変換できるときだけ。できなければ空)
u16 TextService::reconvert_reading(ITfContext* ctx, bool romaji, u16* selected) {
    u16 out;
    edit(ctx, TF_ES_SYNC | TF_ES_READ, [this, ctx, romaji, selected, &out](TfEditCookie ec) {
        TF_SELECTION sel = {};
        ULONG n = 0;
        if (!composer_ || FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) || n == 0 || !sel.range) return;
        ComPtr<ITfRange> r;
        r.Attach(sel.range);
        WCHAR buf[257];
        ULONG got = 0;
        // 256 字まで。それより長い選択は読みに戻さない (途中で切れた読みで置き換えると後ろが消える)
        if (FAILED(r->GetText(ec, 0, buf, 257, &got)) || got == 0 || got > 256) return;
        const u16 text(reinterpret_cast<const char16_t*>(buf), got);
        out = romaji ? composer_->romaji_reading(text) : composer_->reading_of(text);
        if (selected) *selected = text;
    });
    return out;
}

// 入力欄ではない所 (ブラウザでページを読んでいる・読み取り専用の欄) か。そこでは Space などをアプリに渡す
// (IME がオンだと Space でページが送れなかった。ユーザー 2026-10-15)
static bool read_only_context(ITfContext* ctx) {
    if (!ctx) return false;
    TF_STATUS st = {};
    if (FAILED(ctx->GetStatus(&st))) return false;
    return (st.dwDynamicFlags & TF_SD_READONLY) != 0;
}

// Composer (と辞書・モデル・学習の Core) を、要るときに初めて作る
bool TextService::ensure_composer() {
    if (composer_) return true;
    if (!tm_) return false;
    composer_ = make_composer(to_utf8(u16(reinterpret_cast<const char16_t*>(app_name().c_str()))));
    composer_->left_ctx = [this] { return left_ctx_; };
    composer_->layout = &layout_;
    composer_->layout_name = layout_name_;
    composer_->layout_units = &layout_units_;
    composer_->layout_units_ok = &layout_units_ok_;
    romaji_layout_dirty_ = true;   // ローマ字の表は組み立てごと (常駐のプロセスに作り直した組み立てにも送る)
    composer_->log_simple("diag", composer_->remote() ? "activate host" : "activate");
    apply_settings();
    return true;
}

// 確定の取り消しができるか: カーソルの直前が確定した文のまま。動かした後の Ctrl+Backspace はアプリへ渡す
bool TextService::undo_matches(ITfContext* ctx) {
    bool ok = false;
    edit(ctx, TF_ES_SYNC | TF_ES_READ, [this, ctx, &ok](TfEditCookie ec) {
        const u16& text = composer_->undoable().first;
        TF_SELECTION sel = {};
        ULONG n = 0;
        if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) || n == 0 || !sel.range) return;
        ComPtr<ITfRange> r;
        r.Attach(sel.range);
        BOOL empty = FALSE;
        LONG moved = 0;
        if (FAILED(r->IsEmpty(ec, &empty)) || !empty) return;
        if (FAILED(r->ShiftStart(ec, -LONG(text.size()), &moved, nullptr)) || moved != -LONG(text.size())) return;
        std::wstring got(text.size() + 1, L'\0');
        ULONG gn = 0;
        ok = SUCCEEDED(r->GetText(ec, 0, got.data(), ULONG(got.size()), &gn)) && gn == text.size() &&
             got.compare(0, gn, reinterpret_cast<const wchar_t*>(text.data()), gn) == 0;
    });
    return ok;
}

HWND TextService::context_root(ITfContext* ctx) {
    if (!ctx) return nullptr;
    ComPtr<ITfContextView> view;
    HWND hwnd = nullptr;
    if (SUCCEEDED(ctx->GetActiveView(&view)) && view) view->GetWnd(&hwnd);
    if (!hwnd) hwnd = GetFocus();
    return hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
}

bool TextService::context_carry_ok(ITfContext* ctx, HWND old_root) {
    if (!composer_ || !composer_->pending_unconverted()) return false;
    if (!last_key_tick_ || GetTickCount64() - last_key_tick_ > CARRY_MS) return false;
    if (!old_root) old_root = last_key_root_;
    const HWND nr = context_root(ctx);
    return old_root && nr && old_root == nr;
}

void TextService::carry_log(const char* where, bool ok, ULONGLONG age_ms) {
    if constexpr (INPUT_LOG_ENABLED) {
        std::string x = std::string("where=") + where + " ok=" + (ok ? "1" : "0") + " age_ms=" + std::to_string(age_ms);
        if (composer_ && !composer_->options.secure_field && !composer_->options.private_mode) {
            const u16 t = composer_->view().text;
            if (!t.empty()) x += " pending=" + to_utf8(t);
        }
        input_log_simple("carry", x);
    }
}

void TextService::expire_carry(ITfContext* ctx) {
    if (!carry_pending_) return;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG age = last_key_tick_ ? now - last_key_tick_ : 0;
    bool bad = !last_key_tick_ || age > CARRY_MS;
    if (!bad && ctx && carry_root_) {
        const HWND r = context_root(ctx);
        if (r && r != carry_root_) bad = true;
    }
    if (!bad) return;
    carry_pending_ = false;
    if (composer_) composer_->cancel();
    cand_.hide();
    strip_.hide();
    carry_log("expire", false, age);
}

void TextService::drop_composition(bool clear_text) {
    if (!comp_) {
        if (comp_ctx_) { comp_ctx_->Release(); comp_ctx_ = nullptr; }
        return;
    }
    ComPtr<ITfComposition> oldcomp;
    oldcomp.Attach(comp_);
    comp_ = nullptr;
    ComPtr<ITfContext> oldctx;
    oldctx.Attach(comp_ctx_);
    comp_ctx_ = nullptr;
    if (!oldcomp || !oldctx) return;
    edit(oldctx.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [oldcomp, clear_text](TfEditCookie ec) {
        if (clear_text) {
            ComPtr<ITfRange> r;
            if (SUCCEEDED(oldcomp->GetRange(&r)) && r) r->SetText(ec, 0, L"", 0);
        }
        oldcomp->EndComposition(ec);
    });
}

bool TextService::resolve_shortcut(const std::string& func, bool open, bool composing, ITfContext* ctx, KeyEvent& ev, Action& out) {
    KeyEvent cev;
    if (shortcut_compose_event(func, cev)) {   // 入力中だけ効く機能: KeyEvent にして composer に渡す
        if (!composing || !composer_->will_handle(cev)) return false;
        // 文節の伸び縮みと部分確定は変換中だけ (入力中の Ctrl+K/L は元のキーのまま。今までと同じ)
        if ((func == "seg_shrink" || func == "seg_grow" || func == "seg_commit") && !composer_->converting()) return false;
        ev = cev;
        out = Action::Compose;
        return true;
    }
    if (func == "ime_toggle") { out = Action::Toggle; return true; }
    if (func == "ime_on") { out = Action::Open; return true; }
    if (func == "ime_off") { out = Action::Close; return true; }
    if (func == "private_toggle") { out = Action::Private; return true; }
    if (func == "undo_commit") {   // 確定した直後だけ (Ctrl+Backspace と同じ)
        if (!composing && open && !composer_->undoable().first.empty() && !read_only_context(ctx) && undo_matches(ctx)) { out = Action::Undo; return true; }
        return false;
    }
    if (func == "reconvert") {   // 選んだ文字を読みに戻せるときだけ
        if (!composing && open && ctx && !read_only_context(ctx) && !reconvert_reading(ctx).empty()) { out = Action::Reconvert; return true; }
        return false;
    }
    if (func == "romaji_reconvert") {   // 選んだ英字をローマ字として読めるときだけ
        if (!composing && open && ctx && !read_only_context(ctx) && !reconvert_reading(ctx, true).empty()) { out = Action::RomajiReconvert; return true; }
        return false;
    }
    if (func == "open_settings") { out = Action::OpenSettings; return true; }
    if (func == "clear_all") {   // 入力中のものを全部消す (読みが空になるまで Escape)
        if (!composing) return false;
        out = Action::ClearAll;
        return true;
    }
    if (func == "space_full" || func == "space_half") {   // 何も打っていないとき・日本語入力オンで
        if (composing || !open) return false;
        out = func == "space_full" ? Action::SpaceFull : Action::SpaceHalf;
        return true;
    }
    if (func == "open_dict") { out = Action::OpenDict; return true; }
    if (func == "register_word") {   // 打っていないとき。日本語入力がオフなら元のキーのまま (Ctrl+F7 を使うソフトがある)
        if (composing || !open || !ctx) return false;
        out = Action::RegisterWord;
        return true;
    }
    if (func == "model_toggle") { out = Action::ModelToggle; return true; }
    if (func == "clip_history") { out = Action::ClipHistory; return true; }
    if (func == "voice_input") { if (!voice_available()) return false; out = Action::VoiceInput; return true; }
    return false;
}

TextService::Action TextService::classify(WPARAM vk, LPARAM lp, KeyEvent& ev, ITfContext* ctx) {
    if (no_shortcuts_ && !composer_ && !is_open()) return Action::None;   // 常にオフのソフト: 辞書を読まない
    if (!ensure_composer()) return Action::None;
    if (voice_.active) {
        if (shunti::is_modifier_vk(shunti::normalize_shortcut_vk(UINT(vk)))) return Action::None;
        return Action::VoiceConvert;
    }
    // 手書き入力の窓 (shunti_hand.exe) などが SendInput で送ってくる字 (VK_PACKET) はアプリへ素通し。入力中なら OnKeyDown で先に確定する
    if (vk == VK_PACKET) return Action::None;
    expire_carry(ctx);
    bool composing = composer_->composing();
    if (!composing) apply_settings();   // 設定画面で変えた分 (ファイルの更新を見るだけなので軽い)
    press_sync();
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    const bool open = is_open();
    const shunti::PressKey pk{shunti::normalize_shortcut_vk(UINT(vk)), ctrl, shift, alt};
    const bool managed_key = press_.manages(pk);
    bool managed_active = false;
    // ショートカットキー (既定も自分で追加も同じ一覧)。ほかの判定より先に、押したキーと修飾が合うかを見る。
    // 使えない状態 (入力中だけの機能を打っていないとき など) なら一致しなかったことにして、今までどおりに進む
    for (const auto& sc : user_settings().get().shortcuts) {
        // このソフトではショートカットを使わない (ゲーム): 入力中の機能 (文節の伸び縮みなど) だけ残す
        if (no_shortcuts_ && !composing) break;
        const ShortcutKey k = parse_shortcut_key(sc.first);
        if (!k.ok || k.vk != vk || k.ctrl != ctrl || k.shift != shift || k.alt != alt) continue;
        if (!shortcut_active(sc.second, open, composing)) continue;
        if (managed_key) {   // 2 回・3 回・長押し・修飾キー単独: 押し方の判定 (PressDetector) が決めてから動かす
            KeyEvent tmp;
            Action tmpa = Action::None;
            if (resolve_shortcut(sc.second, open, composing, ctx, tmp, tmpa)) managed_active = true;
            continue;
        }
        if (shunti::is_modifier_vk(shunti::normalize_shortcut_vk(k.vk))) continue;   // 修飾キー単独は食べない
        if (k.press != shunti::PressKind::Single) continue;
        Action out = Action::None;
        if (resolve_shortcut(sc.second, open, composing, ctx, ev, out)) {
            // ↓ だけに部分確定を割り当てた: 候補を選び始めた後は次の候補へ (Composer が決める)
            if (ev.key == Key::CommitSeg && vk == VK_DOWN && !ctrl && !shift && !alt) ev.shift = true;
            return out;
        }
    }
    if (managed_active && !shunti::is_modifier_vk(shunti::normalize_shortcut_vk(UINT(vk)))) return Action::PressManaged;
    if (!composing && (!ctx || keyboard_disabled(ctx))) return Action::None;
    if (open && layout_.loaded() && !ctrl && !alt && !read_only_context(ctx)) {
        const std::string k = layout_key(lp);
        if (!k.empty() && layout_.handles(k)) return Action::Layout;
    }
    if (!open) return Action::None;
    if (!composing && read_only_context(ctx)) return Action::None;   // ページを読んでいる所: Space などをアプリに渡す
    if (!to_key_event(vk, lp, ev)) return Action::None;
    return composer_->will_handle(ev) ? Action::Compose : Action::None;
}

void TextService::press_sync() {
    const auto& scs = user_settings().get().shortcuts;
    std::string sig;
    for (const auto& sc : scs) {
        sig += sc.first;
        sig.push_back('\x1f');
        sig += sc.second;
        sig.push_back('\x1e');
    }
    if (press_synced_ && sig == press_sig_) return;
    press_synced_ = true;
    press_sig_ = std::move(sig);
    press_.clear();
    press_stop_timer();
    press_eaten_keys_.clear();
    if (voice_hold_active_) {
        voice_hold_active_ = false;
        open_voice_hold(false, nullptr);
    }
    struct Entry { shunti::PressKey key; shunti::PressKind kind; };
    std::vector<Entry> es;
    for (const auto& sc : scs) {
        const ShortcutKey k = parse_shortcut_key(sc.first);
        if (!k.ok) continue;
        const shunti::PressKey key{shunti::normalize_shortcut_vk(k.vk), k.ctrl, k.shift, k.alt};
        es.push_back({key, k.press});
    }
    for (const auto& e : es)
        if (e.kind != shunti::PressKind::Single || shunti::is_modifier_vk(e.key.vk)) press_.add_binding(e.key, e.kind);
    for (const auto& e : es)
        if (e.kind == shunti::PressKind::Single && press_.manages(e.key)) press_.add_binding(e.key, e.kind);
}

bool TextService::shortcut_trigger_action(const shunti::PressKey& key, shunti::PressKind kind, ITfContext* ctx, KeyEvent& ev, Action& out) {
    if (!composer_) return false;
    const bool composing = composer_->composing();
    if (no_shortcuts_ && !composing) return false;   // ショートカットを使わないソフト
    const bool open = is_open();
    for (const auto& sc : user_settings().get().shortcuts) {
        const ShortcutKey k = parse_shortcut_key(sc.first);
        if (!k.ok) continue;
        const shunti::PressKey pk{shunti::normalize_shortcut_vk(k.vk), k.ctrl, k.shift, k.alt};
        if (!(pk == key) || k.press != kind) continue;
        if (!shortcut_active(sc.second, open, composing)) continue;
        if (resolve_shortcut(sc.second, open, composing, ctx, ev, out)) return true;
    }
    return false;
}

void TextService::run_press_triggers(const std::vector<shunti::PressDetector::Trigger>& trigs, ITfContext* ctx) {
    if (trigs.empty()) return;
    user_settings().refresh();
    const bool voice_toggle = user_settings().get().voice_hold_mode == "toggle";
    ITfContext* use = ctx ? ctx : press_ctx_.Get();
    for (const auto& t : trigs) {
        if (t.release) {
            if (t.kind == shunti::PressKind::Long && voice_hold_active_ && !voice_toggle) {
                voice_hold_active_ = false;
                run_voice_input(use, 2);   // 長押しを離した: 長押しで始めた録音を止める
            }
            continue;
        }
        KeyEvent ev;
        Action a = Action::None;
        if (!shortcut_trigger_action(t.key, t.kind, use, ev, a)) continue;
        if (t.kind == shunti::PressKind::Long && a == Action::VoiceInput) {
            if (GetTickCount64() - voice_long_tick_ < 1500) continue;   // 常駐のプロセスの知らせで始めたばかり
            voice_long_tick_ = GetTickCount64();
            if (!voice_toggle) voice_hold_active_ = true;
            run_voice_input(use, 1);   // 長押し: hold は押している間だけ、toggle は押すたびに開始・停止 (voice_app が切り替える)
            continue;
        }
        execute_action(a, use, ev, 0, 0, std::chrono::steady_clock::now());
    }
}

static thread_local TextService* g_press_owner = nullptr;

void TextService::press_arm_timer() {
    g_press_owner = this;
    if (!press_timer_) press_timer_ = SetTimer(nullptr, press_timer_, 15, press_timer_proc);
}

void TextService::press_stop_timer() {
    if (press_timer_) KillTimer(nullptr, press_timer_);
    press_timer_ = 0;
    if (g_press_owner == this) g_press_owner = nullptr;
}

void CALLBACK TextService::press_timer_proc(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    TextService* self = g_press_owner;
    if (!self) return;
    self->press_timer_ = 0;
    self->press_tick();
}

static bool press_key_physically_down(uint32_t vk) {
    switch (vk) {
        case shunti::SC_VK_CONTROL:
            return GetAsyncKeyState(VK_LCONTROL) < 0 || GetAsyncKeyState(VK_RCONTROL) < 0 || GetAsyncKeyState(VK_CONTROL) < 0;
        case shunti::SC_VK_SHIFT:
            return GetAsyncKeyState(VK_LSHIFT) < 0 || GetAsyncKeyState(VK_RSHIFT) < 0 || GetAsyncKeyState(VK_SHIFT) < 0;
        case shunti::SC_VK_MENU:
            return GetAsyncKeyState(VK_LMENU) < 0 || GetAsyncKeyState(VK_RMENU) < 0 || GetAsyncKeyState(VK_MENU) < 0;
        default:
            return GetAsyncKeyState(int(vk)) < 0;
    }
}

void TextService::press_tick() {
    const uint64_t now = layout_now_ms();
    for (const auto& k : press_.held_keys()) {   // フォーカスが移って離した通知が届かなかった時
        if (!press_key_physically_down(k.vk)) {
            auto trigs = press_.feed({k.vk, false, now});
            if (!trigs.empty()) run_press_triggers(trigs, press_ctx_.Get());
        }
    }
    auto trigs = press_.tick(now);
    if (!trigs.empty()) run_press_triggers(trigs, press_ctx_.Get());
    if (press_.has_pending()) press_arm_timer();
    else press_stop_timer();
}

void TextService::press_reset() {
    press_stop_timer();
    press_.clear();
    press_eaten_keys_.clear();
    if (voice_hold_active_) {
        voice_hold_active_ = false;
        open_voice_hold(false, nullptr);
    }
}

void TextService::run_voice_input(ITfContext* ctx, int mode) {
    if (mode == 2) {   // 長押しを離した: 長押しで始めた録音だけ止める (voice_app が覚えている)
        open_voice_hold(false, nullptr);
        return;
    }
    // 入力欄のカーソルのすぐ下に小さい窓を出す (mode 0 = 開く・録音の開始と停止、1 = 長押しで録音を始める)
    RECT rc = {};
    HWND hwnd = nullptr;
    bool ok = false;
    if (ctx) edit(ctx, TF_ES_SYNC | TF_ES_READ, [&](TfEditCookie ec) {
        ComPtr<ITfContextView> view;
        TF_SELECTION sel = {};
        ULONG n = 0;
        BOOL clipped = FALSE;
        if (SUCCEEDED(ctx->GetActiveView(&view)) && SUCCEEDED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) && n == 1) {
            ok = view->GetTextExt(ec, sel.range, &rc, &clipped) == S_OK && (rc.right > rc.left || rc.bottom > rc.top);
            view->GetWnd(&hwnd);
            sel.range->Release();
        }
    });
    if (!hwnd) hwnd = GetFocus();
    place_fallback(ok, rc, hwnd);
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    voice_target_ctx_.Reset();
    voice_target_root_ = nullptr;
    if (voice_inbox_ && ctx) {
        voice_target_ctx_ = ctx;
        voice_target_root_ = root;
    }
    if (mode == 1) open_voice_hold(true, &rc, voice_inbox_);
    else open_voice(true, &rc, voice_inbox_);
}

void TextService::execute_action(Action a, ITfContext* ctx, KeyEvent ev, WPARAM wp, LPARAM lp, std::chrono::steady_clock::time_point perf_t0) {
    auto perf_ms = [](std::chrono::steady_clock::time_point a) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
    };
    switch (a) {
        case Action::Open: set_open(true); remember_app_open(true); show_mode_tip(ctx); break;
        case Action::Close: set_open(false); remember_app_open(false); show_mode_tip(ctx); break;
        case Action::Toggle: set_open(!is_open()); remember_app_open(is_open()); show_mode_tip(ctx); break;
        case Action::Compose: {
            if (ctx && composer_ && !composer_->composing()) cache_caret(ctx);   // 入力が始まる前のキャレットの位置を覚える
            last_key_tick_ = GetTickCount64();
            last_key_root_ = context_root(ctx);
            const bool moved = carry_pending_ || (composer_ && composer_->composing() && !comp_ctx_);
            ComPtr<ITfContext> keep(ctx);
            perf_log("classify", perf_ms(perf_t0));
            edit(ctx, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, ev, perf_t0, perf_ms, moved](TfEditCookie ec) {
                if (!composer_) return;
                perf_log("key_wait", perf_ms(perf_t0));   // キーを受けてから編集が始まるまで
                const auto perf_t1 = std::chrono::steady_clock::now();
                if (!composer_->composing() || moved) { begin_input(ec, keep.Get()); layout_units_.clear(); layout_units_ok_ = false; carry_pending_ = false; }
                // 配列で受け持たないキー: Backspace は配列の記録も 1 つ戻す。字は記録に無い字が混ざるので記録を使わない
                if (ev.key == Key::Backspace && !layout_units_.empty()) layout_units_.pop_back();
                else if (ev.key == Key::Char) layout_units_ok_ = false;
                const auto perf_t2 = std::chrono::steady_clock::now();
                composer_->press(ev);
                perf_log("press", perf_ms(perf_t2));   // 変換 (Composer)
                const auto perf_t3 = std::chrono::steady_clock::now();
                apply(ec, keep.Get());
                perf_log("apply", perf_ms(perf_t3));   // 入力欄と候補の窓に出す
                perf_log("key", perf_ms(perf_t1));
            });
            break;
        }
        case Action::Private: {
            user_settings().refresh();   // 設定の画面で変えた分を古い値で書き戻さない
            Settings s = user_settings().get();
            s.private_mode = !s.private_mode;
            save_user_file(L"settings.json", settings_json(s));
            apply_settings();
            if (s.private_mode && composer_) composer_->clear_recent();
            MessageBeep(s.private_mode ? MB_ICONASTERISK : MB_OK);
            break;
        }
        case Action::Undo: {
            // カーソルの直前を確定した表記の長さだけ選び、同じ文字なら読みに戻す (違えば何もしない: カーソルを動かした等)
            ComPtr<ITfContext> keep(ctx);
            edit(ctx, TF_ES_SYNC | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
                if (!composer_) return;
                const std::pair<u16, u16> uc = composer_->undoable();
                if (uc.first.empty()) return;
                TF_SELECTION sel = {};
                ULONG n = 0;
                if (FAILED(keep->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) || n == 0 || !sel.range) return;
                ComPtr<ITfRange> r;
                r.Attach(sel.range);
                BOOL empty = FALSE;
                if (FAILED(r->IsEmpty(ec, &empty)) || !empty) return;   // 文字を選んでいるときはしない
                LONG moved = 0;
                if (FAILED(r->ShiftStart(ec, -LONG(uc.first.size()), &moved, nullptr)) || moved != -LONG(uc.first.size())) return;
                std::wstring got(uc.first.size() + 1, L'\0');
                ULONG gn = 0;
                if (FAILED(r->GetText(ec, 0, got.data(), ULONG(got.size()), &gn)) || gn != uc.first.size() ||
                    got.compare(0, gn, reinterpret_cast<const wchar_t*>(uc.first.data()), gn) != 0) return;
                TF_SELECTION ns = {};
                ns.range = r.Get();
                ns.style.ase = TF_AE_NONE;
                ns.style.fInterimChar = FALSE;
                if (FAILED(keep->SetSelection(ec, 1, &ns))) return;
                left_ctx_ = read_left_context(ec, keep.Get());
                if (composer_->undo_commit()) apply(ec, keep.Get());   // 選んだ範囲を変換中の文字で置き換える
            });
            break;
        }
        case Action::Layout: {
            if (!lp) break;   // 遅れて動くショートカットからは来ない
            const std::string k = layout_key(lp);
            layout_down_.insert(k);
            layout_ctx_ = ctx;
            const bool shift = GetKeyState(VK_SHIFT) < 0;
            const uint64_t now = layout_now_ms();
            layout_trace("d", k, now);
            layout_apply(ctx, layout_.down(k, shift, now));
            if (layout_.waiting()) layout_arm_timer();
            break;
        }
        case Action::Reconvert:
        case Action::RomajiReconvert: {
            if (ctx && composer_ && !composer_->composing()) cache_caret(ctx);
            // 選んでいる文字を読みに戻して変換し直す。読みが分からない (ほかで入れた漢字) ときはアプリに渡す
            ComPtr<ITfContext> keep(ctx);
            u16 selected;
            const u16 reading = reconvert_reading(ctx, a == Action::RomajiReconvert, &selected);
            edit(ctx, TF_ES_SYNC | TF_ES_READWRITE, [this, keep, reading, selected](TfEditCookie ec) {
                if (!composer_ || reading.empty()) return;
                left_ctx_ = read_left_context(ec, keep.Get());
                if (composer_->start_reconvert(reading, selected)) apply(ec, keep.Get());
            });
            break;
        }
        case Action::OpenSettings: {
            // ショートカットキー「設定を開く」: 同じフォルダの shunti_settings.exe を起動
            const std::wstring exe = (module_dir() / L"shunti_settings.exe").wstring();
            ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case Action::ClearAll: {
            // 入力中のものを全部消す (読みが空になるまで Escape。Composer の cancel と同じ)
            ComPtr<ITfContext> keep(ctx);
            edit(ctx, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
                if (!composer_) return;
                while (composer_->composing()) {
                    KeyEvent esc;
                    esc.key = Key::Escape;
                    composer_->press(esc);
                }
                apply(ec, keep.Get());
            });
            break;
        }
        case Action::SpaceFull:
        case Action::SpaceHalf: {
            const bool full = a == Action::SpaceFull;
            ComPtr<ITfContext> keep(ctx);
            edit(ctx, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, full](TfEditCookie ec) {
                if (!composer_) return;
                const u16 t(1, full ? u'　' : u' ');
                ComPtr<ITfInsertAtSelection> ins;
                ComPtr<ITfRange> r;
                if (SUCCEEDED(keep->QueryInterface(IID_PPV_ARGS(&ins))) &&
                    SUCCEEDED(ins->InsertTextAtSelection(ec, 0, W(t), LONG(t.size()), &r)) && r) {
                    r->Collapse(ec, TF_ANCHOR_END);
                    TF_SELECTION sel = {};
                    sel.range = r.Get();
                    sel.style.ase = TF_AE_NONE;
                    sel.style.fInterimChar = FALSE;
                    keep->SetSelection(ec, 1, &sel);
                }
            });
            break;
        }
        case Action::ClipHistory:
            // ショートカットキー「クリップボードの履歴」: 履歴の窓を出す (選ぶと今の入力欄に貼る)
            open_clip_history();
            break;
        case Action::VoiceInput:
            // ショートカットキー「声の入力」: 入力欄のカーソルのすぐ下に小さい窓を出す。開いていれば録音の開始・停止
            run_voice_input(ctx, 0);
            break;
        case Action::VoiceConvert:
            voice_handle_key(ctx, wp, lp);
            break;
        case Action::OpenDict: {
            // ショートカットキー「ユーザー辞書を開く」: 設定を --dict で起動し、辞書の欄を開く
            const std::wstring exe = (module_dir() / L"shunti_settings.exe").wstring();
            ShellExecuteW(nullptr, L"open", exe.c_str(), L"--dict", nullptr, SW_SHOWNORMAL);
            break;
        }
        case Action::RegisterWord: {
            // ショートカットキー「単語を登録」: 選んでいる文字を表記に、推し量った読みを読みに入れて、登録の窓だけを開く
            u16 word;
            bool secure = true;   // パスワードの欄の文字は渡さない
            if (ctx) edit(ctx, TF_ES_SYNC | TF_ES_READ, [this, ctx, &secure](TfEditCookie ec) { secure = is_secure_field(ec, ctx); });
            const u16 reading = secure ? u16() : reconvert_reading(ctx, false, &word);
            for (char16_t c : word) if (c < 0x20) { word.clear(); break; }   // 何行も選んでいるときは、空の欄で開く
            if (word.size() > 64) word.clear();
            const std::wstring args = L"--register " + quote_arg(W(word.empty() ? u16() : reading)) + L" " + quote_arg(W(word));
            const std::wstring exe = (module_dir() / L"shunti_settings.exe").wstring();
            ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
            break;
        }
        case Action::ModelToggle: {
            // 変換モデルを XS3 ⇔ S7 で入れ替えて保存・反映 (切り替えたら音で知らせる)
            user_settings().refresh();   // 設定の画面で変えた分を古い値で書き戻さない
            Settings s = user_settings().get();
            s.model = s.model == "light" ? "standard" : "light";
            save_user_file(L"settings.json", settings_json(s));
            apply_settings();
            MessageBeep(MB_OK);
            break;
        }
        case Action::PressManaged:
        case Action::None: break;
    }
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) {
    PerfScope perf("test_keydown");
    KeyEvent ev;
    *eaten = classify(wp, lp, ev, ctx) != Action::None;
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) {
    KeyEvent ev;
    const auto perf_t0 = std::chrono::steady_clock::now();   // 遅さの計測 (デバッグ用のビルドだけ書き出す。12/06)
    if (voice_.active) {
        const int cmd = voice_key_command(wp, lp);
        if (cmd == 0 && !shunti::is_modifier_vk(shunti::normalize_shortcut_vk(UINT(wp)))) {
            // 文字などのキー: いまの文を確定してから、そのキーを普通に処理する
            ComPtr<ITfContext> vctx(comp_ctx_);
            if (vctx) voice_commit(vctx.Get());
            else voice_drop_state(true);
        }
    }
    if (wp == VK_PACKET && composer_ && composer_->composing()) finish_composition(TF_ES_SYNC);   // 送られた字を、入力中の文の後ろに置く
    if (composer_ && composer_->composing() && comp_ctx_ && ctx && comp_ctx_ != ctx) {
        const HWND old_root = context_root(comp_ctx_);
        if (context_carry_ok(ctx, old_root)) {
            carry_pending_ = true;
            carry_root_ = old_root ? old_root : last_key_root_;
            drop_composition(true);
            const ULONGLONG age = last_key_tick_ ? GetTickCount64() - last_key_tick_ : 0;
            carry_log("key_context", true, age);
        } else {
            carry_pending_ = false;
            finish_composition(TF_ES_SYNC);
            if (composer_ && composer_->composing() && comp_ctx_ && comp_ctx_ != ctx) {
                drop_composition(true);
                composer_->cancel();
                cand_.hide();
                strip_.hide();
            }
        }
    }
    Action a = classify(wp, lp, ev, ctx);
    if (wp != VK_PACKET) {
        if (ctx) press_ctx_ = ctx;
        voice_target::publish(voice_inbox_, ctx ? context_root(ctx) : nullptr);
        // 離した通知が届かずに「押したまま」と覚えたキーを捨てる。Ctrl+S・Ctrl+L などで画面が替わると、Ctrl を離した通知が
        // IME に来ないことがあり、次の Ctrl が押しっぱなしの繰り返しと見なされて長押しが反応しなかった (12/25 ブラウザ・メモ帳)
        for (uint32_t k : press_.down_keys()) {
            // 今のキー自身は、繰り返しでない新しい押下 (lParam の 30 ビット目 = 前は離れていた) なら古い分を捨てる
            if (k == shunti::normalize_shortcut_vk(UINT(wp)) ? (lp & (LPARAM(1) << 30)) != 0 : press_key_physically_down(k)) continue;
            auto rt = press_.feed({k, false, layout_now_ms()});
            if (!rt.empty()) run_press_triggers(rt, ctx ? ctx : press_ctx_.Get());
        }
        auto trigs = press_.feed({UINT(wp), true, layout_now_ms()});
        if (!trigs.empty()) run_press_triggers(trigs, ctx ? ctx : press_ctx_.Get());
        if (press_.has_pending()) press_arm_timer();
        else press_stop_timer();
    }
    if (a == Action::PressManaged) press_eaten_keys_.insert(shunti::normalize_shortcut_vk(UINT(wp)));
    // 確定したあとの Backspace (直したしるし。消した中身は記録しない)
    if (INPUT_LOG_ENABLED && a == Action::None && wp == VK_BACK && composer_ && !composer_->composing() && !secure_ && !composer_->options.private_mode && is_open())
        composer_->log_simple("delchar", "IDLE");
    *eaten = a != Action::None;
    // 何も打っていないときにアプリへ渡したキー (Backspace・Enter・矢印): 文の流れに知らせ、続きの窓を消す
    if (a == Action::None && composer_ && !composer_->composing() && is_open() && to_key_event(wp, lp, ev) && ev.key != Key::Char) {
        composer_->passthrough(ev);
        if (composer_->view().post.empty()) cand_.hide();
    }
    execute_action(a, ctx, ev, wp, lp, perf_t0);
    return S_OK;
}

// ---------------------------------------------------------------- キー配列 (core/layout.h)

std::string TextService::layout_key(LPARAM lp) {
    // 親指キーの割り当て (無変換・空白など) に合わせて読み替えた名前
    return layout_.map_key(shunti::key_name_from_scancode(unsigned((lp >> 16) & 0xFF), ((lp >> 24) & 1) != 0));
}

void TextService::layout_load(const std::string& name) {
    layout_name_ = name;
    layout_ = shunti::Layout();
    layout_down_.clear();
    if (name.empty()) return;
    for (const auto& dir : {user_dir(), module_dir()}) {   // 自分で足した配列 (設定のフォルダ) が先
        std::string t;   // layout_<名前>.bnz (+ .txt)、無ければ古い形の .tsv
        auto rd = [&](const std::string& f, std::string& out) { return read_file(dir / std::wstring(f.begin(), f.end()), out); };
        if (shunti::load_layout_files(rd, name, t) && layout_.load(t)) return;
    }
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext*, WPARAM wp, LPARAM lp, BOOL* eaten) {
    *eaten = (layout_down_.count(layout_key(lp)) || press_eaten_keys_.count(shunti::normalize_shortcut_vk(UINT(wp)))) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) {
    const std::string k = layout_key(lp);
    *eaten = FALSE;
    press_sync();
    if (ctx) press_ctx_ = ctx;
    auto trigs = press_.feed({UINT(wp), false, layout_now_ms()});
    if (!trigs.empty()) run_press_triggers(trigs, ctx ? ctx : press_ctx_.Get());
    if (press_.has_pending()) press_arm_timer();
    else press_stop_timer();
    const bool press_eaten = press_eaten_keys_.erase(shunti::normalize_shortcut_vk(UINT(wp))) > 0;
    if (!layout_down_.count(k)) {
        if (press_eaten) *eaten = TRUE;
        return S_OK;
    }
    layout_down_.erase(k);
    *eaten = TRUE;
    const uint64_t now = layout_now_ms();
    layout_trace("u", k, now);
    layout_apply(ctx, layout_.up(k, now));
    if (layout_.waiting()) layout_arm_timer();
    return S_OK;
}

static thread_local TextService* g_layout_owner = nullptr;   // 時間切れのタイマーの持ち主 (タイマーはスレッドごと)

void TextService::layout_arm_timer() {
    g_layout_owner = this;
    layout_timer_ = SetTimer(nullptr, layout_timer_, UINT(layout_.window_ms + 5), layout_timer_proc);
}

void TextService::layout_stop() {
    if (layout_timer_) KillTimer(nullptr, layout_timer_);
    layout_timer_ = 0;
    layout_ctx_.Reset();
    if (g_layout_owner == this) g_layout_owner = nullptr;
}

void CALLBACK TextService::layout_timer_proc(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    TextService* self = g_layout_owner;
    if (!self) return;
    self->layout_timer_ = 0;
    auto outs = self->layout_.tick(layout_now_ms());
    if (!outs.empty() && self->layout_ctx_) self->layout_apply(self->layout_ctx_.Get(), outs);
    if (self->layout_.waiting()) self->layout_arm_timer();
}

// ライブ変換の「遅延」: 最後の打鍵からこの時間だけ打たなければ変換する
static constexpr UINT LIVE_WAIT_MS = 200;
static thread_local TextService* g_live_owner = nullptr;

void TextService::live_arm(ITfContext* ctx) {
    g_live_owner = this;
    live_ctx_ = ctx;
    live_timer_ = SetTimer(nullptr, live_timer_, LIVE_WAIT_MS, live_timer_proc);
}

static thread_local TextService* g_pos_owner = nullptr;

void TextService::pos_retry(ITfContext* ctx) {
    if (pos_tries_ >= 20 || !ctx) return;   // 1 回の打鍵につき最大 20 回 (約 0.6 秒)
    pos_tries_++;
    g_pos_owner = this;
    pos_ctx_ = ctx;
    pos_timer_ = SetTimer(nullptr, pos_timer_, 30, pos_timer_proc);
}

void CALLBACK TextService::pos_timer_proc(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    TextService* self = g_pos_owner;
    if (!self) return;
    self->pos_timer_ = 0;
    ComPtr<ITfContext> keep = self->pos_ctx_;
    self->pos_ctx_.Reset();
    if (!keep || !self->composer_ || !self->comp_) return;
    self->edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READ, [self, keep](TfEditCookie ec) {
        if (self->composer_ && self->comp_) self->update_candidates(ec, keep.Get(), self->composer_->view());
    });
}

void TextService::pos_stop() {
    if (pos_timer_) KillTimer(nullptr, pos_timer_);
    pos_timer_ = 0;
    pos_ctx_.Reset();
    if (g_pos_owner == this) g_pos_owner = nullptr;
}

void TextService::live_stop() {
    if (live_timer_) KillTimer(nullptr, live_timer_);
    live_timer_ = 0;
    live_ctx_.Reset();
    if (g_live_owner == this) g_live_owner = nullptr;
}

void CALLBACK TextService::live_timer_proc(HWND, UINT, UINT_PTR id, DWORD) {
    PerfScope perf("live_timer");
    KillTimer(nullptr, id);
    TextService* self = g_live_owner;
    if (!self) return;
    self->live_timer_ = 0;
    ComPtr<ITfContext> keep = self->live_ctx_;
    if (!keep) return;
    self->edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [self, keep](TfEditCookie ec) {
        if (self->composer_ && self->composer_->flush_live()) self->apply(ec, keep.Get());
    });
}

// 配列で決まった字・打鍵を入れる。英字の配列は英字としてローマ字へ、かなの配列はかなのまま。
// BS・Enter・矢印は、打っている間はこちらで、何も打っていないときはアプリへ (キーを送り直す)
void TextService::layout_apply(ITfContext* ctx, const std::vector<shunti::Layout::Out>& outs) {
    if (outs.empty() || !ctx) return;
    if (composer_ && !composer_->composing()) cache_caret(ctx);
    ComPtr<ITfContext> keep(ctx);
    const bool letters = layout_.kind() == shunti::Layout::Kind::Letters || layout_.kind() == shunti::Layout::Kind::Romaji;   // ACT・SKY の読み替えた字もローマ字に
    edit(ctx, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, outs, letters](TfEditCookie ec) {
        std::vector<WORD> to_app;   // 何も打っていないときの BS・Enter・矢印 (アプリへ送り直す)
        if (!composer_) return;
        for (const auto& o : outs) {
            if (!composer_->composing()) { begin_input(ec, keep.Get()); layout_units_.clear(); layout_units_ok_ = true; }
            if (!o.text.empty()) {
                if (o.unit.empty()) layout_units_ok_ = false;
                else layout_units_.push_back(o.unit);
                if (letters) {
                    for (char16_t c : o.text) {
                        KeyEvent ev;
                        ev.key = Key::Char;
                        ev.ch = c;
                        composer_->press(ev);
                    }
                } else {
                    composer_->type_kana(o.text);
                }
                continue;
            }
            KeyEvent ev;
            WORD vk = 0;
            if (o.key == "bs") { ev.key = Key::Backspace; vk = VK_BACK; if (!layout_units_.empty()) layout_units_.pop_back(); }
            else if (o.key == "enter") { ev.key = Key::Enter; vk = VK_RETURN; }
            else if (o.key == "left") { ev.key = Key::Left; vk = VK_LEFT; }
            else if (o.key == "right") { ev.key = Key::Right; vk = VK_RIGHT; }
            else if (o.key == "space") { ev.key = Key::Space; vk = VK_SPACE; }
            else if (o.key == "henkan") { ev.key = Key::Henkan; }
            else if (o.key == "muhenkan") {
                ev.key = Key::Muhenkan;
                if (!composer_->composing()) { vk = 0; to_app.push_back(0xFFFF); continue; }
            } else continue;
            if (composer_->will_handle(ev)) composer_->press(ev);
            else if (vk) to_app.push_back(vk);
        }
        apply(ec, keep.Get());
        for (WORD vk : to_app) {
        if (vk == 0xFFFF) { set_open(false); remember_app_open(false); if (user_settings().get().mode_tip) mode_tip::show(false, nullptr); continue; }   // 親指の無変換を単独で: 日本語入力をオフ
        INPUT in[2] = {};
        in[0].type = in[1].type = INPUT_KEYBOARD;
        in[0].ki.wVk = in[1].ki.wVk = vk;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
        }
    });
}


STDMETHODIMP TextService::OnPreservedKey(ITfContext* ctx, REFGUID, BOOL* eaten) {
    set_open(!is_open());
    remember_app_open(is_open());
    show_mode_tip(ctx);
    *eaten = TRUE;
    return S_OK;
}

// ---------------------------------------------------------------- 入力欄への反映

HRESULT TextService::edit(ITfContext* ctx, DWORD flags, std::function<void(TfEditCookie)> fn) {
    PerfScope perf("edit_request");
    if (!ctx) return E_INVALIDARG;
    auto* es = new EditSession(static_cast<ITfKeyEventSink*>(this), std::move(fn));
    HRESULT hr = E_FAIL;
    HRESULT r = ctx->RequestEditSession(cid_, es, flags, &hr);
    es->Release();
    return FAILED(r) ? r : hr;
}

u16 TextService::read_left_context(TfEditCookie ec, ITfContext* ctx) {
    TF_SELECTION sel = {};
    ULONG n = 0;
    if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) || n == 0 || !sel.range) return u16();
    ComPtr<ITfRange> r;
    r.Attach(sel.range);
    r->Collapse(ec, TF_ANCHOR_START);
    LONG moved = 0;
    r->ShiftStart(ec, -CTX_CHARS, &moved, nullptr);
    WCHAR buf[CTX_CHARS + 8];
    ULONG got = 0;
    if (FAILED(r->GetText(ec, 0, buf, CTX_CHARS + 8, &got))) return u16();
    return u16(reinterpret_cast<const char16_t*>(buf), got);
}

void TextService::set_attributes(TfEditCookie ec, ITfContext* ctx, ITfRange* comp_range, const View& v) {
    ComPtr<ITfProperty> prop;
    if (FAILED(ctx->GetProperty(GUID_PROP_ATTRIBUTE, &prop))) return;
    prop->Clear(ec, comp_range);
    for (auto& sp : v.spans) {
        TfGuidAtom atom = sp.kind == SpanKind::Input ? atom_input_ : sp.kind == SpanKind::Converted ? atom_converted_
                        : sp.kind == SpanKind::Corrected ? atom_corrected_ : atom_focused_;
        if (atom == TF_INVALID_GUIDATOM) continue;
        ComPtr<ITfRange> r;
        if (FAILED(comp_range->Clone(&r))) continue;
        LONG moved = 0;
        r->Collapse(ec, TF_ANCHOR_START);
        r->ShiftEnd(ec, sp.start + sp.len, &moved, nullptr);
        r->ShiftStart(ec, sp.start, &moved, nullptr);
        VARIANT var;
        VariantInit(&var);
        var.vt = VT_I4;
        var.lVal = LONG(atom);
        prop->SetValue(ec, r.Get(), &var);
    }
}

void TextService::end_composition(TfEditCookie ec, ITfContext* ctx) {
    if (!comp_) return;
    ITfComposition* old = comp_;
    comp_ = nullptr;
    if (comp_ctx_) { comp_ctx_->Release(); comp_ctx_ = nullptr; }
    ComPtr<ITfRange> r;
    if (SUCCEEDED(old->GetRange(&r))) {
        ComPtr<ITfProperty> prop;
        if (SUCCEEDED(ctx->GetProperty(GUID_PROP_ATTRIBUTE, &prop))) prop->Clear(ec, r.Get());
    }
    old->EndComposition(ec);
    old->Release();
}

void TextService::apply(TfEditCookie ec, ITfContext* ctx) {
    u16 commit = composer_->take_commit();
    const View& v = composer_->view();
    auto set_caret = [&](ITfRange* at) {
        TF_SELECTION sel = {};
        sel.range = at;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        ctx->SetSelection(ec, 1, &sel);
    };

    // 確定する文: 入力中の文字があればそれを置き換えて終わらせる。無ければカーソルの所に入れる
    if (!commit.empty()) {
        if (comp_) {
            ComPtr<ITfRange> r;
            if (SUCCEEDED(comp_->GetRange(&r))) {
                r->SetText(ec, 0, W(commit), LONG(commit.size()));
                ComPtr<ITfRange> end;
                if (SUCCEEDED(r->Clone(&end))) {
                    end->Collapse(ec, TF_ANCHOR_END);
                    set_caret(end.Get());
                }
            }
            end_composition(ec, ctx);
        } else {
            ComPtr<ITfInsertAtSelection> ins;
            ComPtr<ITfRange> r;
            if (SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(&ins))) &&
                SUCCEEDED(ins->InsertTextAtSelection(ec, 0, W(commit), LONG(commit.size()), &r)) && r) {
                r->Collapse(ec, TF_ANCHOR_END);
                set_caret(r.Get());
            }
        }
    }

    // 入力中の文字
    if (!v.text.empty()) {
        if (!comp_) {
            ComPtr<ITfInsertAtSelection> ins;
            ComPtr<ITfRange> r;
            ComPtr<ITfContextComposition> cc;
            if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&ins))) ||
                FAILED(ins->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, &r)) || !r ||
                FAILED(ctx->QueryInterface(IID_PPV_ARGS(&cc))) ||
                FAILED(cc->StartComposition(ec, r.Get(), static_cast<ITfCompositionSink*>(this), &comp_)) || !comp_) {
                comp_ = nullptr;
                composer_->cancel();   // 見えない入力を次の欄に持ち越さない
                cand_.hide();
                strip_.hide();
                return;
            }
            comp_ctx_ = ctx;
            comp_ctx_->AddRef();
        }
        ComPtr<ITfRange> r;
        if (FAILED(comp_->GetRange(&r))) return;
        r->SetText(ec, 0, W(v.text), LONG(v.text.size()));
        set_attributes(ec, ctx, r.Get(), v);
        ComPtr<ITfRange> c;
        if (SUCCEEDED(r->Clone(&c))) {
            LONG moved = 0;
            c->Collapse(ec, TF_ANCHOR_START);
            c->ShiftStart(ec, v.caret, &moved, nullptr);
            c->Collapse(ec, TF_ANCHOR_START);
            set_caret(c.Get());
        }
    } else if (comp_) {
        ComPtr<ITfRange> r;
        if (SUCCEEDED(comp_->GetRange(&r))) r->SetText(ec, 0, L"", 0);
        end_composition(ec, ctx);
    }
    pos_tries_ = 0;   // 打鍵ごとに配置待ちの取り直しを数え直す
    update_candidates(ec, ctx, v);
    if (composer_->live_waiting()) live_arm(ctx);
    if (!commit.empty() && !composer_->composing()) cache_caret(ctx);   // 確定の後でキャレットの位置を覚え直す
}

// 候補の窓の置き場所が取れなかったとき (Firefox は配置が決まるまで位置を教えず、キャレットも知らせない: 窓が左上の隅に出た。
// ブログの報告 2026-10-18): キャレット → 同じ窓で最後に取れた位置 → 入力している窓の下の辺り、の順に。取れた位置は覚えておく
void TextService::place_fallback(bool ok, RECT& rc, HWND hwnd) {
    if (ok && (rc.left != 0 || rc.top != 0)) {
        last_rc_ = rc;
        last_rc_root_ = GetAncestor(hwnd, GA_ROOT);
        return;
    }
    GUITHREADINFO gi = {sizeof gi};
    if (GetGUIThreadInfo(0, &gi) && gi.hwndCaret && (gi.rcCaret.right > gi.rcCaret.left || gi.rcCaret.bottom > gi.rcCaret.top)) {
        rc = gi.rcCaret;
        MapWindowPoints(gi.hwndCaret, nullptr, reinterpret_cast<POINT*>(&rc), 2);
        return;
    }
    // IMM32 の候補窓・入力窓の位置 (アプリが ImmSetCandidateWindow・ImmSetCompositionWindow で決めたもの)。Zed の GPUI で作った
    // アプリ (Discord の新しいクライアント phoenix。窓のクラス Zed::Window) は TSF で位置を教えず、ここにだけ置く (12/15。MS-IME はこれで正しく出る)
    {
        HWND fw = gi.hwndFocus ? gi.hwndFocus : (hwnd ? hwnd : GetFocus());
        if (HIMC himc = fw ? ImmGetContext(fw) : nullptr) {
            bool got = false;
            CANDIDATEFORM cf = {};
            if (ImmGetCandidateWindow(himc, 0, &cf) && (cf.dwStyle & (CFS_CANDIDATEPOS | CFS_EXCLUDE))) {
                if ((cf.dwStyle & CFS_EXCLUDE) && cf.rcArea.bottom > cf.rcArea.top) rc = cf.rcArea;
                else rc = {cf.ptCurrentPos.x, cf.ptCurrentPos.y - 20, cf.ptCurrentPos.x + 1, cf.ptCurrentPos.y};
                got = true;
            } else {
                COMPOSITIONFORM co = {};
                if (ImmGetCompositionWindow(himc, &co) && co.dwStyle != CFS_DEFAULT) {
                    rc = {co.ptCurrentPos.x, co.ptCurrentPos.y, co.ptCurrentPos.x + 1, co.ptCurrentPos.y + 20};
                    if ((co.dwStyle & CFS_RECT) == 0 || co.rcArea.bottom <= co.rcArea.top) {}
                    got = true;
                }
            }
            ImmReleaseContext(fw, himc);
            if (got && (rc.left != 0 || rc.top != 0)) {
                MapWindowPoints(fw, nullptr, reinterpret_cast<POINT*>(&rc), 2);
                last_rc_ = rc;
                last_rc_root_ = GetAncestor(fw, GA_ROOT);
                return;
            }
        }
    }
    // アクセシビリティのキャレット (MSAA の OBJID_CARET)。Chromium・Electron のアプリ (Discord など) は TSF で位置を教えず、
    // Win32 のキャレットも持たないが、ここでは文字を打つ位置を教える (12/15 Discord で窓が画面の左下に出た)
    {
        HWND fw = gi.hwndFocus ? gi.hwndFocus : (hwnd ? hwnd : GetFocus());
        IAccessible* acc = nullptr;
        if (fw && SUCCEEDED(AccessibleObjectFromWindow(fw, DWORD(OBJID_CARET), IID_IAccessible, reinterpret_cast<void**>(&acc))) && acc) {
            long x = 0, y = 0, w = 0, h = 0;
            VARIANT self;
            VariantInit(&self);
            self.vt = VT_I4;
            self.lVal = CHILDID_SELF;
            const bool got = SUCCEEDED(acc->accLocation(&x, &y, &w, &h, self)) && (w > 0 || h > 0) && (x != 0 || y != 0);
            acc->Release();
            if (got) {
                rc = {x, y, x + std::max(1L, w), y + h};
                last_rc_ = rc;
                last_rc_root_ = GetAncestor(fw, GA_ROOT);
                return;
            }
        }
    }
    HWND root = GetAncestor(hwnd ? hwnd : GetForegroundWindow(), GA_ROOT);
    if (root && root == last_rc_root_ && (last_rc_.left != 0 || last_rc_.top != 0)) { rc = last_rc_; return; }
    RECT w = {};
    if (root && GetWindowRect(root, &w)) {   // 窓の下の方の左寄り
        const int x = w.left + (w.right - w.left) / 4, y = w.bottom - (w.bottom - w.top) / 4;
        rc = {x, y - 20, x + 1, y};
    }
}

namespace {

bool pos_rect_nonempty(const RECT& r) { return r.right > r.left || r.bottom > r.top; }

LONG pos_span_gap(LONG a0, LONG a1, LONG b0, LONG b1) {
    if (a1 < b0) return b0 - a1;
    if (b1 < a0) return a0 - b1;
    return 0;
}

LONG pos_line_height(const RECT& sel, const RECT& range, const RECT* cache = nullptr) {
    if (sel.bottom > sel.top) return sel.bottom - sel.top;
    if (range.bottom > range.top) return range.bottom - range.top;
    if (cache && cache->bottom > cache->top) return cache->bottom - cache->top;
    return 1;
}

bool pos_cache_usable(HWND hwnd, const RECT& cache, HWND cache_root) {
    if (!cache_root || !pos_rect_nonempty(cache)) return false;
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    return root && root == cache_root;
}

bool pos_in_monitor(const RECT& r, HWND hwnd) {
    MONITORINFO mi = {sizeof mi};
    HMONITOR mon = MonitorFromWindow(hwnd ? hwnd : GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);
    if (!mon || !GetMonitorInfoW(mon, &mi)) return true;
    RECT hit;
    return IntersectRect(&hit, &r, &mi.rcMonitor) != FALSE;
}

bool pos_in_window(const RECT& r, HWND root) {
    RECT w = {};
    if (!root || !GetWindowRect(root, &w)) return true;
    const POINT c = {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    return PtInRect(&w, c) != FALSE;
}

std::string pos_rect_text(const RECT& r) {
    char b[96];
    snprintf(b, sizeof b, "(%ld,%ld,%ld,%ld)", r.left, r.top, r.right, r.bottom);
    return b;
}

std::string pos_hr_text(HRESULT hr) {
    char b[24];
    snprintf(b, sizeof b, "0x%08lX", (unsigned long)hr);
    return b;
}

std::string pos_class_text(HWND hwnd) {
    if (!hwnd) return "";
    wchar_t b[256] = {};
    if (!GetClassNameW(hwnd, b, 256)) return "";
    return to_utf8(u16(reinterpret_cast<const char16_t*>(b)));
}

// 選択範囲 (キャレット) の画面上の四角を取る。got = 選択範囲が取れたか (GetTextExt の結果は hr)
HRESULT selection_rect(TfEditCookie ec, ITfContext* ctx, ITfContextView* view, RECT& rc, bool* got = nullptr) {
    if (got) *got = false;
    rc = {};
    if (!ctx || !view) return E_FAIL;
    TF_SELECTION sel = {};
    ULONG n = 0;
    if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) || n != 1 || !sel.range) return E_FAIL;
    if (got) *got = true;
    BOOL clipped = FALSE;
    const HRESULT hr = view->GetTextExt(ec, sel.range, &rc, &clipped);
    sel.range->Release();
    return hr;
}

// 入力中の文字の幅 (フォントは既定の GUI フォント。選択範囲の高さに合わせて拡大する)。取れなければ 0
LONG measure_text_width(const char16_t* s, size_t n, LONG line_h) {
    if (!s || !n) return 0;
    HDC dc = GetDC(nullptr);
    if (!dc) return 0;
    HGDIOBJ old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SIZE sz = {};
    const BOOL got = GetTextExtentPoint32W(dc, reinterpret_cast<const wchar_t*>(s), int(n), &sz);
    TEXTMETRICW tm = {};
    const BOOL got_tm = GetTextMetricsW(dc, &tm);
    if (old && old != HGDI_ERROR) SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    if (!got || sz.cx <= 0) return 0;
    LONG w = sz.cx;
    if (got_tm && tm.tmHeight > 0 && line_h > 0) w = MulDiv(w, int(line_h), int(tm.tmHeight));
    return w;
}

// 位置の四角。range = 入力中の範囲から取ったもの、sel = 選択範囲 (キャレット) から取ったもの、used = 最後に使うもの
struct PosRects {
    HRESULT hr_range = E_FAIL;
    RECT range = {};
    HRESULT hr_sel = E_FAIL;
    RECT sel = {};
    RECT used = {};
    bool ok = false;
    bool from_sel = false;
    bool from_cache = false;
    bool converted = false;
};

// range の四角が使えるか見て、だめなら選択範囲の四角から作る。left_shift = 選択位置から左へ戻す幅 (候補の窓は文節の頭にそろえる)
// 入力中はどちらも取れないことがあるので、そのときは (同じ窓なら) 入力前に覚えたキャレットの四角を composition の頭として使う
PosRects resolve_position(HRESULT hr_range, const RECT& range, HRESULT hr_sel, const RECT& sel,
                          HWND hwnd, LONG left_shift, LONG near_x,
                          const RECT* cache = nullptr, HWND cache_root = nullptr, LONG cache_shift = 0) {
    PosRects p;
    p.hr_range = hr_range;
    p.range = range;
    p.hr_sel = hr_sel;
    p.sel = sel;
    p.used = range;

    const bool range_ok = hr_range == S_OK && pos_rect_nonempty(range);
    const bool sel_ok = hr_sel == S_OK && pos_rect_nonempty(sel);
    if (!range_ok && !sel_ok && cache && pos_cache_usable(hwnd, *cache, cache_root)) {
        p.used = *cache;
        p.used.left += cache_shift;
        p.used.right += cache_shift;
        p.ok = true;
        p.from_cache = true;
        return p;
    }
    if (!sel_ok) {
        p.ok = range_ok && pos_in_monitor(range, hwnd);
        return p;
    }

    const LONG lh = pos_line_height(sel, range);
    bool usable = range_ok;

    // クライアント座標 (窓の中の座標) で返してくるアプリ: 窓の左上を足すと選択範囲の四角にそろうなら直す
    if (usable && hwnd && IsWindow(hwnd)) {
        POINT origin = {0, 0};
        if (ClientToScreen(hwnd, &origin) && (origin.x != 0 || origin.y != 0)) {
            const RECT t = {range.left + origin.x, range.top + origin.y, range.right + origin.x, range.bottom + origin.y};
            const LONG orig_v = pos_span_gap(range.top, range.bottom, sel.top, sel.bottom);
            const LONG trans_v = pos_span_gap(t.top, t.bottom, sel.top, sel.bottom);
            const LONG orig_h = pos_span_gap(range.left, range.right, sel.left, sel.right);
            const LONG trans_h = pos_span_gap(t.left, t.right, sel.left, sel.right);
            const LONG tol_x = std::max(lh, near_x);
            const bool vert_fixed = trans_v <= lh && orig_v > lh;
            const bool horiz_match = trans_h <= tol_x && trans_h < orig_h;
            if (trans_v <= lh && (vert_fixed || horiz_match)) {
                p.used = t;
                p.converted = true;
            }
        }
    }

    if (usable) {
        usable = pos_rect_nonempty(p.used) && pos_in_monitor(p.used, hwnd);
        if (usable && pos_span_gap(p.used.top, p.used.bottom, sel.top, sel.bottom) > 2 * lh) usable = false;
        if (usable) {
            HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
            if (root && pos_in_window(sel, root) && !pos_in_window(p.used, root)) usable = false;
        }
    }

    if (usable) {
        p.ok = true;
        return p;
    }

    // 選択範囲の四角から作る (候補の窓: 上下は選択範囲と同じ、左は選択位置から入力中の残りの幅だけ戻す)
    p.used = sel;
    p.used.left -= left_shift;
    p.ok = true;
    p.from_sel = true;
    p.converted = false;
    return p;
}

// 縦書きの行の幅 (字の送りの向きの長さを測るときの、字の大きさの代わり)
LONG pos_column_width(const RECT& sel, const RECT& range, const RECT* cache) {
    for (const RECT* r : {&sel, &range, cache})
        if (r && r->right - r->left > 1) return r->right - r->left;
    return 1;
}

// 縦書きのときの resolve_position。字は上から下へ進むので、選択位置から戻す・頭から進めるのは縦の向き (up_shift・cache_shift)
PosRects resolve_vertical(HRESULT hr_range, const RECT& range, HRESULT hr_sel, const RECT& sel, HWND hwnd, LONG up_shift,
                          const RECT* cache, HWND cache_root, LONG cache_shift) {
    PosRects p;
    p.hr_range = hr_range;
    p.range = range;
    p.hr_sel = hr_sel;
    p.sel = sel;
    p.used = range;
    if (hr_range == S_OK && pos_rect_nonempty(range) && pos_in_monitor(range, hwnd)) {
        p.ok = true;
    } else if (hr_sel == S_OK && pos_rect_nonempty(sel)) {
        p.used = sel;
        p.used.top -= up_shift;
        p.ok = p.from_sel = true;
    } else if (cache && pos_cache_usable(hwnd, *cache, cache_root)) {
        p.used = *cache;
        p.used.top += cache_shift;
        p.used.bottom += cache_shift;
        p.ok = p.from_cache = true;
    }
    return p;
}

// 縦書きで、候補の窓などが避ける四角。head から下はこれから字が続く所なので画面の下の端まで、
// 入力中の字が次の列へ折り返しているときはその列まで広げる。from = 入力中の字の頭から何字目を head にしたか
RECT vertical_line(TfEditCookie ec, ITfContextView* view, ITfRange* range, LONG from, const PosRects& p, RECT head) {
    ComPtr<ITfRange> rest;
    if (view && range && p.ok && !p.from_sel && !p.from_cache && SUCCEEDED(range->Clone(&rest))) {
        LONG moved = 0;
        BOOL clipped = FALSE;
        RECT rc = {};
        rest->ShiftStart(ec, from, &moved, nullptr);
        if (view->GetTextExt(ec, rest.Get(), &rc, &clipped) == S_OK) head = widen_to_columns(head, rc);
    }
    MONITORINFO mi = {sizeof mi};
    if (GetMonitorInfoW(MonitorFromRect(&head, MONITOR_DEFAULTTONEAREST), &mi)) head.bottom = std::max(head.bottom, mi.rcWork.bottom);
    return head;
}

// デバッグ用のビルド (SHUNTI_INPUT_LOG) だけ、位置取りの値を %APPDATA%\shunti IME\debug_input_log.jsonl に書く
void log_position(const std::wstring& app, const char* op, const PosRects& p, const RECT& final_rc, HWND hwnd, bool hidden = false) {
    if constexpr (INPUT_LOG_ENABLED) {
        HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
        std::string x = "op=";
        x += op;
        x += " app=" + to_utf8(u16(reinterpret_cast<const char16_t*>(app.c_str())));
        x += " class=" + pos_class_text(root ? root : hwnd);
        x += " range_hr=" + pos_hr_text(p.hr_range);
        x += " range=" + pos_rect_text(p.range);
        x += " sel_hr=" + pos_hr_text(p.hr_sel);
        x += " sel=" + pos_rect_text(p.sel);
        x += " used=" + pos_rect_text(final_rc);
        x += " from=";
        x += p.from_cache ? "cache" : (p.from_sel ? "sel" : (p.converted ? "client" : (p.ok ? "range" : "fallback")));
        if (hidden) x += " hidden=1";
        input_log_simple("pos", x);
    }
}

}  // namespace

// 選択範囲 (キャレット) の四角を覚える (キャレットの左の文の長さと時刻も)
void TextService::remember_caret(TfEditCookie ec, ITfContext* ctx, ITfContextView* view, const RECT& rc) {
    if (!ctx || !pos_rect_nonempty(rc)) return;
    HWND hwnd = nullptr;
    if (view) view->GetWnd(&hwnd);
    if (!hwnd) hwnd = GetFocus();
    const HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    if (!root) return;
    caret_rc_ = rc;
    caret_root_ = root;
    caret_text_len_ = read_left_context(ec, ctx).size();
    caret_at_ = GetTickCount64();
}

// 入力中でないとき (入力前・確定後・フォーカス・切り替え) にキャレットの四角を取って覚える。
// 同期で取れなければ (TF_E_SYNCHRONOUS) 非同期の読み取りで取り直す (確定の編集の後で走る)
void TextService::cache_caret(ITfContext* ctx) {
    if (!ctx || (composer_ && composer_->composing())) return;
    ComPtr<ITfContext> keep(ctx);
    auto got = std::make_shared<bool>(false);
    edit(keep.Get(), TF_ES_SYNC | TF_ES_READ, [this, keep, got](TfEditCookie ec) {
        if (composer_ && composer_->composing()) return;
        ComPtr<ITfContextView> view;
        if (FAILED(keep->GetActiveView(&view)) || !view) return;
        RECT rc = {};
        if (selection_rect(ec, keep.Get(), view.Get(), rc) != S_OK || !pos_rect_nonempty(rc)) return;
        remember_caret(ec, keep.Get(), view.Get(), rc);
        *got = true;
    });
    if (*got) return;
    // 同期が断られた (TF_E_SYNCHRONOUS) か取れなかった: 非同期の読み取りで取り直す (確定の編集の後で走る)
    edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READ, [this, keep](TfEditCookie ec) {
        if (composer_ && composer_->composing()) return;
        ComPtr<ITfContextView> view;
        if (FAILED(keep->GetActiveView(&view)) || !view) return;
        RECT rc = {};
        if (selection_rect(ec, keep.Get(), view.Get(), rc) != S_OK || !pos_rect_nonempty(rc)) return;
        remember_caret(ec, keep.Get(), view.Get(), rc);
    });
}

// 打った綴りの帯を入力中の字の頭の上に (入力中はいつも出す。詳細設定で切れる)
void TextService::update_strip(TfEditCookie ec, ITfContext* ctx, const View& v) {
    if (!comp_ || v.typed.empty() || !user_settings().get().typed_strip) { strip_.hide(); return; }
    ComPtr<ITfContextView> view;
    ComPtr<ITfRange> r, a;
    RECT range_rc = {}, sel_rc = {};
    BOOL clipped = FALSE;
    HWND hwnd = nullptr;
    HRESULT hr_range = E_FAIL, hr_sel = E_FAIL;
    if (SUCCEEDED(ctx->GetActiveView(&view))) {
        view->GetWnd(&hwnd);
        hr_sel = selection_rect(ec, ctx, view.Get(), sel_rc);
        if (SUCCEEDED(comp_->GetRange(&r)) && SUCCEEDED(r->Clone(&a))) {
            LONG moved = 0;
            a->Collapse(ec, TF_ANCHOR_START);
            a->ShiftEnd(ec, 1, &moved, nullptr);
            hr_range = view->GetTextExt(ec, a.Get(), &range_rc, &clipped);
        }
    }
    if (!hwnd) hwnd = GetFocus();
    const bool cache_ok = pos_cache_usable(hwnd, caret_rc_, caret_root_);
    const LONG lh = strip_.vertical ? pos_column_width(sel_rc, range_rc, cache_ok ? &caret_rc_ : nullptr)
        : pos_line_height(sel_rc, range_rc, cache_ok ? &caret_rc_ : nullptr);
    const LONG near_x = measure_text_width(v.text.c_str(), v.text.size(), lh);
    const PosRects p = strip_.vertical
        ? resolve_vertical(hr_range, range_rc, hr_sel, sel_rc, hwnd, near_x, &caret_rc_, caret_root_, 0)
        : resolve_position(hr_range, range_rc, hr_sel, sel_rc, hwnd, 0, near_x, &caret_rc_, caret_root_, 0);
    RECT rc = p.used;
    place_fallback(p.ok, rc, hwnd);
    if (strip_.vertical) rc = vertical_line(ec, view.Get(), r.Get(), 0, p, rc);
    log_position(app_name(), "strip", p, rc, hwnd);
    strip_.show(v.typed, v.typed_fixed, v.typed_mark, rc, hwnd, v.typed_heat);
}

void TextService::update_candidates(TfEditCookie ec, ITfContext* ctx, const View& v) {
    if (!v.notice.empty()) notice_ctx_ = ctx;
    else notice_ctx_.Reset();
    const std::wstring notice = format_notice(v);
    cand_.vertical = strip_.vertical = is_vertical_writing(ec, ctx, GetFocus());
    if (cand_.vertical) cand_.avoid = {};   // 帯を出さないときに、前に出した帯の四角を避けない
    // 確定した後の文の流れの続き (お疲れ様です -> 。 -> 本日の進捗報告です。): カーソルの所に小さく。Tab かクリックで入れる
    if (!comp_) strip_.hide();
    if (!comp_ && !v.post.empty()) {
        ComPtr<ITfContextView> view;
        RECT sel_rc = {};
        HWND hwnd = nullptr;
        HRESULT hr_sel = E_FAIL;
        if (SUCCEEDED(ctx->GetActiveView(&view))) {
            bool got = false;
            hr_sel = selection_rect(ec, ctx, view.Get(), sel_rc, &got);
            if (got) {
                view->GetWnd(&hwnd);
                if (hr_sel == S_OK && pos_rect_nonempty(sel_rc)) remember_caret(ec, ctx, view.Get(), sel_rc);
            }
        }
        if (!hwnd) hwnd = GetFocus();
        const PosRects p = resolve_position(hr_sel, sel_rc, hr_sel, sel_rc, hwnd, 0, 0);
        RECT rc = p.used;
        place_fallback(p.ok, rc, hwnd);
        log_position(app_name(), "post", p, rc, hwnd);
        post_ctx_ = ctx;
        cand_.label = T(130);
        cand_.set_tree({}, -1, -1);
        cand_.show({}, -1, rc, hwnd, v.post, -1, {}, {}, notice);
        return;
    }
    cand_.label.clear();
    update_strip(ec, ctx, v);
    const bool has_cand = comp_ && ((v.cand_open && !v.cands.empty()) || !v.sugg.empty() || !v.tree.empty());
    if (!has_cand && notice.empty()) { cand_.hide(); return; }
    if (!comp_) {   // 候補の窓が無いときは、カーソルのすぐ下に知らせだけの小さな窓を出す
        ComPtr<ITfContextView> view;
        RECT sel_rc = {};
        HWND hwnd = nullptr;
        HRESULT hr_sel = E_FAIL;
        if (SUCCEEDED(ctx->GetActiveView(&view))) {
            bool got = false;
            hr_sel = selection_rect(ec, ctx, view.Get(), sel_rc, &got);
            if (got) {
                view->GetWnd(&hwnd);
                if (hr_sel == S_OK && pos_rect_nonempty(sel_rc)) remember_caret(ec, ctx, view.Get(), sel_rc);
            }
        }
        if (!hwnd) hwnd = GetFocus();
        const PosRects p = resolve_position(hr_sel, sel_rc, hr_sel, sel_rc, hwnd, 0, 0);
        RECT rc = p.used;
        place_fallback(p.ok, rc, hwnd);
        log_position(app_name(), "notice", p, rc, hwnd);
        cand_.label.clear();
        cand_.set_tree({}, -1, -1);
        cand_.show({}, -1, rc, hwnd, {}, -1, {}, {}, notice);
        return;
    }
    // 候補の木があるときは、木の頭を入力中の文字の頭にそろえる (窓を文字の頭の下に出す)
    const int at = v.tree.empty() ? v.anchor : 0;
    ComPtr<ITfContextView> view;
    ComPtr<ITfRange> r, a;
    RECT range_rc = {}, sel_rc = {};
    BOOL clipped = FALSE;
    HWND hwnd = nullptr;
    HRESULT hr_range = E_FAIL, hr_sel = E_FAIL;
    if (SUCCEEDED(ctx->GetActiveView(&view))) {
        view->GetWnd(&hwnd);
        hr_sel = selection_rect(ec, ctx, view.Get(), sel_rc);
        if (SUCCEEDED(comp_->GetRange(&r)) && SUCCEEDED(r->Clone(&a))) {
            LONG moved = 0;
            a->Collapse(ec, TF_ANCHOR_START);
            a->ShiftEnd(ec, at + 1, &moved, nullptr);
            a->ShiftStart(ec, at, &moved, nullptr);
            hr_range = view->GetTextExt(ec, a.Get(), &range_rc, &clipped);
            // 配置がまだ決まっていない (TS_E_NOLAYOUT): 少し待って取り直す。取れるまでは最後に取れた位置などで出しておく
            if (hr_range == TS_E_NOLAYOUT) pos_retry(ctx);
            else pos_tries_ = 0;
            // この窓でまだ一度も位置が取れていなければ、取り直しを待つ間は出さない (最初の 1 回だけ画面の左下に出た。12/15)
            // ただし入力前に覚えたキャレットの四角が使えるなら、待つ間もそこに出す
            const bool range_ok = hr_range == S_OK && pos_rect_nonempty(range_rc);
            const bool sel_ok = hr_sel == S_OK && pos_rect_nonempty(sel_rc);
            const bool use_cache = !range_ok && !sel_ok && pos_cache_usable(hwnd, caret_rc_, caret_root_);
            if (hr_range == TS_E_NOLAYOUT && pos_tries_ < 20 && hwnd && GetAncestor(hwnd, GA_ROOT) != last_rc_root_ && !use_cache) {
                cand_.hide();
                strip_.hide();
                PosRects p;
                p.hr_range = hr_range;
                p.range = range_rc;
                p.hr_sel = hr_sel;
                p.sel = sel_rc;
                log_position(app_name(), "cand", p, RECT{}, hwnd, true);
                return;
            }
        }
    }
    if (!hwnd) hwnd = GetFocus();
    const bool cache_ok = pos_cache_usable(hwnd, caret_rc_, caret_root_);
    const LONG lh = cand_.vertical ? pos_column_width(sel_rc, range_rc, cache_ok ? &caret_rc_ : nullptr)
        : pos_line_height(sel_rc, range_rc, cache_ok ? &caret_rc_ : nullptr);
    const size_t from = size_t(std::max(0, std::min<int>(at, int(v.text.size()))));
    const LONG left_shift = measure_text_width(v.text.c_str() + from, v.text.size() - from, lh);
    const LONG cache_shift = measure_text_width(v.text.c_str(), from, lh);
    const LONG near_x = left_shift + lh;
    const PosRects p = cand_.vertical
        ? resolve_vertical(hr_range, range_rc, hr_sel, sel_rc, hwnd, left_shift, &caret_rc_, caret_root_, cache_shift)
        : resolve_position(hr_range, range_rc, hr_sel, sel_rc, hwnd, left_shift, near_x, &caret_rc_, caret_root_, cache_shift);
    RECT rc = p.used;
    place_fallback(p.ok, rc, hwnd);
    if (cand_.vertical) rc = vertical_line(ec, view.Get(), r.Get(), at, p, rc);
    log_position(app_name(), "cand", p, rc, hwnd);
    cand_.set_tree(v.tree, v.tree_rs, v.tree_re, v.cand_short, v.cand_scores, v.cand_fork);
    cand_.avoid = strip_.shown_rect();
    cand_.show(v.cand_open ? v.cands : std::vector<u16>{}, v.cand_sel, rc, hwnd, v.sugg, v.sugg_sel, v.cand_notes, v.cand_inferred, notice);
    // 候補の窓が打ったかなの帯を隠すなら、帯を窓の外 (窓が上なら窓のさらに上、下なら窓の下) へ動かす (12/10)
    const RECT cw = cand_.shown_rect(), sw = strip_.shown_rect();
    RECT both;
    if (!cand_.vertical && cw.right > cw.left && sw.right > sw.left && IntersectRect(&both, &cw, &sw)) {
        const int h = sw.bottom - sw.top;
        strip_.move_y(cw.top < rc.top ? cw.top - h - 2 : cw.bottom + 2);
    }
}

// ---------------------------------------------------------------- 声の入力 (ショートカットから・IME の中で変換)

bool TextService::create_voice_inbox() {
    if (voice_inbox_) return true;
    WNDCLASSW wc{};
    wc.lpfnWndProc = voice_inbox_proc;
    wc.hInstance = g_inst;
    wc.lpszClassName = L"shunti_ime_voice_inbox";
    RegisterClassW(&wc);
    voice_inbox_ = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_inst, this);
    return voice_inbox_ != nullptr;
}

void TextService::destroy_voice_inbox() {
    if (voice_inbox_) {
        DestroyWindow(voice_inbox_);
        voice_inbox_ = nullptr;
    }
}

LRESULT CALLBACK TextService::voice_inbox_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(l);
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(cs ? cs->lpCreateParams : nullptr));
        return TRUE;
    }
    auto* self = reinterpret_cast<TextService*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_COPYDATA) {
        auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(l);
        if (!self || !cds || cds->dwData != voice_inline::kCopyDataResult || !cds->lpData || cds->cbData == 0) return 0;
        voice_inline::Result r;
        if (!voice_inline::decode_result(static_cast<const uint8_t*>(cds->lpData), cds->cbData, r)) return 0;
        self->on_voice_result(r);
        return 1;
    }
    if (m == voice_target::kMsgHold && self) {   // 常駐のプロセスが数えた長押し
        self->on_hook_hold(w != 0);
        return 0;
    }
    (void)w;
    return DefWindowProcW(h, m, w, l);
}

void TextService::on_hook_hold(bool start) {
    user_settings().refresh();
    const bool toggle = user_settings().get().voice_hold_mode == "toggle";
    ITfContext* use = focus_ctx_ ? focus_ctx_.Get() : press_ctx_.Get();
    if (start) {
        if (!voice_available() || GetTickCount64() - voice_long_tick_ < 1500) return;   // IME の中でも数えて始めたばかり
        voice_long_tick_ = GetTickCount64();
        if (!toggle) voice_hold_active_ = true;
        run_voice_input(use, 1);
    } else if (voice_hold_active_ && !toggle) {
        voice_hold_active_ = false;
        run_voice_input(use, 2);
    }
}

void TextService::voice_fallback_send(const u16& text) {
    if (text.empty()) return;
    std::vector<INPUT> v;
    for (char16_t c : text) {
        INPUT d{};
        d.type = INPUT_KEYBOARD;
        d.ki.wScan = c;
        d.ki.dwFlags = KEYEVENTF_UNICODE;
        v.push_back(d);
        d.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        v.push_back(d);
    }
    if (!v.empty()) SendInput(UINT(v.size()), v.data(), sizeof(INPUT));
}

void TextService::voice_send_feedback(uint32_t request_id, voice_inline::FeedbackKind kind, const std::vector<uint32_t>& chosen,
                                      const u16& text) {
    HWND fw = FindWindowW(L"shunti_voice", nullptr);
    if (!fw) return;
    voice_inline::Feedback fb;
    fb.request_id = request_id;
    fb.kind = kind;
    fb.chosen = chosen;
    fb.text = text;
    std::vector<uint8_t> buf = voice_inline::encode_feedback(fb);
    COPYDATASTRUCT cds{};
    cds.dwData = voice_inline::kCopyDataFeedback;
    cds.cbData = DWORD(buf.size());
    cds.lpData = buf.data();
    DWORD_PTR res = 0;
    SendMessageTimeoutW(fw, WM_COPYDATA, WPARAM(voice_inbox_ ? voice_inbox_ : 0), LPARAM(&cds), SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &res);
}

void TextService::voice_drop_state(bool send_cancel) {
    const bool was = voice_.active;
    const uint32_t req = voice_.request_id;
    voice_.active = false;
    voice_.request_id = 0;
    voice_.segs.clear();
    voice_.focused = 0;
    cand_.hide();
    strip_.hide();
    if (send_cancel && was) voice_send_feedback(req, voice_inline::FeedbackKind::Cancel, {}, u16());
}

bool TextService::voice_apply(TfEditCookie ec, ITfContext* ctx) {
    if (!ctx || voice_.segs.empty()) return false;
    u16 full;
    for (const auto& sg : voice_.segs) full += sg.text;
    if (full.empty()) return false;
    if (!comp_) {
        ComPtr<ITfInsertAtSelection> ins;
        ComPtr<ITfRange> r;
        ComPtr<ITfContextComposition> cc;
        if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&ins))) ||
            FAILED(ins->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, &r)) || !r ||
            FAILED(ctx->QueryInterface(IID_PPV_ARGS(&cc))) ||
            FAILED(cc->StartComposition(ec, r.Get(), static_cast<ITfCompositionSink*>(this), &comp_)) || !comp_) {
            comp_ = nullptr;
            return false;
        }
        if (comp_ctx_) comp_ctx_->Release();
        comp_ctx_ = ctx;
        comp_ctx_->AddRef();
    }
    ComPtr<ITfRange> r;
    if (FAILED(comp_->GetRange(&r))) return false;
    r->SetText(ec, 0, W(full), LONG(full.size()));
    ComPtr<ITfProperty> prop;
    if (SUCCEEDED(ctx->GetProperty(GUID_PROP_ATTRIBUTE, &prop))) {
        prop->Clear(ec, r.Get());
        LONG start = 0;
        for (int i = 0; i < int(voice_.segs.size()); i++) {
            const auto& sg = voice_.segs[size_t(i)];
            const LONG len = LONG(sg.text.size());
            if (len > 0) {
                const TfGuidAtom atom = i == voice_.focused ? atom_focused_ : atom_converted_;
                if (atom != TF_INVALID_GUIDATOM) {
                    ComPtr<ITfRange> a;
                    if (SUCCEEDED(r->Clone(&a))) {
                        LONG moved = 0;
                        a->Collapse(ec, TF_ANCHOR_START);
                        a->ShiftEnd(ec, start + len, &moved, nullptr);
                        a->ShiftStart(ec, start, &moved, nullptr);
                        VARIANT var;
                        VariantInit(&var);
                        var.vt = VT_I4;
                        var.lVal = LONG(atom);
                        prop->SetValue(ec, a.Get(), &var);
                    }
                }
            }
            start += len;
        }
    }
    LONG caret = 0;
    for (int i = 0; i <= voice_.focused && i < int(voice_.segs.size()); i++) caret += LONG(voice_.segs[size_t(i)].text.size());
    ComPtr<ITfRange> c;
    if (SUCCEEDED(r->Clone(&c))) {
        LONG moved = 0;
        c->Collapse(ec, TF_ANCHOR_START);
        c->ShiftStart(ec, caret, &moved, nullptr);
        c->Collapse(ec, TF_ANCHOR_START);
        TF_SELECTION sel = {};
        sel.range = c.Get();
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        ctx->SetSelection(ec, 1, &sel);
    }
    return true;
}

void TextService::voice_update_candidates(TfEditCookie ec, ITfContext* ctx) {
    if (!voice_.active || voice_.segs.empty() || !ctx) { cand_.hide(); return; }
    const int f = std::clamp(voice_.focused, 0, int(voice_.segs.size()) - 1);
    const auto& sg = voice_.segs[size_t(f)];
    if (sg.cands.empty()) { cand_.hide(); return; }
    LONG off = 0;
    for (int i = 0; i < f; i++) off += LONG(voice_.segs[size_t(i)].text.size());
    ComPtr<ITfContextView> view;
    ComPtr<ITfRange> r, a;
    RECT range_rc = {}, sel_rc = {};
    BOOL clipped = FALSE;
    HWND hwnd = nullptr;
    HRESULT hr_range = E_FAIL, hr_sel = E_FAIL;
    if (SUCCEEDED(ctx->GetActiveView(&view)) && view) {
        view->GetWnd(&hwnd);
        hr_sel = selection_rect(ec, ctx, view.Get(), sel_rc);
        if (comp_ && SUCCEEDED(comp_->GetRange(&r)) && SUCCEEDED(r->Clone(&a))) {
            LONG moved = 0;
            a->Collapse(ec, TF_ANCHOR_START);
            a->ShiftEnd(ec, off + 1, &moved, nullptr);
            a->ShiftStart(ec, off, &moved, nullptr);
            hr_range = view->GetTextExt(ec, a.Get(), &range_rc, &clipped);
        }
    }
    if (!hwnd) hwnd = GetFocus();
    const bool cache_ok = pos_cache_usable(hwnd, caret_rc_, caret_root_);
    const LONG lh = pos_line_height(sel_rc, range_rc, cache_ok ? &caret_rc_ : nullptr);
    const LONG near_x = measure_text_width(sg.text.c_str(), sg.text.size(), lh);
    cand_.vertical = is_vertical_writing(ec, ctx, GetFocus());
    const PosRects p = cand_.vertical
        ? resolve_vertical(hr_range, range_rc, hr_sel, sel_rc, hwnd, 0, &caret_rc_, caret_root_, 0)
        : resolve_position(hr_range, range_rc, hr_sel, sel_rc, hwnd, 0, near_x, &caret_rc_, caret_root_, 0);
    RECT rc = p.used;
    place_fallback(p.ok, rc, hwnd);
    if (cand_.vertical) rc = vertical_line(ec, view.Get(), r.Get(), off, p, rc);
    log_position(app_name(), "voice", p, rc, hwnd);
    cand_.label.clear();
    cand_.set_tree({}, -1, -1);
    cand_.avoid = {};
    cand_.show(sg.cands, sg.sel, rc, hwnd);
}

int TextService::voice_key_command(WPARAM vk, LPARAM) {
    if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) return 0;
    switch (vk) {
        case VK_SPACE: case VK_DOWN: return 1;
        case VK_UP: return 2;
        case VK_LEFT: return 3;
        case VK_RIGHT: return 4;
        case VK_RETURN: return 5;
        case VK_ESCAPE: case VK_BACK: return 6;
        default: break;
    }
    if (vk >= '0' && vk <= '9') {
        if (GetKeyState(VK_SHIFT) >= 0) return 7;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return 7;
    return 0;
}

void TextService::voice_handle_key(ITfContext* ctx, WPARAM vk, LPARAM lp) {
    if (!voice_.active) return;
    const int cmd = voice_key_command(vk, lp);
    if (cmd == 0) return;
    if (cmd == 5) {
        ComPtr<ITfContext> keep(comp_ctx_ ? comp_ctx_ : ctx);
        if (keep) voice_commit(keep.Get());
        else voice_drop_state(true);
        return;
    }
    if (cmd == 6) {
        ComPtr<ITfContext> keep(comp_ctx_ ? comp_ctx_ : ctx);
        if (keep) voice_cancel(keep.Get());
        else voice_drop_state(true);
        return;
    }
    if (voice_.segs.empty()) return;
    const int nseg = int(voice_.segs.size());
    if (cmd == 3) {
        voice_.focused = (voice_.focused + nseg - 1) % nseg;
    } else if (cmd == 4) {
        voice_.focused = (voice_.focused + 1) % nseg;
    } else {
        auto& sg = voice_.segs[size_t(std::clamp(voice_.focused, 0, nseg - 1))];
        const int nc = int(sg.cands.size());
        if (nc > 0) {
            if (cmd == 1) {
                sg.sel = (sg.sel + 1) % nc;
                sg.text = sg.cands[size_t(sg.sel)];
            } else if (cmd == 2) {
                sg.sel = (sg.sel + nc - 1) % nc;
                sg.text = sg.cands[size_t(sg.sel)];
            } else if (cmd == 7) {
                int idx = -1;
                if (vk >= '1' && vk <= '9') idx = int(vk - '1');
                else if (vk == '0') idx = 9;
                else if (vk >= VK_NUMPAD1 && vk <= VK_NUMPAD9) idx = int(vk - VK_NUMPAD1);
                else if (vk == VK_NUMPAD0) idx = 9;
                if (idx >= 0 && idx < nc) {
                    sg.sel = idx;
                    sg.text = sg.cands[size_t(idx)];
                }
            }
        }
    }
    ComPtr<ITfContext> keep(comp_ctx_ ? comp_ctx_ : ctx);
    if (!keep) return;
    edit(keep.Get(), TF_ES_SYNC | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
        if (!voice_.active) return;
        if (voice_apply(ec, keep.Get())) voice_update_candidates(ec, keep.Get());
    });
}

void TextService::voice_select_candidate(int index) {
    if (!voice_.active || voice_.segs.empty()) return;
    const int f = std::clamp(voice_.focused, 0, int(voice_.segs.size()) - 1);
    auto& sg = voice_.segs[size_t(f)];
    if (index < 0 || index >= int(sg.cands.size())) return;
    sg.sel = index;
    sg.text = sg.cands[size_t(index)];
    ComPtr<ITfContext> keep(comp_ctx_);
    if (!keep) return;
    edit(keep.Get(), TF_ES_SYNC | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
        if (!voice_.active) return;
        if (voice_apply(ec, keep.Get())) voice_update_candidates(ec, keep.Get());
    });
}

void TextService::voice_finish_edit(ITfContext* ctx, bool commit) {
    if (!voice_.active) return;
    const uint32_t req = voice_.request_id;
    std::vector<uint32_t> chosen;
    u16 text;
    for (const auto& sg : voice_.segs) {
        chosen.push_back(uint32_t(sg.sel));
        if (commit) text += sg.text;
    }
    ComPtr<ITfContext> keep(ctx ? ctx : comp_ctx_);
    if (keep) {
        if (commit) {
            edit(keep.Get(), TF_ES_SYNC | TF_ES_READWRITE, [this, keep, text](TfEditCookie ec) {
                if (comp_) {
                    ComPtr<ITfRange> r;
                    if (SUCCEEDED(comp_->GetRange(&r))) {
                        r->SetText(ec, 0, W(text), LONG(text.size()));
                        ComPtr<ITfProperty> prop;
                        if (SUCCEEDED(keep->GetProperty(GUID_PROP_ATTRIBUTE, &prop))) prop->Clear(ec, r.Get());
                        ComPtr<ITfRange> end;
                        if (SUCCEEDED(r->Clone(&end))) {
                            end->Collapse(ec, TF_ANCHOR_END);
                            TF_SELECTION sel = {};
                            sel.range = end.Get();
                            sel.style.ase = TF_AE_NONE;
                            sel.style.fInterimChar = FALSE;
                            keep->SetSelection(ec, 1, &sel);
                        }
                    }
                    end_composition(ec, keep.Get());
                } else {
                    ComPtr<ITfInsertAtSelection> ins;
                    ComPtr<ITfRange> r;
                    if (SUCCEEDED(keep->QueryInterface(IID_PPV_ARGS(&ins))) &&
                        SUCCEEDED(ins->InsertTextAtSelection(ec, 0, W(text), LONG(text.size()), &r)) && r) {
                        r->Collapse(ec, TF_ANCHOR_END);
                        TF_SELECTION sel = {};
                        sel.range = r.Get();
                        sel.style.ase = TF_AE_NONE;
                        sel.style.fInterimChar = FALSE;
                        keep->SetSelection(ec, 1, &sel);
                    }
                }
            });
        } else {
            edit(keep.Get(), TF_ES_SYNC | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
                if (comp_) {
                    ComPtr<ITfRange> r;
                    if (SUCCEEDED(comp_->GetRange(&r))) r->SetText(ec, 0, L"", 0);
                    end_composition(ec, keep.Get());
                }
            });
        }
    }
    voice_.active = false;
    voice_.request_id = 0;
    voice_.segs.clear();
    voice_.focused = 0;
    cand_.hide();
    strip_.hide();
    if (commit) voice_send_feedback(req, voice_inline::FeedbackKind::Commit, chosen, text);
    else voice_send_feedback(req, voice_inline::FeedbackKind::Cancel, {}, u16());
}

void TextService::voice_commit(ITfContext* ctx) { voice_finish_edit(ctx, true); }
void TextService::voice_cancel(ITfContext* ctx) { voice_finish_edit(ctx, false); }

void TextService::on_voice_result(const voice_inline::Result& r) {
    u16 top;
    for (const auto& sg : r.segments)
        if (!sg.cands.empty()) top += sg.cands[0];
    ComPtr<ITfContext> target = voice_target_ctx_;
    voice_target_ctx_.Reset();
    voice_target_root_ = nullptr;
    bool focused = r.segments.empty();  // 空の結果は何もしない
    if (!r.segments.empty()) {
        focused = target && (!focus_ctx_ || target.Get() == focus_ctx_.Get());
        if (focused) {
            HWND root = context_root(target.Get());
            HWND fg = GetForegroundWindow();
            if (root && fg && GetAncestor(fg, GA_ROOT) != root) focused = false;
        }
    }
    if (!focused) {
        if (top.empty()) return;
        std::vector<uint32_t> chosen(r.segments.size(), 0);
        voice_fallback_send(top);
        voice_send_feedback(r.request_id, voice_inline::FeedbackKind::Commit, chosen, top);
        return;
    }
    if (r.segments.empty()) return;
    if (voice_.active) {
        ComPtr<ITfContext> oldv(comp_ctx_);
        if (oldv) voice_cancel(oldv.Get());
        else voice_drop_state(true);
    }
    if (composer_ && composer_->composing()) finish_composition(TF_ES_SYNC);
    voice_ = VoiceConv();
    voice_.active = true;
    voice_.request_id = r.request_id;
    for (const auto& sg : r.segments) {
        if (sg.cands.empty()) continue;
        VoiceConv::Seg s;
        s.cands = sg.cands;
        s.sel = 0;
        s.text = s.cands[0];
        voice_.segs.push_back(std::move(s));
    }
    voice_.focused = 0;
    if (voice_.segs.empty()) {
        voice_drop_state(false);
        return;
    }
    bool applied = false;
    ComPtr<ITfContext> keep = target;
    edit(keep.Get(), TF_ES_SYNC | TF_ES_READWRITE, [this, keep, &applied](TfEditCookie ec) {
        if (!voice_.active) return;
        applied = voice_apply(ec, keep.Get());
        if (applied) voice_update_candidates(ec, keep.Get());
    });
    if (!applied) {
        std::vector<uint32_t> chosen(voice_.segs.size(), 0);
        voice_drop_state(false);
        voice_fallback_send(top);
        voice_send_feedback(r.request_id, voice_inline::FeedbackKind::Commit, chosen, top);
    }
}

void TextService::finish_composition(DWORD when) {
    if (voice_.active) {
        ComPtr<ITfContext> vctx(comp_ctx_);
        if (vctx) voice_cancel(vctx.Get());
        else voice_drop_state(true);
        cand_.hide();
        strip_.hide();
        return;
    }
    carry_pending_ = false;
    if (!composer_ || !composer_->composing() || !comp_ctx_) {
        if (composer_ && composer_->composing()) composer_->cancel();
        cand_.hide();
        strip_.hide();
        return;
    }
    ComPtr<ITfContext> keep(comp_ctx_);
    edit(keep.Get(), when | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
        if (!composer_) return;
        composer_->finish();
        apply(ec, keep.Get());
    });
}

void TextService::on_suggestion_clicked(int index) {
    if (composer_ && !composer_->composing() && post_ctx_) {   // 文の流れの続きを押した
        ComPtr<ITfContext> keep(post_ctx_);
        edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, index](TfEditCookie ec) {
            if (!composer_) return;
            composer_->select_post(index);
            apply(ec, keep.Get());
        });
        return;
    }
    if (!composer_ || !comp_ctx_) return;
    ComPtr<ITfContext> keep(comp_ctx_);
    edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, index](TfEditCookie ec) {
        if (!composer_) return;
        composer_->select_suggestion(index);
        apply(ec, keep.Get());
    });
}

void TextService::on_candidate_clicked(int index) {
    if (voice_.active) { voice_select_candidate(index); return; }
    if (!composer_ || !comp_ctx_) return;
    ComPtr<ITfContext> keep(comp_ctx_);
    edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, index](TfEditCookie ec) {
        if (!composer_) return;
        composer_->select_candidate(index);
        apply(ec, keep.Get());
    });
}

void TextService::notice_action(int kind) {
    if (!composer_) return;
    if (kind == 2) {
        const View v = composer_->view();
        if (v.notice_reading.empty() && v.notice_surface.empty()) return;
        u16 rd, sf;
        if (!show_word_edit_dialog(v.notice_reading, v.notice_surface, rd, sf)) return;
        ComPtr<ITfContext> keep = notice_ctx_ ? notice_ctx_ : comp_ctx_;
        if (keep) {
            edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, rd, sf](TfEditCookie ec) {
                if (!composer_) return;
                composer_->edit_inferred(rd, sf);
                apply(ec, keep.Get());
            });
        } else {
            composer_->edit_inferred(rd, sf);
            cand_.hide();
        }
        return;
    }
    ComPtr<ITfContext> keep = notice_ctx_ ? notice_ctx_ : comp_ctx_;
    if (keep) {
        edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep, kind](TfEditCookie ec) {
            if (!composer_) return;
            if (kind == 1) composer_->confirm_inferred();
            else composer_->cancel_inferred();
            apply(ec, keep.Get());
        });
    } else {
        if (kind == 1) composer_->confirm_inferred();
        else composer_->cancel_inferred();
        cand_.hide();
    }
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie, ITfComposition* comp) {
    if (!comp_ || comp != comp_) return S_OK;
    if (voice_.active) {
        voice_drop_state(true);
        return S_OK;
    }
    ComPtr<ITfContext> oldctx;
    if (comp_ctx_) oldctx.Attach(comp_ctx_);
    const HWND old_root = oldctx ? context_root(oldctx.Get()) : nullptr;
    comp_ctx_ = nullptr;
    comp_->Release();
    comp_ = nullptr;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG age = last_key_tick_ ? now - last_key_tick_ : 0;
    if (composer_ && composer_->pending_unconverted() && last_key_tick_ && age <= CARRY_MS) {
        carry_pending_ = true;
        carry_root_ = old_root ? old_root : last_key_root_;
        carry_log("terminated", true, age);
    } else {
        carry_pending_ = false;
        if (composer_) composer_->cancel();
        carry_log("terminated", false, age);
    }
    cand_.hide();
    strip_.hide();
    return S_OK;
}

// 入力を始めるとき: パスワードの欄か (何も残さない) と、カーソルの左の文脈を読む
void TextService::begin_input(TfEditCookie ec, ITfContext* ctx) {
    secure_ = is_secure_field(ec, ctx);
    composer_->options.secure_field = secure_;
    {   // 読みの欄: ライブ変換も候補の窓も出さず、打ったかなのまま。読みの断片は学習しない
        const Settings& s = user_settings().get();
        const bool kana = is_kana_field(ec, ctx);
        composer_->options.live = s.live && !kana;
        composer_->options.live_display = s.live_display && !kana;
        composer_->options.space_literal = s.space_literal && !kana;
        composer_->options.private_mode = s.private_mode || kana;
    }
    left_ctx_ = read_left_context(ec, ctx);
}

// アプリが入力を切っている欄 (Win32 のパスワード欄など)。字はそのままアプリへ渡す
bool TextService::keyboard_disabled(ITfContext* ctx) {
    ComPtr<ITfCompartmentMgr> mgr;
    if (!ctx || FAILED(ctx->QueryInterface(IID_PPV_ARGS(&mgr)))) return false;
    for (const GUID* g : {&GUID_COMPARTMENT_KEYBOARD_DISABLED, &GUID_COMPARTMENT_EMPTYCONTEXT}) {
        ComPtr<ITfCompartment> c;
        if (FAILED(mgr->GetCompartment(*g, &c))) continue;
        VARIANT v;
        VariantInit(&v);
        const bool on = c->GetValue(&v) == S_OK && v.vt == VT_I4 && v.lVal != 0;
        VariantClear(&v);
        if (on) return true;
    }
    return false;
}

// アプリが付けた、入力欄の種類の印
std::vector<InputScope> TextService::field_scopes(TfEditCookie ec, ITfContext* ctx) {
    std::vector<InputScope> out;
    ComPtr<ITfReadOnlyProperty> prop;
    TF_SELECTION sel = {};
    ULONG n = 0;
    // GUID_PROP_INPUTSCOPE (uuid.lib に入っていないので値を書く)
    static const GUID PROP_INPUTSCOPE = {0x1713dd5a, 0x68e7, 0x4a5b, {0x9a, 0xf6, 0x59, 0x2a, 0x59, 0x5c, 0x77, 0x8d}};
    if (FAILED(ctx->GetAppProperty(PROP_INPUTSCOPE, &prop)) || !prop) return out;
    if (FAILED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) || !n || !sel.range) return out;
    ComPtr<ITfRange> r;
    r.Attach(sel.range);
    VARIANT v;
    VariantInit(&v);
    if (SUCCEEDED(prop->GetValue(ec, r.Get(), &v)) && v.vt == VT_UNKNOWN && v.punkVal) {
        ComPtr<ITfInputScope> is;
        InputScope* scopes = nullptr;
        UINT count = 0;
        if (SUCCEEDED(v.punkVal->QueryInterface(IID_PPV_ARGS(&is))) && SUCCEEDED(is->GetInputScopes(&scopes, &count))) {
            out.assign(scopes, scopes + count);
            CoTaskMemFree(scopes);
        }
    }
    VariantClear(&v);
    return out;
}

bool TextService::is_secure_field(TfEditCookie ec, ITfContext* ctx) {
    for (InputScope s : field_scopes(ec, ctx))
        if (s == IS_PASSWORD || s == IS_NUMERIC_PASSWORD || s == IS_NUMERIC_PIN || s == IS_ALPHANUMERIC_PIN || s == IS_ALPHANUMERIC_PIN_SET) return true;
    return false;
}

// この IME の設定の画面の「読み」の欄 (KANA_FIELD_PROP の印) か、アプリが「ひらがなを入れる欄」と指定した欄
bool TextService::is_kana_field(TfEditCookie ec, ITfContext* ctx) {
    HWND f = GetFocus();
    if (f && GetPropW(f, KANA_FIELD_PROP)) return true;
    const std::vector<InputScope> v = field_scopes(ec, ctx);
    return std::find(v.begin(), v.end(), IS_HIRAGANA) != v.end();
}

// 打ちかけのまま「入力欄なし」になったとき: すぐには確定せず、同じ欄に戻るのを少し待つ。
// Excel でセルを選んだだけの所から打つと、1 打目で編集用の窓に移る間に、いったん「入力欄なし」が来てから同じ欄に戻る。
// そこで確定すると 1 打目の子音だけが切り離されて、「かんじ」が「あんじ」になっていた
static thread_local TextService* g_focus_owner = nullptr;

bool TextService::focus_wait() {
    if (voice_.active || !comp_ || !comp_ctx_ || !composer_ || !composer_->pending_unconverted()) return false;
    g_focus_owner = this;
    focus_timer_ = SetTimer(nullptr, focus_timer_, FOCUS_WAIT_MS, focus_timer_proc);
    return focus_timer_ != 0;
}

bool TextService::focus_wait_stop() {
    const bool waiting = focus_timer_ != 0;
    if (waiting) KillTimer(nullptr, focus_timer_);
    focus_timer_ = 0;
    if (g_focus_owner == this) g_focus_owner = nullptr;
    return waiting;
}

void CALLBACK TextService::focus_timer_proc(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    TextService* self = g_focus_owner;
    if (!self) return;
    self->focus_wait_stop();
    self->focus_gone_ = true;   // 戻らなかった: 欄を離れたときの処理をする
    self->OnSetFocus(nullptr, nullptr);
    self->focus_gone_ = false;
}

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr*) {
    if (clip_wanted_) start_clip_listener();   // 入れ直しなどで常駐が止まっていたら起こす (1 分に 1 回まで見る)
    PerfScope perf("set_focus");
    if (INPUT_LOG_ENABLED && composer_) composer_->log_simple("field", "");
    ComPtr<ITfContext> newctx;
    if (focus) focus->GetTop(&newctx);
    focus_ctx_ = newctx;
    if (!newctx && !focus_gone_ && focus_wait()) return S_OK;
    if (focus_wait_stop() && newctx && comp_ && comp_ctx_ == newctx.Get()) return S_OK;   // 同じ欄に戻った: 入力を続ける
    const HWND old_root = carry_pending_ ? carry_root_ : (comp_ctx_ ? context_root(comp_ctx_) : last_key_root_);
    if (newctx && context_carry_ok(newctx.Get(), old_root)) {
        sync_app_open();
        if (is_open() && context_carry_ok(newctx.Get(), old_root)) {
            carry_pending_ = true;
            carry_root_ = old_root ? old_root : last_key_root_;
            const ULONGLONG age = last_key_tick_ ? GetTickCount64() - last_key_tick_ : 0;
            drop_composition(true);
            cand_.hide();
            strip_.hide();
            layout_.reset();
            layout_down_.clear();
            press_reset();
            if (composer_) composer_->reset_history();
            carry_log("focus", true, age);
            ComPtr<ITfContext> keep = newctx;
            edit(keep.Get(), TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, [this, keep](TfEditCookie ec) {
                if (!carry_pending_ || !composer_ || !composer_->pending_unconverted()) return;
                if (comp_ctx_ && comp_ctx_ != keep.Get()) return;
                begin_input(ec, keep.Get());
                apply(ec, keep.Get());
                if (comp_ && comp_ctx_ == keep.Get()) carry_pending_ = false;
            });
            return S_OK;
        }
    }
    // 別の入力欄に移った: 入力中のものは確定し、文脈の代わりに覚えていた文を忘れる
    carry_pending_ = false;
    finish_composition();
    cand_.hide();
    strip_.hide();
    layout_.reset();          // 押したまま離れたキーの通知はもう来ない
    layout_down_.clear();
    press_reset();
    if (composer_) composer_->reset_history();
    sync_app_open();
    if (newctx) cache_caret(newctx.Get());
    if (newctx) voice_target::publish(voice_inbox_, context_root(newctx.Get()));   // 長押し・メニューの知らせの宛先
    return S_OK;
}

// ---------------------------------------------------------------- 見せ方の提供

STDMETHODIMP TextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** out) {
    if (!out) return E_INVALIDARG;
    *out = new shunti::win::EnumDisplayAttributeInfo();
    return S_OK;
}

STDMETHODIMP TextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** out) {
    if (!out) return E_INVALIDARG;
    *out = make_display_attribute(guid);
    return *out ? S_OK : E_INVALIDARG;
}

}  // namespace win
}  // namespace shunti
