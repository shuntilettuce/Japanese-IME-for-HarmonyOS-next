#include "globals.h"

#include <appmodel.h>
#include <shellapi.h>
#include <shlobj.h>

#include <chrono>
#include <mutex>

#include "input_log.h"
#include "../core/datetime.h"
#include "engine.h"

namespace shunti {
namespace win {

HINSTANCE g_inst = nullptr;
static LONG g_refs = 0;

void dll_add_ref() { InterlockedIncrement(&g_refs); }
void dll_release() { InterlockedDecrement(&g_refs); }
LONG dll_refs() { return g_refs; }

std::filesystem::path module_dir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(g_inst, buf, DWORD(std::size(buf)));
    return std::filesystem::path(std::wstring(buf, n)).parent_path();
}

bool in_package() {
    static const bool v = [] {
        UINT32 n = 0;
        return GetCurrentPackageFullName(&n, nullptr) != APPMODEL_ERROR_NO_PACKAGE;
    }();
    return v;
}

std::filesystem::path user_dir() {
    // ベンチマーク用: このプロセスでだけ置き場所を差し替える (学習・辞書・設定の無い素の状態で測る。ime-bench の tsfrun が使う)
    wchar_t env[MAX_PATH * 2];
    const DWORD en = GetEnvironmentVariableW(L"SHUNTI_IME_DATA_DIR", env, DWORD(std::size(env)));
    if (en > 0 && en < std::size(env)) return std::filesystem::path(std::wstring(env, en));
    PWSTR p = nullptr;
    std::filesystem::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) out = std::filesystem::path(p) / L"shunti IME";
    CoTaskMemFree(p);
    return out;
}

namespace {
// ファイルを読み取り専用でメモリに写す (閉じない。プロセスが終わるまで使う)
const void* map_file(const std::filesystem::path& p, size_t& size) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER sz;
    const void* view = nullptr;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart > 0) {
        HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (m) {
            view = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(m);
            size = size_t(sz.QuadPart);
        }
    }
    CloseHandle(f);
    return view;
}
}  // namespace

// 辞書の索引の置き場所 (%LOCALAPPDATA%\shunti IME\cache)。辞書を開くたびに作る表を前もって作っておく所
std::filesystem::path index_path(const std::string& lexf) {
    PWSTR p = nullptr;
    std::filesystem::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)))
        out = std::filesystem::path(p) / L"shunti IME" / L"cache" / (std::filesystem::path(lexf).wstring() + L".idx");
    CoTaskMemFree(p);
    return out;
}

static std::filesystem::path keep_path(const std::string& model_file) {
    PWSTR p = nullptr;
    std::filesystem::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)))
        out = std::filesystem::path(p) / L"shunti IME" / L"cache" / (std::filesystem::path(model_file).wstring() + L".keep");
    CoTaskMemFree(p);
    return out;
}

size_t Core::cached_keep() {
    std::string t;
    if (model_file_.empty() || !read_file(keep_path(model_file_), t)) return 0;
    size_t n = 0;
    for (char ch : t) { if (ch < '0' || ch > '9') break; n = n * 10 + size_t(ch - '0'); }
    return n;
}

void Core::save_keep(size_t n) {
    const std::filesystem::path p = keep_path(model_file_);
    if (model_file_.empty() || p.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    const std::string t = std::to_string(n);
    FILE* f = _wfopen(p.c_str(), L"wb");
    if (!f) return;
    fwrite(t.data(), 1, t.size(), f);
    fclose(f);
}

Core::Core()
    : learning(user_dir() / L"learned.json"), dict(user_dir() / L"userdict.json"), settings(user_dir() / L"settings.json"),
      style(user_dir() / L"style.json") {
    dir_ = module_dir();
    flow.load(user_dir() / L"flow.tsv");
    // 計測用: 別のフォルダの辞書とモデルを使う (同じ DLL のまま、モデルを替えて比べるため)
    if (const wchar_t* d = _wgetenv(L"SHUNTI_DATA_DIR"); d && *d) dir_ = d;
    {   // 言い換えと校正の表 (辞書と同じフォルダ。無ければ使わない)
        std::string t;
        if (read_file(dir_ / L"kkc_synonyms.tsv", t)) synonyms.load(t);
        if (read_file(dir_ / L"kkc_proof.tsv", t)) proof.load(t);
        if (read_file(dir_ / L"kkc_homophones.tsv", t)) homophones.load(t);
    }
    settings.refresh();
    use_model(settings.get().model, settings.get().dict);
    // 同じ読みの語を前後の文字列から選び直す表 (辞書と同じフォルダ。無ければ選び直さない)。閉じない
    size_t cs = 0;
    if (const void* cw = map_file(dir_ / L"kkc_context.bin", cs); cw && !kkc_set_context_words(cw, cs)) UnmapViewOfFile(cw);
    // エンジンの作業用のスレッドを持つので、プロセスが終わるまで DLL を外さない
    HMODULE self;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&core), &self);
}

