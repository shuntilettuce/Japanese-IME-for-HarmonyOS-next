#include "langbar.h"
#include "voice_target.h"

#include <shellapi.h>

#include <string>

#include "globals.h"
#include "strings.h"
#include "text_service.h"

namespace shunti {
namespace win {

namespace {
constexpr DWORD SINK_COOKIE = 0x5348;   // 流し先は 1 つだけ

// Zori-chan のアイコン (オン = 起きている、オフ = 寝ている)。タスクバーがダークなら白、ライトなら黒。
// .ico には 16〜256px が入っているので、いまの表示倍率に合う大きさを選んで読む
HICON load_mode_icon(bool open) {
    int id = open ? (system_dark() ? 201 : 202) : (system_dark() ? 203 : 204);
    int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
    return static_cast<HICON>(LoadImageW(g_inst, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}

// 設定画面 (この DLL と同じフォルダの shunti_settings.exe) を開く
void open_settings() {
    std::wstring exe = (module_dir() / L"shunti_settings.exe").wstring();
    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// 手書き入力の窓 (shunti_hand.exe)。認識は Windows の日本語の手書き認識。窓はフォーカスを取らず、選んだ字を今の入力欄へ送る
void open_hand() {
    std::wstring exe = (module_dir() / L"shunti_hand.exe").wstring();
    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOWNOACTIVATE);
}

// 声の入力の窓 (shunti_voice.exe)。録音も認識もこの PC の中だけ。窓はフォーカスを取らず、選んだ文を今の入力欄へ送る
// 部品が揃っているときだけメニューに出す (声の部品は別に入れる。無い配布物ではメニューも出さない)
}  // namespace
bool voice_available() {
    if (!user_settings().get().voice_enabled) return false;   // 設定でオフ (既定)
    std::error_code ec;
    return std::filesystem::exists(module_dir() / L"shunti_voice.exe", ec) && std::filesystem::exists(module_dir() / L"voice_e3.bin", ec) &&
           std::filesystem::exists(module_dir() / L"voice_xs3l0.bin", ec);
}
// toggle = ショートカットキーから: 窓が開いていれば録音の開始・停止、無ければ開く
// at = 入力欄のカーソルの四角 (あれば、その近くに小さい窓で出す)
// 開いている声の入力の窓に直接知らせる (新しいプロセスを起こすと 1 秒以上かかって、長押しが 2 秒ほどに感じた。12/25)
// voice_app.cpp の WM_APP + 4・7・8・9 と同じ。2 つ目のプロセスが送っていた中身をそのまま送る
static bool voice_direct(const wchar_t* kind, const RECT* at, HWND inbox) {
    HWND w = FindWindowW(L"shunti_voice", nullptr);
    if (!w) return false;
    const bool end = !lstrcmpW(kind, L"hold_end");
    if (!end) {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(w, WM_APP + 9, 0, LPARAM(inbox), SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &res);
    }
    if (!end && !inbox && !at) ShowWindow(w, SW_SHOWNOACTIVATE);
    const LPARAM lp = at ? MAKELPARAM(WORD(short(at->left)), WORD(short(at->bottom))) : 0;
    const WPARAM wp = at ? WPARAM(WORD(short(at->top))) : 0;
    if (!lstrcmpW(kind, L"toggle")) PostMessageW(w, WM_APP + 4, wp, lp);
    else if (!lstrcmpW(kind, L"hold_start")) PostMessageW(w, WM_APP + 7, wp, lp);
    else if (end) PostMessageW(w, WM_APP + 8, 0, 0);
    return true;
}

// 声の入力の窓を先に (見えないまま) 起こしておく。最初の長押しで読み込みを待たせない
void preload_voice() {
    if (!voice_available() || FindWindowW(L"shunti_voice", nullptr)) return;
    ShellExecuteW(nullptr, L"open", (module_dir() / L"shunti_voice.exe").c_str(), L"--preload", nullptr, SW_HIDE);
}

void open_voice(bool toggle, const RECT* at, HWND inbox) {
    if (toggle && voice_direct(L"toggle", at, inbox)) return;
    std::wstring exe = (module_dir() / L"shunti_voice.exe").wstring();
    std::wstring args = toggle ? L"--toggle" : L"";
    if (at) args += L" --at " + std::to_wstring(at->left) + L"," + std::to_wstring(at->top) + L"," + std::to_wstring(at->right) + L"," + std::to_wstring(at->bottom);
    if (inbox) args += L" --inline " + std::to_wstring(reinterpret_cast<uintptr_t>(inbox));
    ShellExecuteW(nullptr, L"open", exe.c_str(), args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNOACTIVATE);
}
void open_voice_hold(bool start, const RECT* at, HWND inbox) {
    if (voice_direct(start ? L"hold_start" : L"hold_end", start ? at : nullptr, start ? inbox : nullptr)) return;
    std::wstring exe = (module_dir() / L"shunti_voice.exe").wstring();
    std::wstring args = start ? L"--hold-start" : L"--hold-end";
    if (start && at) args += L" --at " + std::to_wstring(at->left) + L"," + std::to_wstring(at->top) + L"," + std::to_wstring(at->right) + L"," + std::to_wstring(at->bottom);
    if (start && inbox) args += L" --inline " + std::to_wstring(reinterpret_cast<uintptr_t>(inbox));
    ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNOACTIVATE);
}
namespace {
}  // namespace


// 声の入力はショートカットキーだけから開く (12/25 ユーザー: タスクバーのメニューから開く形は使いづらいのでやめた)

LangBarButton::LangBarButton(TextService* ts) : ts_(ts) { dll_add_ref(); }
LangBarButton::~LangBarButton() { dll_release(); }

STDMETHODIMP LangBarButton::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfLangBarItem) || IsEqualIID(riid, IID_ITfLangBarItemButton))
        *ppv = static_cast<ITfLangBarItemButton*>(this);
    else if (IsEqualIID(riid, IID_ITfSource))
        *ppv = static_cast<ITfSource*>(this);
    if (!*ppv) return E_NOINTERFACE;
    AddRef();
    return S_OK;
}
STDMETHODIMP_(ULONG) LangBarButton::AddRef() { return ULONG(InterlockedIncrement(&refs_)); }
STDMETHODIMP_(ULONG) LangBarButton::Release() {
    LONG n = InterlockedDecrement(&refs_);
    if (!n) delete this;
    return ULONG(n);
}

STDMETHODIMP LangBarButton::GetInfo(TF_LANGBARITEMINFO* info) {
    if (!info) return E_INVALIDARG;
    info->clsidService = CLSID_TextService;
    info->guidItem = GUID_LBI_INPUTMODE;   // タスクバーの入力モードの表示になる
    info->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
    info->ulSort = 0;
    wcscpy_s(info->szDescription, T(131));
    return S_OK;
}
STDMETHODIMP LangBarButton::GetStatus(DWORD* status) {
    if (!status) return E_INVALIDARG;
    *status = 0;
    return S_OK;
}
STDMETHODIMP LangBarButton::GetTooltipString(BSTR* tip) {
    if (!tip) return E_INVALIDARG;
    *tip = SysAllocString(ts_ && ts_->is_open() ? T(132) : T(133));
    return *tip ? S_OK : E_OUTOFMEMORY;
}
// メニューを出すための見えない窓 (この IME を動かしているスレッドのもの。TrackPopupMenu は同じスレッドの窓が要る)
HWND menu_owner() {
    static thread_local HWND h = nullptr;
    if (!h || !IsWindow(h))
        h = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_inst, nullptr);
    return h;
}

STDMETHODIMP LangBarButton::OnClick(TfLBIClick click, POINT pt, const RECT*) {
    if (click == TF_LBI_CLK_LEFT && ts_) {
        ts_->set_open(!ts_->is_open());
        return S_OK;
    }
    if (click != TF_LBI_CLK_RIGHT) return S_OK;
    // 右クリック: 小さなメニュー (オン・オフと設定)
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, ts_ && ts_->is_open() ? T(58) : T(57));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, T(202));
    AppendMenuW(m, MF_STRING, 4, T(203));
    AppendMenuW(m, MF_STRING, 2, T(134));
    HWND owner = menu_owner();
    SetForegroundWindow(owner);   // こうしないと、外をクリックしてもメニューが閉じない
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, owner, nullptr);
    PostMessageW(owner, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == 1 && ts_) ts_->set_open(!ts_->is_open());
    if (cmd == 2) open_settings();
    if (cmd == 3) open_hand();
    if (cmd == 4) open_clip_history();
    return S_OK;
}
// タスクバーのアイコンを右クリックすると、Windows がここで中身を頼んできて、Windows 自身がメニューを出す
enum { MENU_TOGGLE = 1, MENU_SETTINGS = 2, MENU_HAND = 3, MENU_CLIP = 4, MENU_VOICE = 5 };