void Core::use_model(const std::string& name, const std::string& dict) {
    std::string file = model_file_name(name);
    std::string lexf = lex_file_name(name, dict), varf = variants_file_name(name, dict);
    std::error_code ec;
    // モデルか辞書が無ければ標準に戻す (クリーン辞書が無ければ標準の辞書。PureXS はクリーン辞書と組なので標準のモデルに)
    if (!std::filesystem::exists(dir_ / lexf, ec)) {
        if (name == "pure") file = model_file_name("standard");
        lexf = lex_file_name("standard"); varf = variants_file_name("standard");
    }
    if (!std::filesystem::exists(dir_ / file, ec)) file = model_file_name("standard");
    if (file == model_file_ && lexf == lex_file_) return;
    size_t ms = 0, ls = lex_size_;
    const void* lex = lexf == lex_file_ ? lex_ : map_file(dir_ / std::filesystem::path(lexf), ls);
    if (!lex) return;
    const void* model = map_file(dir_ / file, ms);
    if (!model) {
        if (lex != lex_) UnmapViewOfFile(lex);
        return;
    }
    // 辞書の索引 (辞書が同じなら今のを使い回す)。合わない・無いときはエンジンが辞書から作り、下で書いておく
    const std::filesystem::path ip = index_path(lexf);
    size_t is = idx_size_;
    const void* idx = lexf == lex_file_ ? idx_ : (ip.empty() ? nullptr : map_file(ip, is));
    if (!idx) is = 0;
    // M5・PureXS・S9 (標準、0.8.1 から)・XS6 (軽量) は網 mid2 で学んでいる
    conv.set_latin_mid2(file == "kkc_model.bin" || file == "kkc_model_m5.bin" || file == "kkc_model_pure.bin" || file == "kkc_model_light.bin");
    if (!conv.open(lex, ls, model, ms, 2, idx, is)) {
        UnmapViewOfFile(model);
        if (lex != lex_) UnmapViewOfFile(lex);
        if (idx && idx != idx_) UnmapViewOfFile(idx);
        return;
    }
    if (model_) UnmapViewOfFile(model_);   // 前のモデル (エンジンは開き直したので、もう使っていない)
    if (lex_ && lex != lex_) UnmapViewOfFile(lex_);   // 前の辞書も同じ
    if (idx_ && idx != idx_) UnmapViewOfFile(idx_);
    if (idx && conv.index_used() == 0) {   // 合わなかった索引 (辞書を入れ替えた): 外してから書き直す
        conv.forget_index();   // エンジンは索引を指していないので外してよい
        if (idx != idx_) UnmapViewOfFile(idx);
        idx = nullptr; is = 0;
    }
    if (!idx && !ip.empty() && !in_package()) conv.save_index(ip);   // 次に開くアプリから使う (ストア形式のアプリの中で書くとアプリ専用の写しになる)
    idx_ = idx; idx_size_ = is;
    {   // 最初の変換で、モデルと辞書のページを 1 つずつ読みに行って遅かった (12/06)。先に読み込みを頼んでおく (待たない)
        WIN32_MEMORY_RANGE_ENTRY r[2] = {{const_cast<void*>(model), ms}, {const_cast<void*>(lex), ls}};
        PrefetchVirtualMemory(GetCurrentProcess(), 2, r, 0);
    }
    model_ = model;
    model_file_ = file;
    lex_ = lex; lex_size_ = ls; lex_file_ = lexf;
    // 書き方の対の表 (kkc_variants.tsv は辞書と同じフォルダ)。書き方の癖はどのモデルでも使う
    // (網に書き方の違う候補を足すのは、個人化を知っている M5 系のモデルのときだけ。engine.cpp の kkc_convert)
    std::string tsv;
    if (read_file(dir_ / std::filesystem::path(varf), tsv)) conv.set_variants(tsv);
    // 書き方の癖: 文の種類 (丁寧・崩れ) の判定器 (kkc_register.bin も同じフォルダ。無ければ文の種類を見ずに数える)
    std::string reg;
    if (read_file(dir_ / L"kkc_register.bin", reg)) conv.set_register(reg);
}