STDMETHODIMP LangBarButton::InitMenu(ITfMenu* menu) {
    if (!menu) return E_INVALIDARG;
    const wchar_t* toggle = ts_ && ts_->is_open() ? T(58) : T(57);
    menu->AddMenuItem(MENU_TOGGLE, 0, nullptr, nullptr, toggle, ULONG(wcslen(toggle)), nullptr);
    menu->AddMenuItem(UINT(-1), TF_LBMENUF_SEPARATOR, nullptr, nullptr, L"", 0, nullptr);
    const wchar_t* hand = T(202);
    menu->AddMenuItem(MENU_HAND, 0, nullptr, nullptr, hand, ULONG(wcslen(hand)), nullptr);
    const wchar_t* clip = T(203);
    menu->AddMenuItem(MENU_CLIP, 0, nullptr, nullptr, clip, ULONG(wcslen(clip)), nullptr);
    const wchar_t* settings = T(134);
    menu->AddMenuItem(MENU_SETTINGS, 0, nullptr, nullptr, settings, ULONG(wcslen(settings)), nullptr);
    return S_OK;
}

STDMETHODIMP LangBarButton::OnMenuSelect(UINT id) {
    if (id == MENU_TOGGLE && ts_) ts_->set_open(!ts_->is_open());
    if (id == MENU_SETTINGS) open_settings();
    if (id == MENU_HAND) open_hand();
    if (id == MENU_CLIP) open_clip_history();
    return S_OK;
}

STDMETHODIMP LangBarButton::GetIcon(HICON* icon) {
    if (!icon) return E_INVALIDARG;
    *icon = load_mode_icon(ts_ && ts_->is_open());
    return *icon ? S_OK : E_FAIL;
}
STDMETHODIMP LangBarButton::GetText(BSTR* text) {
    if (!text) return E_INVALIDARG;
    *text = SysAllocString(ts_ && ts_->is_open() ? T(135) : L"A");
    return *text ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::AdviseSink(REFIID riid, IUnknown* sink, DWORD* cookie) {
    if (!IsEqualIID(riid, IID_ITfLangBarItemSink)) return CONNECT_E_CANNOTCONNECT;
    if (sink_) return CONNECT_E_ADVISELIMIT;
    if (FAILED(sink->QueryInterface(IID_ITfLangBarItemSink, reinterpret_cast<void**>(&sink_)))) { sink_ = nullptr; return E_NOINTERFACE; }
    *cookie = SINK_COOKIE;
    return S_OK;
}
STDMETHODIMP LangBarButton::UnadviseSink(DWORD cookie) {
    if (cookie != SINK_COOKIE || !sink_) return CONNECT_E_NOCONNECTION;
    sink_->Release();
    sink_ = nullptr;
    return S_OK;
}

void LangBarButton::update() {
    if (sink_) sink_->OnUpdate(TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP);
}

}  // namespace win
}  // namespace shunti