void Core::apply(const Settings& s) {
    g_date_style.full_paren = s.date_full_paren;   // 日付の候補の形 (issue #92)
    g_date_style.top = s.date_top;
    use_model(s.model, s.dict);   // 変換モデル・辞書を替えた (同じなら何もしない)
    conv.set_suggest(true);   // 提案は候補に混ぜて種類を添える (Composer)。分けて出す設定は廃止 (ユーザー 2026-10-23「統合の方がわかりやすい」)
    conv.set_latin(s.latin_auto);
    conv.set_typo(s.typo_fix, typo_bias_of(s.typo_level));
    // AI学習 (変わらなければ何もしない)。ストア形式のアプリの中では書かない
    conv.set_ai_learn(s.ai_learn && !in_package() ? user_dir() / L"ai_learn.bin" : std::filesystem::path());
}

SettingsFile& user_settings() {
    static SettingsFile* f = new SettingsFile(user_dir() / L"settings.json");   // 閉じない
    return *f;
}

Core& core() {
    static Core* c = nullptr;
    static std::once_flag once;
    std::call_once(once, [] {
        const auto t0 = std::chrono::steady_clock::now();
        c = new Core();   // 閉じない (プロセスが終わるまで使う)
        perf_log("core_open", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    });
    return *c;
}

static bool reg_dark(const wchar_t* value) {
    DWORD v = 1, sz = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", value,
                     RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS)
        return false;
    return v == 0;
}
bool apps_dark() { return reg_dark(L"AppsUseLightTheme"); }

void open_clip_history() {
    HWND target = GetFocus();   // このスレッド (入力欄のアプリ) で今フォーカスのある窓
    if (!target) target = GetForegroundWindow();
    if (target) target = GetAncestor(target, GA_ROOT);
    AllowSetForegroundWindow(ASFW_ANY);   // 常駐している履歴の窓が前に出られるように
    const std::wstring exe = (module_dir() / L"shunti_clip.exe").wstring();
    const std::wstring args = L"--show " + std::to_wstring(reinterpret_cast<UINT_PTR>(target));
    ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
}

void start_clip_listener() {
    // 前はプロセスに 1 回だけで、入れ直しで止まった常駐が、開いているアプリからは起き直さなかった (12/29 「効かない時がある」)。
    // 今は 1 分に 1 回まで見て、止まっていれば起こす
    static volatile LONGLONG last = 0;
    const LONGLONG now = LONGLONG(GetTickCount64());
    const LONGLONG prev = last;
    if (prev && now - prev < 60000) return;
    if (InterlockedCompareExchange64(&last, now, prev) != prev) return;
    if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\shunti_clip")) { CloseHandle(m); return; }   // もう常駐している
    if (in_package()) return;   // ストア形式のアプリの中から起動すると、起動したプロセスの書き込みもアプリ専用の写しにリダイレクトされる
    // 管理者として動くアプリ・サンドボックス (AppContainer) の中からは起動しない (記録するのは普通の権限の 1 つだけ)
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        TOKEN_ELEVATION el{};
        DWORD ac = 0, n = 0;
        const bool elevated = GetTokenInformation(tok, TokenElevation, &el, sizeof el, &n) && el.TokenIsElevated;
        const bool container = GetTokenInformation(tok, TokenIsAppContainer, &ac, sizeof ac, &n) && ac;
        CloseHandle(tok);
        if (elevated || container) return;
    }
    std::wstring cmd = L"\"" + (module_dir() / L"shunti_clip.exe").wstring() + L"\" --listen";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    // 起動したアプリが閉じても残るように、アプリのジョブから外して起動する (外せなければそのまま)
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi))
        return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
bool system_dark() { return reg_dark(L"SystemUsesLightTheme"); }

}  // namespace win
}  // namespace shunti
