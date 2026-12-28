// shunti IME の声の入力 (shunti_voice.exe、2026-11-16 試作)。タスクバーの Zori-chan を右クリック →「声の入力」で開く。
// 録音も認識もこの PC の中だけ (voice_core.h: 音響モデル E1 → 語の網 → 変換モデル)。声はどこにも送らず、ファイルにも残さない。
// 窓は手書き入力と同じく WS_EX_NOACTIVATE で、押しても入力欄からフォーカスが外れない。候補を押すと SendInput (KEYEVENTF_UNICODE)
// で今の入力欄に送る。部品 (辞書・変換モデル・voice_trie.bin・voice_e1.bin) は窓を開いたときに読み、閉じると返す (IME 本体は重くならない)
// デバッグ版 (build.bat debug、SHUNTI_INPUT_LOG) だけ: 直前の 1 回 (声と結果) を次に話すまで持っておき、「今回の記録を残す」で
// 作者が正しい文とフィードバックを書いて %APPDATA%/shunti IME/voice_log/ に残す (声の wav + voice_log.jsonl の 1 行)。配布版には入らない
#ifdef SHUNTI_INPUT_LOG   // external_recognize (12/09)。配布版は通信の部品を持たない
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif
#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <shlobj.h>
#include <commctrl.h>
#include <imm.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "imm32.lib")
#pragma comment(lib, "comctl32.lib")

#include <algorithm>
#include <cmath>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "strings.h"
#include "../core/json.h"
#include "voice_core.h"
#include "voice_heard_core.h"
#include "voice_ph_core.h"
#include "voice_inline.h"

using namespace shunti;

namespace {

constexpr UINT WM_LOADED = WM_APP + 1;   // 読み込みの結果 (wParam = 1 なら成功)
constexpr UINT WM_FIT = WM_APP + 5;   // ミニの窓の高さを中身に合わせる
constexpr UINT WM_TOGGLE = WM_APP + 4;   // 12/09 ショートカットキー「声の入力」: 開いている窓の録音の開始・停止
constexpr UINT WM_HOLD_START = WM_APP + 7;   // 長押しの割り当てで押した: 押している間だけ録音する
constexpr UINT WM_HOLD_END = WM_APP + 8;     // 長押しの割り当てを離した: 長押しで始めた録音だけ止める
constexpr UINT WM_INLINE = WM_APP + 9;       // ショートカットから: 結果の送り先 (IME の受け取り窓) を覚える
constexpr UINT WM_PREPARING = WM_APP + 3;   // 12/09 音素の辞書を作り始めた (初回だけ)
constexpr UINT WM_RESULT = WM_APP + 2;   // 認識の結果 (lParam = new voice::Result*)
constexpr UINT_PTR TIMER_LIMIT = 1;      // 録音の上限 (話し続けても 30 秒で止める)
constexpr UINT LIMIT_MS = 30000;
constexpr int N_CAND = 6;                // 並べる候補の数
constexpr int RATE = 16000, NBUF = 24, BUF_SAMPLES = RATE / 50;   // 20 ms ずつの録音の器 (スペクトラムを滑らかに動かす。12/09)

#ifdef SHUNTI_INPUT_LOG
constexpr bool VOICE_LOG = true;
#else
constexpr bool VOICE_LOG = false;
#endif

enum class State { Loading, Ready, Recording, Busy, Error };

// 認識の結果 (スレッドから窓へ)。声も一緒に返して、記録を残すときに使う。tree = 文節ツリー (E3b + XS3L0 のときだけ)
struct Done { voice::Result r; voice::Tree tree; std::vector<float> pcm; };

HWND g_wnd = nullptr;
HFONT g_font = nullptr, g_big = nullptr, g_small = nullptr;
UINT g_dpi = 96;
State g_state = State::Loading;
std::wstring g_status;
std::vector<std::wstring> g_cands;

std::string g_lex, g_model;   // エンジンが写さずに読むので、窓を閉じるまで持つ
voice::Recognizer g_rec;
// 音声入力 (β、11/23): 部品 (voice_e2ph.bin・voice_lex_ph.bin・voice_xs2l.bin・voice_hear_ops.tsv) がそろっていれば
// E2plus2 + 迷いごと上位 5 列 + XS2L で認識する。無ければ前の E1 の作り
voice::PhRecognizer g_ph;
bool g_use_ph = false;
std::string g_ph_lex, g_ph_model;
// 12/01: 部品 (voice_e3.bin・voice_xs3l0.bin と上の辞書・表) がそろっていれば E3b + 迷いつきの入口 + XS3L0 で認識し、文節ツリーを出す。
// 1 位の文を文節に分けて並べ、押した文節の区間の候補 (ラティスのエッジ、そこを通る最良のパスのコストの順) から選ぶ。
// 区切りは「短く」「長く」で動かし、後ろはそこから最後までの最良のパスで並べ直す。作者の文字起こし 211 文で、
// 文全体の上位 5 に正解 41.2% → 区間ごとに 5 個から区切りも選べると 65.9% (12/01 測定)
voice::HeardRecognizer g_hr;
bool g_use_heard = false;
std::string g_h_model;
// top = 認識の 1 位の表記 (学習の鍵)、picked = 使う人が区間の候補から選び直した、edited = 打ち直した・足した (学習しない)、
// learned = 覚えた語で 1 位を置き換えた
struct Seg { int s, e; std::wstring text; std::wstring top; bool picked = false, edited = false, learned = false; };
voice::Tree g_tree;
std::wstring g_ipa;            // 聞き取ったキメラ音素の国際音声記号 (12/09)
std::vector<Seg> g_segs;        // 今の文の文節 (音素の位置の区間と表記)
int g_sel = -1;                 // 選んでいる文節 (-1 = 無し)
int g_alt = 0;                  // 選んでいる文 (0 = 文節ツリーの文か 1 位、1〜 = ほかの文)。キーボードの ↑↓ と Enter 用
bool g_discard = false;         // 録音中の Esc: 変換の結果を捨てる
bool g_keys = false;            // キーボードの操作 (RegisterHotKey) を取っているか
bool g_autostart = false;       // ショートカットキーで開いた: 読み込みが済んだらすぐ録音する
bool g_autostart_hold = false;  // 長押しで開いた: 読み込みが済んだら録音を始め、離すまで続ける
bool g_hold = false;            // いまの録音は長押しで始めたもの (離したら止める)
// 12/09 ミニの窓: ショートカットキーで開いたときは、枠だけの小さい窓を入力欄のすぐ下に出す。送るか取り消すと隠れて常駐する
bool g_mini = false;
RECT g_anchor{};                // 入力欄のカーソルの四角 (画面の座標)
// ショートカットから始めたとき (IME の入力欄の中で変換する): 窓は出さず、カーソルの近くに小さな案内だけを出す
HWND g_inbox = nullptr;         // IME の受け取り窓 (WM_COPYDATA の送り先)
bool g_inline = false;
bool g_inline_waiting = false;  // 結果を IME に渡し、確定か取り消しの知らせ待ち
HWND g_tip = nullptr;
std::wstring g_tip_text;
uint32_t g_next_req = 1;
struct InlinePending {
    uint32_t req = 0;
    std::vector<std::vector<std::wstring>> cands;   // 送った文節ごとの候補の並び
};
InlinePending g_inline_pending;
void show_tip(const std::wstring& text);
void hide_tip();
int g_need_h = 0;               // 描いた中身の高さ (ミニの窓の高さを合わせる)
float g_level = 0;              // 録音中の声の大きさ (0〜1)
// 12/09 音声入力終了の自動検知 (設定 voice_auto_commit、12/26 から既定はオン): 話した後 1 秒ほど黙ると録音を止めて変換する
bool g_auto = false;            // この録音で使うか (録音を始めるときに設定を読む)
bool g_auto_send = false;       // 黙って止めた: 結果が来たら送る
bool g_spoke = false;           // この録音で声が出たか
double g_floor_db = 0;          // 静かな時の大きさ (下がる時はすぐ、上がる時はゆっくり追う)
int g_voice_ms = 0;             // 声として数えた長さの合計
int g_quiet_ms = 0;             // 声の後に続いている静かな長さ
// 文節をキーボードで直す (F2)・足す (Insert): その間だけ窓がフォーカスを取り、編集の欄で打つ (日本語入力も使える)
HWND g_edit = nullptr;
HWND g_target = nullptr;        // 直し終えたらフォーカスを返す窓 (送り先の入力欄)
int g_edit_seg = -1;
bool g_edit_new = false;
bool g_editing = false;
// 12/09 見た目: 設定「ツリー状変換候補バーを利用する」がオンならツリー状 (札と線)、オフなら IME の普通の候補の窓のような最低限の表示
bool g_fancy = false;
std::wstring g_edit_orig;       // 直す前の文節 (Esc で戻す)
constexpr COLORREF KEY = RGB(255, 0, 254);   // ミニ + ツリー状: 窓の背景を抜く色 (この色の所は透けて見える)
bool clear_bg() { return g_mini && g_fancy; }
// 12/09 ダークモード: 設定の theme (auto なら Windows のアプリの色) に合わせる。描く色は明るい側で書き、TC で暗い側に写す
bool g_dark = false;
// 12/26 テーマ (表示設定が「カスタム」) のとき: 明るい側で書いた色を、テーマの背景・文字・アクセント・選んだ候補の地に写す
struct Palette { bool on = false; COLORREF bg = 0, text = 0, accent = 0, sel = 0; };
Palette g_pal;
COLORREF mixc(COLORREF a, COLORREF b, double t) {
    auto m = [&](int x, int y) { return BYTE(std::clamp(x + (y - x) * t, 0.0, 255.0) + 0.5); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}
COLORREF TC(COLORREF c) {
    if (c == KEY) return c;
    if (g_pal.on) {
        const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0, b = GetBValue(c) / 255.0;
        const double mx = std::max({r, g, b}), mn = std::min({r, g, b}), L = (mx + mn) / 2, d = mx - mn;
        const double S = d == 0 ? 0 : d / (1 - std::abs(2 * L - 1));
        const bool blue = b > r && b > g;
        if (S > 0.5 && L > 0.3 && L < 0.75) return blue ? g_pal.accent : c;   // 強調色: 青はアクセント、赤 (録音の点) などはそのまま
        if (S > 0.3 && L > 0.8 && blue) return g_pal.sel;                     // 薄い青 (選んだ所の地)
        return mixc(g_pal.bg, g_pal.text, std::clamp((1 - L) / 0.92, 0.0, 1.0));   // 白 → 背景、黒 → 文字、灰はその間
    }
    if (!g_dark) return c;
    const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0, b = GetBValue(c) / 255.0;
    const double mx = std::max({r, g, b}), mn = std::min({r, g, b}), L = (mx + mn) / 2, d = mx - mn;
    const double S = d == 0 ? 0 : d / (1 - std::abs(2 * L - 1));
    if (S > 0.5 && L > 0.3 && L < 0.75) return c;   // 強調色 (青・赤・橙) はそのまま
    // 明るさを裏返す (白 → 暗い灰、黒 → 明るい灰)。色味は残す
    const double L2 = 0.12 + (1 - L) * 0.78;
    auto f = [&](double x) { return mn == mx ? L2 : L2 + (x - L) * (L2 < 0.5 ? L2 / std::max(L, 1e-3) : (1 - L2) / std::max(1 - L, 1e-3)) * 0.6; };
    auto u = [](double x) { return BYTE(std::clamp(x, 0.0, 1.0) * 255 + 0.5); };
    return RGB(u(f(r)), u(f(g)), u(f(b)));
}
// 色ごとの筆 (描くたびに作らない)
HBRUSH SB(COLORREF c) {
    static std::vector<std::pair<COLORREF, HBRUSH>> cache;
    for (auto& e : cache) if (e.first == c) return e.second;
    cache.push_back({c, CreateSolidBrush(c)});
    return cache.back().second;
}
// 録音中のスペクトラム (Android の声の画面と同じ作り): 最後の 512 サンプルの FFT を 80 Hz〜7 kHz の対数の帯に分け、
// 静かな時の底と声の山を追って、その間を 0〜1 にする (底から 12 dB はデッドゾーン、幅は少なくとも 45 dB)
constexpr int BANDS = 32;
float g_spec[BANDS] = {};
struct Spectrum {
    static constexpr int N = 512;
    float floor_ = 0, peak_ = -100;
    void reset() { floor_ = 0; peak_ = -100; for (float& v : g_spec) v = 0; }
    void update(const std::vector<float>& pcm) {
        if (pcm.size() < size_t(N)) return;
        static float re[N], im[N];
        const float* x = pcm.data() + pcm.size() - N;
        for (int i = 0; i < N; i++) { re[i] = x[i] * float(0.5 - 0.5 * std::cos(2 * 3.14159265 * i / (N - 1))); im[i] = 0; }
        for (int i = 1, j = 0; i < N; i++) {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(re[i], re[j]);
        }
        for (int len = 2; len <= N; len <<= 1) {
            const double ang = -2 * 3.14159265 / len;
            for (int i = 0; i < N; i += len)
                for (int k = 0; k < len / 2; k++) {
                    const float c = float(std::cos(ang * k)), sn = float(std::sin(ang * k));
                    const int a = i + k, b = a + len / 2;
                    const float tr = re[b] * c - im[b] * sn, ti = re[b] * sn + im[b] * c;
                    re[b] = re[a] - tr; im[b] = im[a] - ti; re[a] += tr; im[a] += ti;
                }
        }
        float db[BANDS], avg = 0, hi = -200;
        for (int b = 0; b < BANDS; b++) {
            const int lo = std::clamp(int(80.0 * std::pow(7000.0 / 80.0, double(b) / BANDS) * N / RATE), 1, N / 2);
            const int up = std::max(lo + 1, std::clamp(int(80.0 * std::pow(7000.0 / 80.0, double(b + 1) / BANDS) * N / RATE), 1, N / 2));
            float e = 0;
            for (int k = lo; k < up; k++) e = std::max(e, re[k] * re[k] + im[k] * im[k]);
            db[b] = 10 * std::log10(e + 1e-12f);
            avg += db[b] / BANDS;
            hi = std::max(hi, db[b]);
        }
        floor_ = avg < floor_ ? avg : floor_ + (avg - floor_) * 0.005f;
        peak_ = hi > peak_ ? hi : peak_ + (hi - peak_) * 0.005f;
        const float bottom = floor_ + 12, top = std::max(peak_, bottom + 45);
        for (int b = 0; b < BANDS; b++) {
            const float v = std::clamp((db[b] - bottom) / (top - bottom), 0.0f, 1.0f);
            g_spec[b] = v > g_spec[b] ? g_spec[b] * 0.5f + v * 0.5f : g_spec[b] * 0.85f + v * 0.15f;
        }
    }
} g_spectrum;
void draw_spectrum(HDC dc, const RECT& r) {
    const int n = BANDS, gap = std::max(1, MulDiv(2, int(GetDeviceCaps(dc, LOGPIXELSX)), 96));
    const int bw = std::max(1, (int(r.right - r.left) - gap * (n - 1)) / n);
    const int mid = (r.top + r.bottom) / 2, maxh = (r.bottom - r.top) / 2;
    for (int i = 0; i < n; i++) {
        const int h = std::max(1, int(g_spec[i] * maxh));
        const int x = r.left + i * (bw + gap);
        RECT b{x, mid - h, x + bw, mid + h};
        FillRect(dc, &b, SB(TC(RGB(66, 133, 244))));
    }
}
// ミニの窓の見た目を設定に合わせる: ツリー状なら枠も背景も無し (札と線だけが浮く)、最低限なら白地に細い枠
void apply_style() {
    if (!g_mini || !g_wnd) return;
    LONG_PTR ex = GetWindowLongPtrW(g_wnd, GWL_EXSTYLE), st = GetWindowLongPtrW(g_wnd, GWL_STYLE);
    if (g_fancy) { ex |= WS_EX_LAYERED; st &= ~WS_BORDER; }
    else { ex &= ~WS_EX_LAYERED; st |= WS_BORDER; }
    SetWindowLongPtrW(g_wnd, GWL_EXSTYLE, ex);
    SetWindowLongPtrW(g_wnd, GWL_STYLE, st);
    if (g_fancy) SetLayeredWindowAttributes(g_wnd, KEY, 0, LWA_COLORKEY);
    SetWindowPos(g_wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}
std::vector<RECT> g_hit_seg, g_hit_cand, g_hit_alt;   // 描いた所 (押した所の判定用。paint が書く)
RECT g_hit_sent{}, g_hit_short{}, g_hit_long{};
std::wstring g_last_sent;       // 送った文 (デバッグ版の記録の窓に先に入れる)

HWAVEIN g_wi = nullptr;
WAVEHDR g_hdr[NBUF];
std::vector<int16_t> g_bufs[NBUF];
int g_queued = 0;
bool g_capturing = false;
std::vector<float> g_pcm;

// 直前の 1 回 (デバッグ版の記録用)。次に話すと置き換わる
std::unique_ptr<Done> g_last;
int g_last_chosen = -1;      // 押した候補の番号 (押していなければ -1)
std::wstring g_last_time;    // 話し終えた時刻 (記録のファイル名)
HWND g_form = nullptr, g_ans = nullptr, g_fb = nullptr;
int g_saved = 0;

int px(int v) { return MulDiv(v, int(g_dpi), 96); }
void load_learn();

std::filesystem::path exe_dir() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return std::filesystem::path(p).parent_path();
}

bool slurp(const std::filesystem::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return !out.empty();
}

struct Layout { RECT button, status, cands[N_CAND], keep; };
Layout layout() {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    Layout l{};
    const int m = px(8), bh = px(48), sh = px(22), ch = px(34);
    if (g_mini) {   // ミニ: 大きいボタンは無し。上に状態の 1 行
        l.button = {};
        l.status = {m + px(16), px(6), rc.right - m, px(6) + sh};
    } else {
        l.button = {m, m, rc.right - m, m + bh};
        l.status = {m, l.button.bottom + px(4), rc.right - m, l.button.bottom + px(4) + sh};
    }
    int y = l.status.bottom + px(4);
    for (int i = 0; i < N_CAND; i++, y += ch + px(3)) l.cands[i] = {m, y, rc.right - m, y + ch};
    l.keep = {rc.right - m - px(180), rc.bottom - m - px(28), rc.right - m, rc.bottom - m};   // 窓の下 (文節ツリーの窓は高いので、候補の下でなく)
    return l;
}

bool in(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// 12/09 キーボードだけで使えるように: 録音中・変換中・結果を出している間だけ、Enter・Esc・矢印・数字などを
// RegisterHotKey で取る (窓はフォーカスを取らないので、入力欄のアプリに行くキーを横取りする)。済んだら返す
enum HotId { HK_ENTER = 1, HK_ESC, HK_LEFT, HK_RIGHT, HK_UP, HK_DOWN, HK_SLEFT, HK_SRIGHT, HK_SPACE, HK_TAB, HK_DEL, HK_F2, HK_INS, HK_BACK, HK_LAST = HK_BACK, HK_TYPE = 100 };   // HK_TYPE + 仮想キー = 英字・数字のキー (押すとその文節を打ち直す)
void update_keys() {
    const bool shown = g_wnd && IsWindowVisible(g_wnd);
    const bool want = !g_editing && shown && (g_state == State::Recording || g_state == State::Busy || (g_state == State::Ready && (!g_cands.empty() || g_mini)));
    if (want == g_keys || !g_wnd) return;
    g_keys = want;
    if (want) {
        const struct { int id; UINT mod, vk; } ks[] = {{HK_ENTER, 0, VK_RETURN}, {HK_ESC, 0, VK_ESCAPE}, {HK_LEFT, 0, VK_LEFT},
            {HK_RIGHT, 0, VK_RIGHT}, {HK_UP, 0, VK_UP}, {HK_DOWN, 0, VK_DOWN}, {HK_SLEFT, MOD_SHIFT, VK_LEFT},
            {HK_SRIGHT, MOD_SHIFT, VK_RIGHT}, {HK_SPACE, 0, VK_SPACE}, {HK_TAB, 0, VK_TAB}, {HK_DEL, 0, VK_DELETE}, {HK_F2, 0, VK_F2},
            {HK_INS, 0, VK_INSERT}, {HK_BACK, 0, VK_BACK}};
        for (auto& k : ks) RegisterHotKey(g_wnd, k.id, k.mod, k.vk);
        for (UINT vk = '0'; vk <= '9'; vk++) RegisterHotKey(g_wnd, HK_TYPE + int(vk), MOD_NOREPEAT, vk);
        for (UINT vk = 'A'; vk <= 'Z'; vk++) RegisterHotKey(g_wnd, HK_TYPE + int(vk), MOD_NOREPEAT, vk);
    } else {
        for (int id = HK_ENTER; id <= HK_LAST; id++) UnregisterHotKey(g_wnd, id);
        for (UINT vk = '0'; vk <= '9'; vk++) UnregisterHotKey(g_wnd, HK_TYPE + int(vk));
        for (UINT vk = 'A'; vk <= 'Z'; vk++) UnregisterHotKey(g_wnd, HK_TYPE + int(vk));
    }
}
void set_status(State s, const std::wstring& msg) {
    g_state = s;
    g_status = msg;
    update_keys();
    if (g_inline) {
        if (s == State::Recording) show_tip(T(359));
        else if (s == State::Busy) show_tip(T(360));
        else hide_tip();
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// 12/09: 音素の辞書 (89MB) は配らず、初回に普通の辞書 (kkc_lex.bin) から作って %LOCALAPPDATA%\shunti IME に控える。
// 控えの横の .src に元の辞書の大きさとハッシュを書き、辞書が替わったら作り直す。配布物に voice_lex_ph.bin があればそれを使う
bool load_lex_ph(const std::filesystem::path& d, HWND wnd) {
    if (std::filesystem::exists(d / L"voice_lex_ph.bin")) return slurp(d / L"voice_lex_ph.bin", g_ph_lex);
    std::string lex;
    if (!slurp(d / L"kkc_lex.bin", lex)) return false;
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : lex) h = (h ^ c) * 1099511628211ull;
    const std::string tag = std::to_string(lex.size()) + " " + std::to_string(h);
    std::filesystem::path cd;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) cd = std::filesystem::path(p) / L"shunti IME";
    CoTaskMemFree(p);
    std::string old;
    if (!cd.empty() && slurp(cd / L"voice_lex_ph.src", old) && old == tag && slurp(cd / L"voice_lex_ph.bin", g_ph_lex)) return true;
    PostMessageW(wnd, WM_PREPARING, 0, 0);
    size_t n = 0;
    uint8_t* b = kkc_make_lex_ph((const uint8_t*)lex.data(), lex.size(), &n);
    if (!b) return false;
    g_ph_lex.assign((const char*)b, n);
    kkc_free_buf(b);
    if (!cd.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cd, ec);
        { std::ofstream f(cd / L"voice_lex_ph.bin", std::ios::binary); f.write(g_ph_lex.data(), std::streamsize(g_ph_lex.size())); }
        { std::ofstream f(cd / L"voice_lex_ph.src", std::ios::binary); f << tag; }
    }
    return true;
}

void load_async() {
    HWND wnd = g_wnd;
    std::thread([wnd] {
        const auto d = exe_dir();
        std::string trie, e1, e2, e3, var;
        auto variants = [&] {
            slurp(d / L"voice_variants.tsv", var);
            const int nv = MultiByteToWideChar(CP_UTF8, 0, var.data(), int(var.size()), nullptr, 0);
            std::u16string v16(size_t(nv), 0);
            MultiByteToWideChar(CP_UTF8, 0, var.data(), int(var.size()), (wchar_t*)v16.data(), nv);
            return v16;
        };
        if (load_lex_ph(d, wnd) && slurp(d / L"voice_xs3l0.bin", g_h_model) && slurp(d / L"voice_e3.bin", e3)) {
            g_use_heard = g_hr.open((const uint8_t*)g_ph_lex.data(), g_ph_lex.size(), (const uint8_t*)g_h_model.data(), g_h_model.size(),
                                    (const uint8_t*)e3.data(), e3.size(), (d / L"voice_hear_ops.tsv").string().c_str(), variants());
            if (g_use_heard) { PostMessageW(wnd, WM_LOADED, 1, 0); return; }
        }
        if (!g_ph_lex.empty() && slurp(d / L"voice_xs2l.bin", g_ph_model) && slurp(d / L"voice_e2ph.bin", e2)) {
            const std::u16string v16 = variants();
            g_use_ph = g_ph.open((const uint8_t*)g_ph_lex.data(), g_ph_lex.size(), (const uint8_t*)g_ph_model.data(), g_ph_model.size(),
                                 (const uint8_t*)e2.data(), e2.size(), (d / L"voice_hear_ops.tsv").string().c_str(), v16);
            if (g_use_ph) { PostMessageW(wnd, WM_LOADED, 1, 0); return; }
        }
        bool ok = slurp(d / L"kkc_lex.bin", g_lex) && slurp(d / L"kkc_model.bin", g_model) && slurp(d / L"voice_trie.bin", trie) &&
                  slurp(d / L"voice_e1.bin", e1);
        if (ok)
            ok = g_rec.open((const uint8_t*)g_lex.data(), g_lex.size(), (const uint8_t*)g_model.data(), g_model.size(),
                            (const uint8_t*)trie.data(), trie.size(), (const uint8_t*)e1.data(), e1.size());
        PostMessageW(wnd, WM_LOADED, ok ? 1 : 0, 0);
    }).detach();
}

// ---- 録音 (waveIn、16 kHz・モノラル・16 ビット。器が埋まるたびに窓へ MM_WIM_DATA が来る)
bool start_capture() {
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 1;
    wf.nSamplesPerSec = RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 2;
    wf.nAvgBytesPerSec = RATE * 2;
    if (waveInOpen(&g_wi, WAVE_MAPPER, &wf, DWORD_PTR(g_wnd), 0, CALLBACK_WINDOW) != MMSYSERR_NOERROR) { g_wi = nullptr; return false; }
    g_pcm.clear();
    g_queued = 0;
    for (int i = 0; i < NBUF; i++) {
        g_bufs[i].assign(BUF_SAMPLES, 0);
        g_hdr[i] = WAVEHDR{};
        g_hdr[i].lpData = reinterpret_cast<LPSTR>(g_bufs[i].data());
        g_hdr[i].dwBufferLength = DWORD(BUF_SAMPLES * 2);
        waveInPrepareHeader(g_wi, &g_hdr[i], sizeof(WAVEHDR));
        if (waveInAddBuffer(g_wi, &g_hdr[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) g_queued++;
    }
    g_capturing = true;
    if (waveInStart(g_wi) != MMSYSERR_NOERROR) {
        g_capturing = false;
        waveInReset(g_wi);
        for (int i = 0; i < NBUF; i++) waveInUnprepareHeader(g_wi, &g_hdr[i], sizeof(WAVEHDR));
        waveInClose(g_wi);
        g_wi = nullptr;
        return false;
    }
    return true;
}

void stop_capture() {
    if (!g_wi || !g_capturing) return;
    g_capturing = false;
    waveInReset(g_wi);   // 残りの器が MM_WIM_DATA で返ってくる。全部返ったら閉じて認識する (on_data)
}

#ifdef SHUNTI_INPUT_LOG
// 12/09: 手元で別の聞き取りを試す窓口 (デバッグ版だけ。設定の画面には出さない)。%LOCALAPPDATA%\shunti IME\voice_external.txt に
// 「127.0.0.1 ポート」があれば、録音をそこへ送り (int32 のサンプル数 + float32 の PCM)、返った文 (int32 のバイト数 + UTF-8) を候補の先頭に出す
std::u16string external_recognize(const std::vector<float>& pcm, double* ms) {
    PWSTR p = nullptr;
    std::filesystem::path f;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) f = std::filesystem::path(p) / L"shunti IME" / L"voice_external.txt";
    CoTaskMemFree(p);
    std::string cfg;
    if (f.empty() || !slurp(f, cfg)) return {};
    char host[64] = {};
    int port = 0;
    if (sscanf_s(cfg.c_str(), "%63s %d", host, unsigned(sizeof host), &port) != 2 || port <= 0) return {};
    if (strcmp(host, "127.0.0.1") != 0) return {};   // 声をこの PC の外へ送らない
    const auto t0 = std::chrono::steady_clock::now();
    static bool wsa = [] { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }();
    if (!wsa) return {};
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return {};
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(u_short(port));
    inet_pton(AF_INET, host, &a.sin_addr);
    std::u16string out;
    if (connect(s, (sockaddr*)&a, sizeof a) == 0) {
        auto send_all = [&](const char* d, int n) { while (n > 0) { const int k = send(s, d, n, 0); if (k <= 0) return false; d += k; n -= k; } return true; };
        auto recv_all = [&](char* d, int n) { while (n > 0) { const int k = recv(s, d, n, 0); if (k <= 0) return false; d += k; n -= k; } return true; };
        const int32_t n = int32_t(pcm.size());
        int32_t len = 0;
        if (send_all((const char*)&n, 4) && send_all((const char*)pcm.data(), n * 4) && recv_all((char*)&len, 4) && len > 0 && len < (1 << 20)) {
            std::string u(size_t(len), char(0));
            if (recv_all(u.data(), len)) {
                const int nw = MultiByteToWideChar(CP_UTF8, 0, u.data(), len, nullptr, 0);
                out.resize(size_t(nw));
                MultiByteToWideChar(CP_UTF8, 0, u.data(), len, (wchar_t*)out.data(), nw);
            }
        }
    }
    closesocket(s);
    if (ms) *ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}
#endif

void recognize_async() {
    std::vector<float> pcm = std::move(g_pcm);
    g_pcm.clear();
    if (g_discard) { g_discard = false; return; }   // 録音中に取り消した
    if (pcm.size() < size_t(RATE / 4)) { set_status(State::Ready, T(242)); return; }
    set_status(State::Busy, T(239));
    HWND wnd = g_wnd;
    std::thread([wnd, pcm = std::move(pcm)]() mutable {
        Done* d;
        if (g_use_heard) {
            voice::HeardResult hr = g_hr.recognize(pcm.data(), int(pcm.size()));
            d = new Done{hr, std::move(hr.tree), {}};
        } else {
            d = new Done{g_use_ph ? g_ph.recognize(pcm.data(), int(pcm.size())) : g_rec.recognize(pcm.data(), int(pcm.size())), {}, {}};
        }
#ifdef SHUNTI_INPUT_LOG
        double ems = 0;
        const std::u16string ext = external_recognize(pcm, &ems);
        if (!ext.empty()) {   // 手元で試す別の聞き取り: 候補の先頭に (文節ツリーはこちらの変換の区切りなので出さない)
            auto& c = d->r.cands;
            c.erase(std::remove(c.begin(), c.end(), ext), c.end());
            c.insert(c.begin(), ext);
            d->tree = voice::Tree();
            d->r.conv_ms += ems;
        }
#endif
        if (VOICE_LOG) d->pcm = std::move(pcm);
        PostMessageW(wnd, WM_RESULT, 0, LPARAM(d));
    }).detach();
}

void on_data(WAVEHDR* h) {
    const int16_t* s = reinterpret_cast<const int16_t*>(h->lpData);
    double e = 0;
    for (DWORD i = 0; i < h->dwBytesRecorded / 2; i++) { g_pcm.push_back(s[i] / 32768.0f); e += double(s[i]) * s[i]; }
    if (h->dwBytesRecorded) {   // 声の大きさ (-60〜0 dB を 0〜1)
        const double db = 10 * std::log10(e / (h->dwBytesRecorded / 2) / (32768.0 * 32768.0) + 1e-10);
        g_level = float(std::clamp((db + 60) / 60, 0.0, 1.0));
        g_spectrum.update(g_pcm);
        InvalidateRect(g_wnd, nullptr, FALSE);
        if (g_inline && g_tip) InvalidateRect(g_tip, nullptr, FALSE);
        // 無音で自動確定: 声 (-40 dB 超) が出た後、最大から 25 dB 以上下がった静かな状態が 1 秒続いたら止める
        if (g_auto && g_capturing && g_state == State::Recording) {
            // 12/09 直し: 決め打ちの dB をやめ、静かな時の大きさ (底) からの差で見る。底 + 15 dB を声、底 + 8 dB 未満を静か
            // (間はどちらでもなく、静かな長さを数え直さない)。声が合わせて 0.3 秒を超えてから、静かが 1 秒続いたら止める
            const int ms = int(h->dwBytesRecorded / 2 * 1000 / RATE);
            g_floor_db = db < g_floor_db ? db : g_floor_db + (db - g_floor_db) * 0.002;
            if (db > g_floor_db + 15) { g_voice_ms += ms; g_quiet_ms = 0; if (g_voice_ms >= 300) g_spoke = true; }
            else if (db < g_floor_db + 8) g_quiet_ms += ms;
            if (g_spoke && g_quiet_ms >= 1000) { g_auto_send = true; g_spoke = false; PostMessageW(g_wnd, WM_TOGGLE, 0, 0); }
        }
    }
    g_queued--;
    if (g_capturing) {
        if (waveInAddBuffer(g_wi, h, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) g_queued++;
        return;
    }
    if (g_queued > 0) return;
    for (int i = 0; i < NBUF; i++) waveInUnprepareHeader(g_wi, &g_hdr[i], sizeof(WAVEHDR));
    waveInClose(g_wi);
    g_wi = nullptr;
    recognize_async();
}

// 今フォーカスのある入力欄へ字を送る (この窓はフォーカスを取らないので、送り先は話す前の入力欄のまま)
void send_text(const std::wstring& t) {
    std::vector<INPUT> v;
    for (wchar_t c : t) {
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

// ---- 文節ツリー (E3b + XS3L0 のとき)
std::wstring wstr(const std::u16string& s) { return std::wstring(s.begin(), s.end()); }
std::wstring sentence() { std::wstring t; for (auto& s : g_segs) t += s.text; return t; }
// 位置 p から最後までの最良の区切りを g_segs の後ろに足す。最後まで届かなければ false (足さない)
bool fill_from(int p) {
    const auto b = g_tree.best_from(p);
    if (p < g_tree.n && (b.empty() || b.back().second != g_tree.n)) return false;
    for (auto& x : b) { const std::wstring t = wstr(g_tree.text_of(x)); g_segs.push_back({x.first, x.second, t, t}); }
    return true;
}
// 選んでいる文節の区切りを動かす (dir = -1 短く・+1 長く)。動かせる終わりのうち、後ろを最後まで並べられる一番近いもの
void move_end(int dir) {
    if (g_sel < 0 || g_sel >= int(g_segs.size())) return;
    const Seg cur = g_segs[size_t(g_sel)];
    std::vector<int> ends = g_tree.ends_from(cur.s);
    if (dir < 0) std::reverse(ends.begin(), ends.end());
    for (int e : ends) {
        if ((dir < 0 && e >= cur.e) || (dir > 0 && e <= cur.e)) continue;
        const std::vector<Seg> keep = g_segs;
        g_segs.resize(size_t(g_sel));
        { const std::wstring t = wstr(g_tree.text_of({cur.s, e})); g_segs.push_back({cur.s, e, t, t}); }
        if (fill_from(e)) return;
        g_segs = keep;
    }
}
void clear_tree() { g_tree = voice::Tree{}; g_segs.clear(); g_sel = -1; g_alt = 0; }
RECT g_hit_close{};   // 小さい窓の閉じるボタン
void hide_mini() {
    if (g_inline) { hide_tip(); update_keys(); return; }
    if (!g_mini) return;
    ShowWindow(g_wnd, SW_HIDE);
    update_keys();
}
// ---- 12/09 声の学習 (候補の選び直しだけから学ぶ。打ち直し・足した文節は、言ったことと別の事かもしれないので学ばない) ----
// 1. 語: 「認識の 1 位が X の区間で、使う人は Y を選んだ」を数え、次から X が 1 位の区間の候補に Y があれば Y を 1 位にする。
//    作者の録音 357 文の見積もり (12/09): 同じ語を言い直す場面で文の一致 41.5% → 51.5%、壊れた文 1。
//    助詞・同音の語を文脈なしで覚えると壊れる (が → 画、見る → 観る) ので、4 音素以上で、両方に漢字・カタカナ・英数字がある時だけ
// 2. 音素の癖: 選んだ候補のエッジを作った聞き間違いの操作 (CS b m など) を数え、選ばれなかった 1 位の操作は引く。
//    数に応じて、その操作で作るエッジのコストを下げる (出やすく)・上げる。全体の表 (hear_ops) が土台で、使う人の分を足し引きする
// 記録は %APPDATA%\shunti IME\voice_learn.tsv (W TAB X TAB Y TAB 回数 / O TAB 種類 TAB 正解 TAB 聞いた TAB 回数)
// 12/09 設定「声の入力の学習 (β)」(voice_learn、既定はオフ)。録音を始めるたびに設定と記録を読み直す (リセットもそこで効く)。
// 学びすぎないよう控えめに: 語は 2 回選び直してから当てる。聞き間違いの型は 3 回から、1 回 100・最大 500 だけ動かす
bool g_learn_on = false;
constexpr int WORD_MIN = 2, OP_MIN = 3, OP_STEP = 100, OP_MAX = 500;
std::map<std::pair<std::wstring, std::wstring>, int> g_wlearn;
std::map<std::string, int> g_oplearn;
std::filesystem::path learn_path() {
    wchar_t ad[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, ad))) return {};
    return std::filesystem::path(ad) / L"shunti IME" / L"voice_learn.tsv";
}
std::string u8(const std::wstring& w) {
    std::string o(size_t(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), o.data(), int(o.size()), nullptr, nullptr);
    return o;
}
std::wstring w16(const std::string& s) {
    std::wstring o(size_t(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), o.data(), int(o.size()));
    return o;
}
int op_bias_of(int n) { const int a = std::abs(n); if (a < OP_MIN) return 0; const int v = std::min(OP_MAX, OP_STEP * (a - OP_MIN + 1)); return n > 0 ? -v : v; }
void apply_op_bias() {
    std::string t;
    if (!g_learn_on) { voice::HeardRecognizer::set_op_bias(t); return; }
    for (auto& kv : g_oplearn) if (kv.second) t += kv.first + "\t" + std::to_string(op_bias_of(kv.second)) + "\n";
    voice::HeardRecognizer::set_op_bias(t);
}
void load_learn() {
    g_wlearn.clear();
    g_oplearn.clear();
    std::string t;
    const auto p = learn_path();
    if (p.empty() || !slurp(p, t)) { apply_op_bias(); return; }
    size_t a = 0;
    while (a < t.size()) {
        size_t b = t.find('\n', a);
        if (b == std::string::npos) b = t.size();
        std::vector<std::string> f;
        for (size_t x = a, y; x <= b; x = y + 1) { y = t.find('\t', x); if (y == std::string::npos || y > b) y = b; f.push_back(t.substr(x, y - x)); }
        auto num = [](const std::string& v) { int n = 0; bool neg = !v.empty() && v[0] == '-'; for (char c : v) if (c >= '0' && c <= '9') n = n * 10 + (c - '0'); return neg ? -n : n; };
        if (f.size() == 4 && f[0] == "W") g_wlearn[{w16(f[1]), w16(f[2])}] = num(f[3]);
        else if (f.size() == 5 && f[0] == "O") g_oplearn[f[1] + "\t" + f[2] + "\t" + f[3]] = num(f[4]);
        a = b + 1;
    }
    apply_op_bias();
}
void save_learn() {
    const auto p = learn_path();
    if (p.empty()) return;
    std::string o;
    for (auto& kv : g_wlearn) if (kv.second) o += "W\t" + u8(kv.first.first) + "\t" + u8(kv.first.second) + "\t" + std::to_string(kv.second) + "\n";
    for (auto& kv : g_oplearn) if (kv.second) o += "O\t" + kv.first + "\t" + std::to_string(kv.second) + "\n";
    std::ofstream(p, std::ios::binary) << o;
}
bool word_ok(const std::wstring& w) {   // 漢字・カタカナ・英数字を含む
    for (wchar_t c : w)
        if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x30A0 && c <= 0x30FF) || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') ||
            (c >= 0xFF10 && c <= 0xFF5A))
            return true;
    return false;
}
// 認識の結果に覚えた語を当てる (1 位の区切りの文節ごと)
void apply_learned() {
    if (!g_learn_on) return;
    for (auto& sg : g_segs) {
        if (sg.s < 0) continue;
        auto it = g_tree.span.find({sg.s, sg.e});
        if (it == g_tree.span.end()) continue;
        int best = 0;
        std::wstring pick;
        for (auto& c : it->second) {
            const std::wstring t = wstr(c.text);
            auto l = g_wlearn.find({sg.top, t});
            if (l != g_wlearn.end() && l->second >= WORD_MIN && l->second > best) { best = l->second; pick = t; }
        }
        if (!pick.empty() && pick != sg.text) { sg.text = pick; sg.learned = true; }
    }
}
// 送る時: 選び直した文節から学ぶ
void learn_from_segs() {
    if (!g_learn_on) return;
    bool changed = false;
    for (auto& sg : g_segs) {
        if (sg.s < 0 || sg.edited || !sg.picked || sg.text == sg.top) {
            // 覚えた語で置き換えたのに、使う人が元の 1 位に戻した: その語を弱める
            continue;
        }
        auto it = g_tree.span.find({sg.s, sg.e});
        if (it == g_tree.span.end()) continue;
        const voice::Tree::Cand *chosen = nullptr, *top = nullptr;
        for (auto& c : it->second) { const std::wstring t = wstr(c.text); if (t == sg.text) chosen = &c; if (t == sg.top) top = &c; }
        if (!chosen) continue;
        if (sg.e - sg.s >= 4 && word_ok(sg.top) && word_ok(sg.text)) {
            g_wlearn[{sg.top, sg.text}]++;
            changed = true;
        }
        for (int o : {chosen->op1, chosen->op2}) if (o >= 0) { const std::string n = voice::HeardRecognizer::op_name(o); if (!n.empty()) { g_oplearn[n]++; changed = true; } }
        if (top) for (int o : {top->op1, top->op2}) if (o >= 0) { const std::string n = voice::HeardRecognizer::op_name(o); if (!n.empty()) { g_oplearn[n]--; changed = true; } }
    }
    // 覚えた語を当てた文節を、使う人が別の候補に替えた: 当てた語を 1 回引く
    for (auto& sg : g_segs)
        if (sg.learned && sg.picked)
            for (auto& kv : g_wlearn) if (kv.first.first == sg.top && kv.first.second != sg.text && kv.second > 0) { kv.second--; changed = true; }
    if (changed) { apply_op_bias(); save_learn(); }
}

void sent_done(const std::wstring& t, int chosen) {
    send_text(t);
    g_last_chosen = chosen;
    g_last_sent = t;
    g_cands.clear();
    clear_tree();
    set_status(State::Ready, T(238));
    hide_mini();
}

// 設定 (%APPDATA%\shunti IME\settings.json) の key が true か
bool read_setting(const char* key, bool def = false) {   // def = 設定の書き出しに無いときの値 (settings.h の既定と合わせる)
    wchar_t ad[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, ad))) return def;
    std::string t;
    if (!slurp(std::filesystem::path(ad) / L"shunti IME" / L"settings.json", t)) return def;
    const size_t k = t.find(std::string("\"") + key + "\"");
    if (k == std::string::npos) return def;
    const size_t c = t.find(':', k);
    return c != std::string::npos && t.compare(t.find_first_not_of(" 	", c + 1), 4, "true") == 0;
}

// 設定の theme: dark なら暗い、light なら明るい、それ以外 (auto) は Windows のアプリの色
bool read_dark() {
    wchar_t ad[MAX_PATH];
    std::string t;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, ad))) slurp(std::filesystem::path(ad) / L"shunti IME" / L"settings.json", t);
    const size_t k = t.find("\"theme\"");
    if (k != std::string::npos) {
        const size_t q = t.find('"', t.find(':', k) + 1);
        if (q != std::string::npos) {
            const std::string v = t.substr(q + 1, t.find('"', q + 1) - q - 1);
            if (v == "dark") return true;
            if (v == "light") return false;
        }
    }
    DWORD v = 1, sz = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                        RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS && v == 0;
}
void dark_caption() {   // 普通の窓のタイトルバーも暗く (DWMWA_USE_IMMERSIVE_DARK_MODE)
    const BOOL on = g_dark;
    DwmSetWindowAttribute(g_wnd, 20, &on, sizeof on);
}

// ---- ショートカットからのときの小さな案内 (IME のモード表示と同じ見た目: 同じフォント・色・暗/明・角)
struct TipStyle {
    COLORREF bg = RGB(255, 255, 255), border = RGB(200, 200, 204), text = RGB(32, 32, 32), accent = RGB(30, 84, 199);
    int radius = 8, font_scale = 100;
    std::wstring face = L"Yu Gothic UI";
};
COLORREF tip_hex(const std::string& s, COLORREF def) {
    if (s.size() != 7 || s[0] != '#') return def;
    auto h = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int v[6];
    for (int i = 0; i < 6; i++) { v[i] = h(s[size_t(i + 1)]); if (v[i] < 0) return def; }
    return RGB(v[0] * 16 + v[1], v[2] * 16 + v[3], v[4] * 16 + v[5]);
}
bool system_dark() {
    DWORD v = 1, sz = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                        RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS && v == 0;
}
TipStyle tip_style() {
    TipStyle st;
    wchar_t ad[MAX_PATH];
    std::string raw;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, ad))) slurp(std::filesystem::path(ad) / L"shunti IME" / L"settings.json", raw);
    shunti::json::Value v;
    const bool has = !raw.empty() && shunti::json::Parser(raw).parse(v) && v.type == shunti::json::Value::Object;
    std::string theme = has ? v.get_str("theme", "auto") : "auto";
    if (theme != "auto" && theme != "light" && theme != "dark" && theme != "custom") theme = "auto";
    // モードの表示 (mode_tip.h) と同じく、既定の色は Windows のアプリの明暗に従う (custom のときだけ設定の色)
    const bool dark = system_dark();
    if (dark) { st.bg = RGB(0x2A, 0x2A, 0x2A); st.border = RGB(0x55, 0x55, 0x55); st.text = RGB(0xF2, 0xF2, 0xF7); st.accent = RGB(0x5B, 0x9B, 0xFF); }
    if (has && theme == "custom") {
        const shunti::json::Value* tc = v.get("theme_custom");
        const shunti::json::Value* set = tc && tc->type == shunti::json::Value::Object ? tc->get(dark ? "dark" : "light") : nullptr;
        if (set && set->type == shunti::json::Value::Object) {
            st.bg = tip_hex(set->get_str("tip_bg", ""), st.bg);
            st.border = tip_hex(set->get_str("tip_border", ""), st.border);
            st.text = tip_hex(set->get_str("tip_text", ""), st.text);
            st.accent = tip_hex(set->get_str("accent", ""), st.accent);
            const std::string f = set->get_str("font", "");
            if (!f.empty()) {
                const int n = MultiByteToWideChar(CP_UTF8, 0, f.data(), int(f.size()), nullptr, 0);
                std::wstring w(size_t(n), L'\0');
                MultiByteToWideChar(CP_UTF8, 0, f.data(), int(f.size()), w.data(), n);
                st.face = w;
            }
            if (const shunti::json::Value* r = set->get("radius"); r && r->type == shunti::json::Value::Number) st.radius = std::clamp(int(r->num), 0, 32);
            if (const shunti::json::Value* fs = set->get("font_scale"); fs && fs->type == shunti::json::Value::Number) st.font_scale = std::clamp(int(fs->num), 50, 200);
        }
    }
    return st;
}
// 小さい窓の色 (テーマが「カスタム」のときだけ。それ以外は今まで通り明暗だけ)
Palette load_palette() {
    Palette p;
    wchar_t ad[MAX_PATH];
    std::string raw;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, ad))) slurp(std::filesystem::path(ad) / L"shunti IME" / L"settings.json", raw);
    shunti::json::Value v;
    if (raw.empty() || !shunti::json::Parser(raw).parse(v) || v.type != shunti::json::Value::Object || v.get_str("theme", "") != "custom") return p;
    const shunti::json::Value* tc = v.get("theme_custom");
    const shunti::json::Value* set = tc && tc->type == shunti::json::Value::Object ? tc->get(system_dark() ? "dark" : "light") : nullptr;
    if (!set || set->type != shunti::json::Value::Object) return p;
    const bool dk = system_dark();
    p.bg = tip_hex(set->get_str("bg", ""), dk ? RGB(0x2A, 0x2A, 0x2A) : RGB(0xFB, 0xFB, 0xFC));
    p.text = tip_hex(set->get_str("text", ""), dk ? RGB(0xF2, 0xF2, 0xF7) : RGB(0x1C, 0x1C, 0x1E));
    p.accent = tip_hex(set->get_str("accent", ""), dk ? RGB(0x5B, 0x9B, 0xFF) : RGB(0x1E, 0x54, 0xC7));
    p.sel = tip_hex(set->get_str("sel_bg", ""), dk ? RGB(0x27, 0x40, 0x70) : RGB(0xDC, 0xE7, 0xFD));
    p.on = true;
    return p;
}
HFONT tip_font(const TipStyle& st, int dpi) {
    const int px = std::max(1, MulDiv(MulDiv(20, st.font_scale, 100), dpi, 96));
    return CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, st.face.c_str());
}
void tip_metrics(int dpi, const std::wstring& text, int& w, int& h) {
    const TipStyle st = tip_style();
    HDC dc = GetDC(nullptr);
    SIZE sz{};
    if (dc) {
        HFONT f = tip_font(st, dpi);
        HGDIOBJ of = SelectObject(dc, f);
        GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &sz);
        SelectObject(dc, of);
        DeleteObject(f);
        ReleaseDC(nullptr, dc);
    }
    const int pad = MulDiv(10, dpi, 96), gap = MulDiv(8, dpi, 96), barw = MulDiv(52, dpi, 96);
    h = MulDiv(34, dpi, 96);
    w = std::max(MulDiv(80, dpi, 96), pad * 2 + int(sz.cx) + gap + barw);
}
LRESULT CALLBACK tip_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (dc) {
            RECT rc;
            GetClientRect(h, &rc);
            int dpi = int(GetDpiForWindow(h));
            if (dpi <= 0) dpi = 96;
            const TipStyle st = tip_style();
            const int arc = std::clamp(st.radius, 0, 32) == 8 ? 10 : MulDiv(int(std::lround(st.radius * 10.0 / 8.0)), dpi, 96);
            HBRUSH br = CreateSolidBrush(st.bg);
            HPEN pen = CreatePen(PS_SOLID, 1, st.border);
            HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
            RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, arc, arc);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(br);
            DeleteObject(pen);
            const int pad = MulDiv(10, dpi, 96), gap = MulDiv(8, dpi, 96), barw = MulDiv(52, dpi, 96), barh = MulDiv(6, dpi, 96);
            RECT tr = rc;
            tr.left += pad;
            tr.right -= pad + barw + gap;
            HFONT f = tip_font(st, dpi);
            HGDIOBJ of = SelectObject(dc, f);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, st.text);
            DrawTextW(dc, g_tip_text.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            const int bx0 = rc.right - pad - barw, by0 = (rc.top + rc.bottom - barh) / 2;
            RECT track{bx0, by0, bx0 + barw, by0 + barh};
            HBRUSH tb = CreateSolidBrush(st.border);
            HPEN bp = CreatePen(PS_SOLID, 1, st.border);
            HGDIOBJ ot = SelectObject(dc, tb), opn = SelectObject(dc, bp);
            RoundRect(dc, track.left, track.top, track.right, track.bottom, barh, barh);
            SelectObject(dc, ot);
            SelectObject(dc, opn);
            DeleteObject(tb);
            DeleteObject(bp);
            const float lv = g_state == State::Recording ? std::clamp(g_level, 0.0f, 1.0f) : 0.0f;
            if (lv > 0.02f) {
                const int fw = std::max(barh, int(barw * lv));
                HBRUSH fb = CreateSolidBrush(st.accent);
                HPEN fp = CreatePen(PS_SOLID, 1, st.accent);
                HGDIOBJ o2 = SelectObject(dc, fb), o3 = SelectObject(dc, fp);
                RoundRect(dc, bx0, by0, bx0 + fw, by0 + barh, barh, barh);
                SelectObject(dc, o2);
                SelectObject(dc, o3);
                DeleteObject(fb);
                DeleteObject(fp);
            }
            SelectObject(dc, of);
            DeleteObject(f);
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProcW(h, m, w, l);
}
void show_tip(const std::wstring& text) {
    if (!g_inline) return;
    if (!g_tip) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = tip_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"shunti_voice_tip";
        RegisterClassW(&wc);
        g_tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, wc.lpszClassName, L"", WS_POPUP,
                                0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
        if (!g_tip) return;
    }
    g_tip_text = text;
    int dpi = int(GetDpiForWindow(g_wnd));
    if (dpi <= 0) dpi = int(GetDpiForSystem());
    if (dpi <= 0) dpi = 96;
    int w = 0, h = 0;
    tip_metrics(dpi, text, w, h);
    POINT p{};
    const bool has_anchor = g_anchor.right > g_anchor.left || g_anchor.bottom > g_anchor.top;
    if (has_anchor) p = {g_anchor.left, g_anchor.bottom + MulDiv(4, dpi, 96)};
    else { GetCursorPos(&p); p.x += MulDiv(12, dpi, 96); p.y += MulDiv(20, dpi, 96); }
    MONITORINFO mi{sizeof mi};
    const HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(mon, &mi)) {
        if (p.x + w > mi.rcWork.right) p.x = mi.rcWork.right - w;
        if (p.y + h > mi.rcWork.bottom && has_anchor) p.y = g_anchor.top - h - MulDiv(4, dpi, 96);
        if (p.x < mi.rcWork.left) p.x = mi.rcWork.left;
        if (p.y < mi.rcWork.top) p.y = mi.rcWork.top;
    }
    SetWindowPos(g_tip, HWND_TOPMOST, p.x, p.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_tip, nullptr, TRUE);
}
void hide_tip() {
    if (g_tip) ShowWindow(g_tip, SW_HIDE);
}

void toggle() {
    if (g_state == State::Ready) {
        g_auto = read_setting("voice_auto_commit", true);
        g_fancy = read_setting("cand_tree");
        g_dark = read_dark();
        g_pal = load_palette();
        g_learn_on = read_setting("voice_learn");
        if (g_use_heard) load_learn();   // 設定を変えた・リセットした分もここで効く
        apply_style();
        dark_caption();
        g_spectrum.reset();
        g_auto_send = false;
        g_spoke = false;
        g_floor_db = 0;
        g_voice_ms = 0;
        g_quiet_ms = 0;
        g_level = 0;
        g_inline_waiting = false;
        g_inline_pending = InlinePending();
        g_cands.clear();
        clear_tree();
        g_last_sent.clear();
        if (g_form) DestroyWindow(g_form);   // 書きかけの記録は捨てる (次の声で置き換わる)
        g_last.reset();
        if (!start_capture()) { set_status(State::Ready, T(241)); return; }
        SetTimer(g_wnd, TIMER_LIMIT, LIMIT_MS, nullptr);
        set_status(State::Recording, L"");
    } else if (g_state == State::Recording) {
        g_hold = false;
        KillTimer(g_wnd, TIMER_LIMIT);
        set_status(State::Busy, T(239));
        stop_capture();
    }
}

// 結果を捨てて待ちに戻る
void discard() {
    g_cands.clear();
    clear_tree();
    g_ipa.clear();
    set_status(State::Ready, T(238));
    hide_mini();
}
// ---- ショートカットからのとき: 結果を IME (shunti_ime.dll の受け取り窓) に渡し、確定・取り消しの知らせで学習する
bool inline_send_result() {
    const uint32_t req = g_next_req++;
    voice_inline::Result r;
    r.request_id = req;
    std::vector<std::vector<std::wstring>> sent;
    if (!g_segs.empty()) {
        for (auto& sg : g_segs) {
            std::vector<std::wstring> cl;
            if (!sg.text.empty()) cl.push_back(sg.text);
            auto it = g_tree.span.find({sg.s, sg.e});
            if (sg.s >= 0 && it != g_tree.span.end()) {
                const int n = std::min(int(it->second.size()), 9);
                for (int k = 0; k < n; k++) {
                    const std::wstring t = wstr(it->second[size_t(k)].text);
                    if (!t.empty() && std::find(cl.begin(), cl.end(), t) == cl.end()) cl.push_back(t);
                }
            }
            if (cl.empty()) continue;
            voice_inline::Segment os;
            for (auto& t : cl) os.cands.emplace_back(t.begin(), t.end());
            r.segments.push_back(std::move(os));
            sent.push_back(std::move(cl));
        }
    } else if (!g_cands.empty()) {
        std::vector<std::wstring> cl;
        for (auto& t : g_cands)
            if (!t.empty() && std::find(cl.begin(), cl.end(), t) == cl.end()) cl.push_back(t);
        if (!cl.empty()) {
            voice_inline::Segment os;
            for (auto& t : cl) os.cands.emplace_back(t.begin(), t.end());
            r.segments.push_back(std::move(os));
            sent.push_back(std::move(cl));
        }
    }
    if (r.segments.empty()) return false;
    g_inline_pending.req = req;
    g_inline_pending.cands = sent;
    const std::vector<uint8_t> buf = voice_inline::encode_result(r);
    COPYDATASTRUCT cds{};
    cds.dwData = voice_inline::kCopyDataResult;
    cds.cbData = DWORD(buf.size());
    cds.lpData = const_cast<uint8_t*>(buf.data());
    DWORD_PTR res = 0;
    if (!g_inbox || !IsWindow(g_inbox)) return false;
    const LRESULT ok = SendMessageTimeoutW(g_inbox, WM_COPYDATA, WPARAM(g_wnd), LPARAM(&cds), SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &res);
    return ok != 0 && res != 0;
}
void inline_sent_done_noinput(const std::wstring& t, int chosen) {
    g_last_chosen = chosen;
    g_last_sent = t;
    g_cands.clear();
    clear_tree();
    g_ipa.clear();
    g_inline_waiting = false;
    g_inline_pending = InlinePending();
    set_status(State::Ready, T(238));
    hide_mini();
}
void inline_handle_feedback(const voice_inline::Feedback& f) {
    if (!g_inline_waiting || f.request_id != g_inline_pending.req) return;
    if (f.kind == voice_inline::FeedbackKind::Cancel) {
        g_inline_waiting = false;
        g_inline_pending = InlinePending();
        discard();
        return;
    }
    for (size_t i = 0; i < g_segs.size() && i < f.chosen.size(); i++) {
        const size_t idx = f.chosen[i];
        if (i < g_inline_pending.cands.size() && idx < g_inline_pending.cands[i].size()) {
            const std::wstring& t = g_inline_pending.cands[i][idx];
            if (t != g_segs[i].text) {
                g_segs[i].text = t;
                g_segs[i].picked = true;
            }
        }
    }
    learn_from_segs();
    const std::wstring committed(f.text.begin(), f.text.end());
    inline_sent_done_noinput(committed, !g_cands.empty() && committed == g_cands[0] ? 0 : -2);
}
// 選んでいる文節の候補を k 番目に (k は負なら今の次・前: -1 = 次、-2 = 前)
void pick_seg_cand(int k) {
    if (g_sel < 0 || g_sel >= int(g_segs.size())) return;
    Seg& s = g_segs[size_t(g_sel)];
    auto it = g_tree.span.find({s.s, s.e});
    if (it == g_tree.span.end() || it->second.empty()) return;
    const int n = std::min(int(it->second.size()), 9);
    int cur = 0;
    for (int i = 0; i < n; i++) if (wstr(it->second[size_t(i)].text) == s.text) cur = i;
    if (k == -1) k = (cur + 1) % n;
    else if (k == -2) k = (cur + n - 1) % n;
    if (k < 0 || k >= n) return;
    s.text = wstr(it->second[size_t(k)].text);
    s.picked = true;
}
int n_alts() { return std::min(int(g_cands.size()), g_segs.empty() ? N_CAND : 4); }
void send_current() {
    if (g_cands.empty()) return;
    if (!g_segs.empty() && g_alt == 0) { learn_from_segs(); const std::wstring all = sentence(); sent_done(all, all == g_cands[0] ? 0 : -2); return; }
    const int i = std::clamp(g_alt, 0, int(g_cands.size()) - 1);
    if (g_segs.empty()) { send_text(g_cands[size_t(i)]); g_last_chosen = i; g_last_sent = g_cands[size_t(i)]; g_cands.clear(); clear_tree(); set_status(State::Ready, T(238)); hide_mini(); }
    else sent_done(g_cands[size_t(i)], i);
}
// 文節の編集 (F2 で直す・Insert で足す)。窓に一時だけフォーカスを取り、編集の欄で打つ。Enter で決め、Esc でやめる
void end_edit(bool apply, bool refocus) {
    if (!g_editing) return;
    g_editing = false;
    wchar_t buf[512] = {};
    if (g_edit) GetWindowTextW(g_edit, buf, 512);
    const std::wstring t = buf;
    if (g_edit_seg >= 0 && g_edit_seg < int(g_segs.size())) {
        if (apply && !t.empty()) { g_segs[size_t(g_edit_seg)].text = t; g_segs[size_t(g_edit_seg)].edited = true; }
        else if (!apply && !g_edit_new) g_segs[size_t(g_edit_seg)].text = g_edit_orig;
        else if ((apply && t.empty()) || g_edit_new) {   // 空にした・足すのをやめた: その文節を消す
            g_segs.erase(g_segs.begin() + g_edit_seg);
            g_sel = g_segs.empty() ? -1 : std::min(g_edit_seg, int(g_segs.size()) - 1);
        }
    }
    g_alt = 0;
    HWND e = g_edit;
    g_edit = nullptr;
    if (e) DestroyWindow(e);
    SetWindowLongPtrW(g_wnd, GWL_EXSTYLE, GetWindowLongPtrW(g_wnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
    if (refocus && g_target) SetForegroundWindow(g_target);
    update_keys();
    InvalidateRect(g_wnd, nullptr, FALSE);
}
LRESULT CALLBACK edit_sub(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { end_edit(true, true); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { end_edit(false, true); return 0; }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27)) return 0;
    if (msg == WM_KILLFOCUS) { LRESULT r = DefSubclassProc(h, msg, wp, lp); PostMessageW(g_wnd, WM_APP + 6, 0, 0); return r; }
    return DefSubclassProc(h, msg, wp, lp);
}
void begin_edit(int seg, bool is_new, UINT first_vk = 0) {
    if (seg >= 0 && seg < int(g_segs.size())) g_edit_orig = g_segs[size_t(seg)].text;
    if (seg < 0 || seg >= int(g_segs.size()) || seg >= int(g_hit_seg.size())) return;
    g_target = GetForegroundWindow();
    g_editing = true;
    g_edit_seg = seg;
    g_edit_new = is_new;
    g_sel = seg;
    update_keys();
    InvalidateRect(g_wnd, nullptr, FALSE);
    UpdateWindow(g_wnd);   // 打つ余白を足した札の位置で
    SetWindowLongPtrW(g_wnd, GWL_EXSTYLE, GetWindowLongPtrW(g_wnd, GWL_EXSTYLE) & ~WS_EX_NOACTIVATE);
    RECT r = g_hit_seg[size_t(seg)];
    RECT rc;
    GetClientRect(g_wnd, &rc);
    r.right = std::min(int(rc.right) - px(8), int(r.right));   // 札の幅のまま (打つと札ごと伸びて、右の文節は後ろへずれる)
    g_edit = CreateWindowExW(0, L"EDIT", g_segs[size_t(seg)].text.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                             r.left, r.top, r.right - r.left, r.bottom - r.top, g_wnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g_edit, WM_SETFONT, WPARAM(g_font), TRUE);
    SetWindowSubclass(g_edit, edit_sub, 1, 0);
    SetForegroundWindow(g_wnd);
    SetFocus(g_edit);
    SendMessageW(g_edit, EM_SETSEL, 0, -1);
    if (HIMC imc = ImmGetContext(g_edit)) { ImmSetOpenStatus(imc, TRUE); ImmReleaseContext(g_edit, imc); }   // 日本語入力をオンで
    if (first_vk) {   // 押したキーで打ち直し: 欄を空にして、そのキーを日本語入力ごと打ち直す (ローマ字ならかなになる)
        SetWindowTextW(g_edit, L"");
        INPUT in[2] = {};
        in[0].type = in[1].type = INPUT_KEYBOARD;
        in[0].ki.wVk = in[1].ki.wVk = WORD(first_vk);
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }
}
// 文の候補 (ツリーの無い結果) を 1 つの文節にして、キーボードで直せるようにする
void ensure_segs() {
    if (!g_segs.empty() || g_cands.empty()) return;
    g_segs.push_back({-1, -1, g_cands[size_t(std::clamp(g_alt, 0, int(g_cands.size()) - 1))], L"", false, true});
    g_alt = 0;
    g_sel = 0;
}

void on_hotkey(int id) {
    if (g_state == State::Recording) {
        if (id == HK_ENTER || id == HK_SPACE) toggle();
        else if (id == HK_ESC || id == HK_BACK) {   // 取り消し: 「変換中…」を出さずにすぐ閉じる (録音の残りは recognize_async で捨てる)
            g_discard = true;
            KillTimer(g_wnd, TIMER_LIMIT);
            stop_capture();
            g_cands.clear();
            clear_tree();
            set_status(State::Ready, T(238));
            hide_mini();
        }
        return;
    }
    if (g_state == State::Busy) { if (id == HK_ESC || id == HK_BACK) g_discard = true; return; }
    if (g_state == State::Ready && g_cands.empty()) {   // ミニの窓で、聞き取れなかった後など
        if (id == HK_ESC || id == HK_BACK) hide_mini();
        else if (id == HK_ENTER || id == HK_SPACE) toggle();
        return;
    }
    if (g_state != State::Ready) return;
    const bool tree = !g_segs.empty();
    const int ns = int(g_segs.size());
    switch (id) {
        case HK_ENTER: send_current(); return;
        case HK_BACK: discard(); return;   // 変換の結果を出している間の Backspace: 取り消す
        case HK_DEL:   // 選んでいる文節を消す
            if (tree && g_sel >= 0 && g_sel < ns) {
                g_segs.erase(g_segs.begin() + g_sel);
                g_sel = g_segs.empty() ? -1 : std::min(g_sel, int(g_segs.size()) - 1);
                g_alt = 0;
                if (g_segs.empty()) { discard(); return; }
            }
            break;
        case HK_F2:    // 選んでいる文節 (無ければ先頭) を直す
            ensure_segs();
            if (g_sel < 0) g_sel = 0;
            InvalidateRect(g_wnd, nullptr, FALSE);
            UpdateWindow(g_wnd);   // 札の位置 (g_hit_seg) を描き直してから
            begin_edit(g_sel, false);
            return;
        case HK_INS: { // 選んでいる文節の後ろ (無ければ最後) に足す
            ensure_segs();
            const int at = g_sel >= 0 ? g_sel + 1 : int(g_segs.size());
            g_segs.insert(g_segs.begin() + at, Seg{-1, -1, L"\u3000"});
            g_sel = at;
            InvalidateRect(g_wnd, nullptr, FALSE);
            UpdateWindow(g_wnd);
            g_segs[size_t(at)].text.clear();
            begin_edit(at, true);
            return;
        }
        case HK_ESC: if (tree && g_sel >= 0) g_sel = -1; else discard(); break;
        case HK_LEFT: if (tree) { g_sel = g_sel <= 0 ? ns - 1 : g_sel - 1; g_alt = 0; } break;
        case HK_RIGHT: case HK_TAB: if (tree) { g_sel = g_sel < 0 || g_sel >= ns - 1 ? 0 : g_sel + 1; g_alt = 0; } break;
        case HK_SLEFT: if (tree) { if (g_sel < 0) g_sel = 0; move_end(-1); g_alt = 0; } break;
        case HK_SRIGHT: if (tree) { if (g_sel < 0) g_sel = 0; move_end(+1); g_alt = 0; } break;
        case HK_DOWN: case HK_SPACE:
            if (tree && g_sel >= 0) pick_seg_cand(-1);
            else g_alt = (g_alt + 1) % std::max(1, n_alts());
            break;
        case HK_UP:
            if (tree && g_sel >= 0) pick_seg_cand(-2);
            else g_alt = (g_alt + n_alts() - 1) % std::max(1, n_alts());
            break;
        default:
            if (id > HK_TYPE) {   // 英字・数字: 選んでいる文節を打ち直す (選んでいなければ最後に足す)
                ensure_segs();
                const bool add = g_sel < 0;
                if (add) { g_segs.push_back(Seg{-1, -1, L"　"}); g_sel = int(g_segs.size()) - 1; }
                InvalidateRect(g_wnd, nullptr, FALSE);
                UpdateWindow(g_wnd);
                if (add) g_segs[size_t(g_sel)].text.clear();
                begin_edit(g_sel, add, UINT(id - HK_TYPE));
                return;
            }
            break;
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void draw_box(HDC dc, const RECT& r, const wchar_t* text, HFONT f, COLORREF bg, COLORREF fg, UINT align) {
    HBRUSH b = CreateSolidBrush(bg);
    FillRect(dc, &r, b);
    DeleteObject(b);
    FrameRect(dc, &r, SB(TC(RGB(200, 200, 200))));
    SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);
    RECT t = r;
    t.left += px(10);
    t.right -= px(10);
    DrawTextW(dc, text, -1, &t, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void paint(HDC dc0) {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    HDC dc = CreateCompatibleDC(dc0);
    HBITMAP bmp = CreateCompatibleBitmap(dc0, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bmp);
    {
        HBRUSH bg = CreateSolidBrush(clear_bg() ? KEY : TC(RGB(255, 255, 255)));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
    }
    // 地の上の字: 背景を抜いているときは、字の大きさの白い札を敷いてから書く
    auto label = [&](RECT r, const wchar_t* t, COLORREF fg) {
        if (clear_bg()) {
            RECT z = r;
            DrawTextW(dc, t, -1, &z, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
            const int w = std::min(int(z.right - z.left), int(r.right - r.left));
            RECT b{r.left - px(6), r.top, r.left + w + px(6), r.bottom};
            HBRUSH wb = CreateSolidBrush(TC(RGB(255, 255, 255)));
            HPEN pn = CreatePen(PS_SOLID, 1, TC(RGB(215, 220, 228)));
            HGDIOBJ ob = SelectObject(dc, wb), op = SelectObject(dc, pn);
            RoundRect(dc, b.left, b.top, b.right, b.bottom, px(10), px(10));
            SelectObject(dc, ob); SelectObject(dc, op);
            DeleteObject(wb); DeleteObject(pn);
        }
        SetTextColor(dc, fg);
        DrawTextW(dc, t, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    };
    const Layout l = layout();
    const bool rec = g_state == State::Recording, can = g_state == State::Ready || rec;
    if (g_mini) {   // 録音中は赤い点と声の大きさの棒、ほかは灰色の点
        const int cy = (l.status.top + l.status.bottom) / 2, r0 = px(5);
        HBRUSH b = CreateSolidBrush(rec ? TC(RGB(229, 57, 53)) : TC(RGB(180, 180, 180)));
        HGDIOBJ ob = SelectObject(dc, b);
        HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, px(8), cy - r0, px(8) + 2 * r0, cy + r0);
        SelectObject(dc, op); SelectObject(dc, ob);
        DeleteObject(b);
        if (rec) draw_spectrum(dc, RECT{px(24), l.status.top, px(24) + px(220), l.status.bottom});   // 赤い点のすぐ右から
    } else
        draw_box(dc, l.button, rec ? T(236) : T(235), g_big, rec ? TC(RGB(253, 232, 228)) : can ? TC(RGB(232, 240, 254)) : TC(RGB(242, 242, 242)),
                 can ? TC(RGB(20, 20, 20)) : TC(RGB(160, 160, 160)), DT_CENTER);
    SelectObject(dc, g_small);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, TC(RGB(110, 110, 110)));
    RECT s = l.status;
    if (g_mini && rec) s.left = px(24) + px(230);
    g_hit_close = RECT{};
    if (g_mini && !g_inline) {   // 閉じるボタン (右上の ×。線で描く) 12/25「閉じ方が分からない」
        RECT cl;
        GetClientRect(g_wnd, &cl);
        int right = cl.right - px(6);
        if (clear_bg() && !g_status.empty()) {   // ツリー状 (背景を抜く): 案内の札のすぐ右に並べる
            RECT z = s;
            DrawTextW(dc, g_status.c_str(), -1, &z, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
            right = std::min(right, int(z.right) + px(12) + px(22));
        }
        const int sz = px(22), cx = right - sz / 2, cy = (l.status.top + l.status.bottom) / 2;
        g_hit_close = RECT{cx - sz / 2, cy - sz / 2, cx + sz / 2, cy + sz / 2};
        if (clear_bg()) {   // 背景を抜いているとき (ツリー状) は、字と同じ白い札を敷く (× だけが宙に浮いて見えた)
            HBRUSH wb = CreateSolidBrush(TC(RGB(255, 255, 255)));
            HPEN bp = CreatePen(PS_SOLID, 1, TC(RGB(215, 220, 228)));
            HGDIOBJ ob = SelectObject(dc, wb), opb = SelectObject(dc, bp);
            RoundRect(dc, g_hit_close.left, g_hit_close.top, g_hit_close.right, g_hit_close.bottom, px(10), px(10));
            SelectObject(dc, ob); SelectObject(dc, opb);
            DeleteObject(wb); DeleteObject(bp);
        }
        HPEN pn = CreatePen(PS_SOLID, std::max(1, px(1)), TC(RGB(110, 110, 110)));
        HGDIOBJ op = SelectObject(dc, pn);
        const int d = px(5);
        MoveToEx(dc, cx - d, cy - d, nullptr); LineTo(dc, cx + d + 1, cy + d + 1);
        MoveToEx(dc, cx + d, cy - d, nullptr); LineTo(dc, cx - d - 1, cy + d + 1);
        SelectObject(dc, op);
        DeleteObject(pn);
        s.right = std::min(s.right, g_hit_close.left - px(4));
    }
    if (!g_mini && rec) draw_spectrum(dc, l.status);   // 普通の窓: 状態の行にスペクトラム
    if (!g_status.empty()) label(s, g_status.c_str(), TC(RGB(110, 110, 110)));
    g_hit_seg.clear(); g_hit_cand.clear(); g_hit_alt.clear();
    g_hit_sent = g_hit_short = g_hit_long = RECT{};
    if (!g_segs.empty()) {
        // 文節ツリー: 文 (押すと送る) → 文節の並び → 選んだ文節の候補と区切りのボタン → ほかの文
        const int m = px(8), W = rc.right - m;
        int y = l.status.bottom + px(4);
        if (!g_mini) {   // ミニの窓では文の箱を出さない (文節の札がそのまま文)
            g_hit_sent = {m, y, W, y + px(40)};
            draw_box(dc, g_hit_sent, sentence().c_str(), g_big, g_alt == 0 ? TC(RGB(232, 240, 254)) : TC(RGB(248, 248, 248)), TC(RGB(20, 20, 20)), DT_LEFT);
            y = g_hit_sent.bottom + px(2);
        }
        if (!g_ipa.empty()) {   // 聞き取った音 (国際音声記号)
            SelectObject(dc, g_small);
            SetTextColor(dc, TC(RGB(110, 110, 110)));
            const std::wstring t = L"[" + g_ipa + L"]";
            RECT ir{m + (clear_bg() ? px(6) : 0), y, W, y + px(20)};
            label(ir, t.c_str(), TC(RGB(190, 192, 198)));   // ほんのり
        }
        y += px(26);
        // 12/09 候補の木の形: 文節の札を線でつなぎ、選んだ札の下にその区間の候補を番号つきで縦に並べて、線で札につなぐ
        const COLORREF LINE = TC(RGB(170, 180, 196)), ACC = TC(RGB(66, 133, 244));
        HPEN pen = CreatePen(PS_SOLID, std::max(1, px(2)), LINE), pacc = CreatePen(PS_SOLID, std::max(1, px(2)), ACC);
        HGDIOBJ open = SelectObject(dc, pen);
        auto pill = [&](const RECT& r, const wchar_t* t, HFONT f, COLORREF bg, COLORREF border, COLORREF fg) {
            if (!g_fancy) {   // 最低限: 地の色と下線だけ
                HBRUSH fb = CreateSolidBrush(bg);
                FillRect(dc, &r, fb);
                DeleteObject(fb);
                if (*t) {
                    HBRUSH ub = CreateSolidBrush(border);
                    RECT u{r.left + px(2), r.bottom - px(2), r.right - px(2), r.bottom};
                    FillRect(dc, &u, ub);
                    DeleteObject(ub);
                }
                SelectObject(dc, f);
                SetTextColor(dc, fg);
                RECT tr = r;
                DrawTextW(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                return;
            }
            HBRUSH b = CreateSolidBrush(bg);
            HPEN bp = CreatePen(PS_SOLID, std::max(1, px(1)), border);
            HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, bp);
            RoundRect(dc, r.left, r.top, r.right, r.bottom, px(14), px(14));
            SelectObject(dc, ob); SelectObject(dc, op);
            DeleteObject(b); DeleteObject(bp);
            SelectObject(dc, f);
            SetTextColor(dc, fg);
            RECT tr = r;
            DrawTextW(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        };
        SelectObject(dc, g_font);
        const int sh = px(28), gap = g_fancy ? px(14) : px(3);
        int x = m + px(10);
        int cy = y + sh / 2;
        // 頭の点
        if (g_fancy) {
            HBRUSH b = CreateSolidBrush(LINE);
            HGDIOBJ ob = SelectObject(dc, b);
            Ellipse(dc, m, cy - px(4), m + px(8), cy + px(4));
            SelectObject(dc, ob);
            DeleteObject(b);
        }
        int lx = m + px(8);
        RECT selr{};
        for (size_t i = 0; i < g_segs.size(); i++) {
            SIZE sz{};
            SelectObject(dc, g_font);
            GetTextExtentPoint32W(dc, g_segs[i].text.c_str(), int(g_segs[i].text.size()), &sz);
            const int extra = g_editing && int(i) == g_edit_seg ? px(40) : 0;   // 直している文節は打つ余白を足す
            const int w = std::min(std::max(int(sz.cx) + px(22) + extra, px(34)), W - m);
            if (x + w > W && x > m + px(10)) {   // 改行。ツリー状なら線も行の間を通して次の行の頭へつなぐ
                const int ny = y + sh + px(14);
                if (g_fancy) {
                    const int mid = y + sh + px(7), tx = std::min(int(lx) + px(6), int(W));
                    MoveToEx(dc, lx, cy, nullptr);
                    LineTo(dc, tx, cy);
                    LineTo(dc, tx, mid);
                    LineTo(dc, m + px(4), mid);
                    LineTo(dc, m + px(4), ny + sh / 2);
                }
                x = m + px(10); y = ny; cy = y + sh / 2; lx = m + px(4);
            }
            if (g_fancy) {
                MoveToEx(dc, lx, cy, nullptr);
                LineTo(dc, x, cy);
            }
            RECT r{x, y, x + w, y + sh};
            const bool sel = int(i) == g_sel;
            if (g_fancy) pill(r, g_segs[i].text.c_str(), g_font, sel ? TC(RGB(255, 236, 200)) : TC(RGB(255, 255, 255)), sel ? TC(RGB(230, 150, 40)) : LINE, TC(RGB(20, 20, 20)));
            else pill(r, g_segs[i].text.c_str(), g_font, sel ? TC(RGB(204, 228, 255)) : TC(RGB(255, 255, 255)), sel ? TC(RGB(40, 40, 40)) : TC(RGB(150, 150, 150)), TC(RGB(20, 20, 20)));
            g_hit_seg.push_back(r);
            if (sel) selr = r;
            lx = r.right;
            x = r.right + gap;
        }
        y += sh + px(10);
        if (g_sel >= 0 && g_sel < int(g_segs.size())) {
            const Seg& s = g_segs[size_t(g_sel)];
            auto it = g_tree.span.find({s.s, s.e});
            const int nc = s.s < 0 || it == g_tree.span.end() ? 0 : std::min(int(it->second.size()), 9);   // 自分で足した文節には候補が無い
            // 候補の列の幅 (いちばん長い候補 + 番号)
            SelectObject(dc, g_font);
            int cw = px(90);
            for (int k = 0; k < nc; k++) {
                const std::wstring t = wstr(it->second[size_t(k)].text);
                SIZE sz{};
                GetTextExtentPoint32W(dc, t.c_str(), int(t.size()), &sz);
                cw = std::max(cw, int(sz.cx) + px(44));
            }
            const int bw = px(70);
            cw = std::min(cw, W - m - 2 * bw - px(24));
            int x0 = std::max(m + px(12), std::min(int(selr.left), W - 2 * bw - px(16) - cw));
            const int chh = px(24);
            const int vx = x0 - px(8);
            // 札から縦の線を降ろし、各候補へ横に
            SelectObject(dc, pen);
            if (nc > 0 && g_fancy) {
                MoveToEx(dc, (selr.left + selr.right) / 2, selr.bottom, nullptr);
                LineTo(dc, (selr.left + selr.right) / 2, y - px(4));
                LineTo(dc, vx, y - px(4));
            }
            int yy = y;
            for (int k = 0; k < nc; k++) {
                const std::wstring t = wstr(it->second[size_t(k)].text);
                const bool cur = t == s.text;
                const int ccy = yy + chh / 2;
                if (g_fancy) {
                    SelectObject(dc, cur ? pacc : pen);
                    MoveToEx(dc, vx, yy - px(4) - (k ? px(3) : 0), nullptr);
                    LineTo(dc, vx, ccy);
                    LineTo(dc, x0, ccy);
                }
                RECT r{x0, yy, x0 + cw, yy + chh};
                pill(r, L"", g_font, cur ? (g_fancy ? TC(RGB(232, 240, 254)) : TC(RGB(204, 228, 255))) : (g_fancy ? TC(RGB(252, 252, 252)) : TC(RGB(255, 255, 255))),
                     cur ? ACC : TC(RGB(225, 228, 234)), TC(RGB(20, 20, 20)));
                RECT nr{r.left + px(8), r.top, r.left + px(24), r.bottom};
                SelectObject(dc, g_small);
                SetTextColor(dc, TC(RGB(130, 130, 130)));
                const wchar_t num[2] = {wchar_t(L'1' + k), 0};
                DrawTextW(dc, num, -1, &nr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                RECT tr{r.left + px(26), r.top, r.right - px(6), r.bottom};
                SelectObject(dc, g_font);
                SetTextColor(dc, TC(RGB(20, 20, 20)));
                DrawTextW(dc, t.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                g_hit_cand.push_back(r);
                yy += chh + px(3);
            }
            if (!g_fancy && nc > 0) {   // 最低限: 候補の列を 1 つの枠で囲む (IME の普通の候補の窓のように)
                RECT fr{x0 - px(2), y - px(2), x0 + cw + px(2), yy - px(1)};
                FrameRect(dc, &fr, SB(TC(RGB(150, 150, 150))));
            }
            // 区切りのボタン (右上)。ミニの窓では出さない (Shift+←→ で動かす)
            if (!g_mini) {
                g_hit_short = {W - 2 * bw - px(4), y, W - bw - px(4), y + px(26)};
                g_hit_long = {W - bw, y, W, y + px(26)};
                draw_box(dc, g_hit_short, T(286), g_small, TC(RGB(242, 242, 242)), TC(RGB(40, 40, 40)), DT_CENTER);
                draw_box(dc, g_hit_long, T(287), g_small, TC(RGB(242, 242, 242)), TC(RGB(40, 40, 40)), DT_CENTER);
                RECT kr{W - 2 * bw - px(4), y + px(30), W, y + px(48)};
                SelectObject(dc, g_small);
                SetTextColor(dc, TC(RGB(140, 140, 140)));
                DrawTextW(dc, L"Shift+←→", -1, &kr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
y = (g_mini ? yy : std::max(yy, y + px(52))) + px(6);
        }
        SelectObject(dc, open);
        DeleteObject(pen);
        DeleteObject(pacc);
        // ほかの文 (文全体の候補の 2 位から)
        if (g_cands.size() > 1 && y + px(48) < rc.bottom) {
            SelectObject(dc, g_small);
            SetTextColor(dc, TC(RGB(110, 110, 110)));
            RECT h{m + (clear_bg() ? px(6) : 0), y, W, y + px(18)};
            label(h, T(290), TC(RGB(110, 110, 110)));
            y = h.bottom + px(2);
            for (size_t i = 1; i < g_cands.size() && i <= 3; i++) {
                RECT r{m, y, W, y + px(26)};
                if (r.bottom > rc.bottom - px(4)) break;
                draw_box(dc, r, g_cands[i].c_str(), g_small, int(i) == g_alt ? TC(RGB(232, 240, 254)) : TC(RGB(250, 250, 250)), TC(RGB(40, 40, 40)), DT_LEFT);
                g_hit_alt.push_back(r);
                y = r.bottom + px(3);
            }
        }
        if (g_mini && !g_fancy) {   // キーボードの操作の案内 (ツリー状の人には出さない)
            SelectObject(dc, g_small);
            SetTextColor(dc, TC(RGB(150, 150, 150)));
            RECT hr{m + (clear_bg() ? px(6) : 0), y + px(2), W, y + px(20)};
            label(hr, T(302), TC(RGB(150, 150, 150)));
            y = hr.bottom;
        }
        g_need_h = y + px(8);
    } else {
        g_need_h = l.status.bottom + px(6);
        if (!g_cands.empty()) g_need_h = l.cands[std::min(N_CAND, int(g_cands.size())) - 1].bottom + px(8);
        for (int i = 0; i < N_CAND && i < int(g_cands.size()); i++)
            draw_box(dc, l.cands[i], g_cands[size_t(i)].c_str(), i == 0 ? g_big : g_font, i == g_alt ? TC(RGB(232, 240, 254)) : TC(RGB(248, 248, 248)),
                     TC(RGB(20, 20, 20)), DT_LEFT);
    }
    if (VOICE_LOG && g_last && g_state == State::Ready && !g_form)
        draw_box(dc, l.keep, T(244), g_small, TC(RGB(255, 247, 230)), TC(RGB(90, 60, 10)), DT_CENTER);
    BitBlt(dc0, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    if (g_mini && g_need_h > 0 && std::abs(g_need_h - int(rc.bottom)) > px(2)) PostMessageW(g_wnd, WM_FIT, 0, 0);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void make_fonts() {
    for (HFONT* f : {&g_font, &g_big, &g_small}) if (*f) DeleteObject(*f);
    g_font = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Yu Gothic UI");
    g_big = CreateFontW(-px(18), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Yu Gothic UI");
    g_small = CreateFontW(-px(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Yu Gothic UI");
}

// ---- デバッグ版の記録 (今回の声 + 結果 + 正しい文 + フィードバック)
std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string o(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), o.data(), n, nullptr, nullptr);
    return o;
}
std::string utf8(const std::u16string& s) { return utf8(std::wstring(s.begin(), s.end())); }
std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o + "\"";
}
std::wstring edit_text(HWND e) {
    std::wstring t(size_t(GetWindowTextLengthW(e)) + 1, L'\0');
    t.resize(size_t(GetWindowTextW(e, t.data(), int(t.size()))));
    return t;
}
std::filesystem::path log_dir() {
    wchar_t* p = nullptr;
    std::filesystem::path d;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) d = std::filesystem::path(p) / L"shunti IME" / L"voice_log";
    CoTaskMemFree(p);
    return d;
}
bool write_wav(const std::filesystem::path& p, const std::vector<float>& pcm) {
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    const uint32_t data = uint32_t(pcm.size() * 2), riff = 36 + data, fmt = 16, rate = RATE, bps = RATE * 2;
    const uint16_t pcmfmt = 1, ch = 1, align = 2, bits = 16;
    f.write("RIFF", 4); f.write((const char*)&riff, 4); f.write("WAVEfmt ", 8); f.write((const char*)&fmt, 4);
    f.write((const char*)&pcmfmt, 2); f.write((const char*)&ch, 2); f.write((const char*)&rate, 4); f.write((const char*)&bps, 4);
    f.write((const char*)&align, 2); f.write((const char*)&bits, 2); f.write("data", 4); f.write((const char*)&data, 4);
    for (float v : pcm) { const int16_t s = int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); f.write((const char*)&s, 2); }
    return bool(f);
}
// 1 件 = wav 1 つ + voice_log.jsonl の 1 行。中身: 時刻・wav の名前・長さ・土台の読み・かなの 1 位・語の網の上位の読み・変換の候補・
// 押した候補・正しい文・フィードバック・時間・部品の大きさ (どの版の音響モデルと変換モデルで出した結果か)
bool save_record(const std::wstring& answer, const std::wstring& feedback) {
    if (!g_last) return false;
    const auto d = log_dir();
    if (d.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    const std::wstring wav = g_last_time + L".wav";
    if (!write_wav(d / wav, g_last->pcm)) return false;
    const voice::Result& r = g_last->r;
    std::string j = "{\"t\":" + jstr(utf8(g_last_time)) + ",\"wav\":" + jstr(utf8(wav));
    char num[96];
    snprintf(num, sizeof(num), ",\"sec\":%.2f", double(g_last->pcm.size()) / RATE);
    j += num;
    j += ",\"base\":" + jstr(utf8(r.base)) + ",\"greedy\":" + jstr(utf8(r.greedy)) + ",\"alts\":[";
    for (size_t i = 0; i < r.alts.size(); i++) {
        snprintf(num, sizeof(num), ",\"ac\":%.3f,\"score\":%.3f,\"cost\":%d}", r.alts[i].ac, r.alts[i].score, int(r.alts[i].cost));
        j += (i ? ",{\"read\":" : "{\"read\":") + jstr(utf8(r.alts[i].read)) + num;
    }
    j += "],\"cands\":[";
    for (size_t i = 0; i < r.cands.size(); i++) j += (i ? "," : "") + jstr(utf8(r.cands[i]));
    snprintf(num, sizeof(num), "],\"chosen\":%d", g_last_chosen);
    j += num;
    j += ",\"answer\":" + jstr(utf8(answer)) + ",\"feedback\":" + jstr(utf8(feedback));
    snprintf(num, sizeof(num), ",\"ac_ms\":%.0f,\"conv_ms\":%.0f,\"lex\":%zu,\"model\":%zu", r.ac_ms, r.conv_ms, g_lex.size(), g_model.size());
    j += num;
    std::error_code e2;
    const auto e1sz = std::filesystem::file_size(exe_dir() / L"voice_e1.bin", e2), trsz = std::filesystem::file_size(exe_dir() / L"voice_trie.bin", e2);
    snprintf(num, sizeof(num), ",\"e1\":%llu,\"trie\":%llu}\n", (unsigned long long)e1sz, (unsigned long long)trsz);
    j += num;
    std::ofstream f(d / L"voice_log.jsonl", std::ios::binary | std::ios::app);
    if (!f) return false;
    f << j;
    return bool(f);
}

enum { ID_ANS = 10, ID_FB = 11, ID_SAVE = 12, ID_CANCEL = 13 };

LRESULT CALLBACK form_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND:
            if (LOWORD(wp) == ID_SAVE) {
                const bool ok = save_record(edit_text(g_ans), edit_text(g_fb));
                if (ok) {
                    g_saved++;
                    g_last.reset();
                    wchar_t t[200];
                    swprintf_s(t, T(250), (g_last_time + L".wav").c_str());
                    g_status = t;
                } else {
                    g_status = T(251);
                }
                DestroyWindow(h);
                return 0;
            }
            // Esc (IDCANCEL) はやめる。Enter (IDOK) は何もしない (変換の確定の Enter で誤って保存しないよう、保存はボタンだけ)
            if (LOWORD(wp) == ID_CANCEL || LOWORD(wp) == IDCANCEL) { DestroyWindow(h); return 0; }
            return 0;
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY:
            g_form = g_ans = g_fb = nullptr;
            InvalidateRect(g_wnd, nullptr, FALSE);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// 記録の窓。こちらは字を打つので普通の窓 (フォーカスを取る)。正しい文の欄には押した候補 (無ければ 1 位) を先に入れておく
void open_form() {
    static bool reg = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = form_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"shunti_voice_form";
        RegisterClassW(&wc);
        reg = true;
    }
    RECT me;
    GetWindowRect(g_wnd, &me);
    const int W = px(460), H = px(300);
    RECT r{0, 0, W, H};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOPMOST, g_dpi);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    g_form = CreateWindowExW(WS_EX_TOPMOST, L"shunti_voice_form", T(245), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             me.left, std::max(0, int(me.top) - wh - px(8)), ww, wh, nullptr, nullptr, inst, nullptr);
    if (!g_form) return;
    const int m = px(10), lw = W - m * 2;
    auto label = [&](const wchar_t* t, int y) {
        HWND s = CreateWindowExW(0, L"STATIC", t, WS_CHILD | WS_VISIBLE, m, y, lw, px(20), g_form, nullptr, inst, nullptr);
        SendMessageW(s, WM_SETFONT, WPARAM(g_small), TRUE);
    };
    label(T(246), m);
    g_ans = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, m, m + px(22), lw, px(30),
                            g_form, HMENU(INT_PTR(ID_ANS)), inst, nullptr);
    label(T(247), m + px(62));
    g_fb = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
                           m, m + px(84), lw, px(130), g_form, HMENU(INT_PTR(ID_FB)), inst, nullptr);
    const int by = H - m - px(32);
    HWND ok = CreateWindowExW(0, L"BUTTON", T(248), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, W - m - px(200), by, px(96), px(32),
                              g_form, HMENU(INT_PTR(ID_SAVE)), inst, nullptr);
    HWND no = CreateWindowExW(0, L"BUTTON", T(249), WS_CHILD | WS_VISIBLE | WS_TABSTOP, W - m - px(96), by, px(96), px(32),
                              g_form, HMENU(INT_PTR(ID_CANCEL)), inst, nullptr);
    for (HWND c : {g_ans, g_fb, ok, no}) SendMessageW(c, WM_SETFONT, WPARAM(g_font), TRUE);
    const voice::Result& rr = g_last->r;
    const int pick = g_last_chosen >= 0 ? g_last_chosen : 0;
    if (!g_last_sent.empty()) SetWindowTextW(g_ans, g_last_sent.c_str());   // 文節ツリーで直して送った文
    else if (pick < int(rr.cands.size())) SetWindowTextW(g_ans, std::wstring(rr.cands[size_t(pick)].begin(), rr.cands[size_t(pick)].end()).c_str());
    ShowWindow(g_form, SW_SHOW);
    SetForegroundWindow(g_form);
    SetFocus(g_ans);
    SendMessageW(g_ans, EM_SETSEL, 0, -1);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// ミニの窓を入力欄のカーソルのすぐ下に (下に入らなければ上に)。高さは中身 (g_need_h) に合わせる
void place_mini() {
    if (g_inline || !g_mini) return;
    const int w = px(440), hgt = std::max(px(34), g_need_h);
    HMONITOR mon = MonitorFromRect(&g_anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    const RECT wa = mi.rcWork;
    int x = std::clamp(int(g_anchor.left), int(wa.left), int(wa.right) - w - 2);
    int y = g_anchor.bottom + px(6);
    if (y + hgt + 2 > wa.bottom) y = std::max(int(wa.top), int(g_anchor.top) - hgt - 2 - px(6));
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w + 2, hgt + 2, SWP_NOACTIVATE);
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COPYDATA: {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (cds && cds->dwData == voice_inline::kCopyDataFeedback && cds->lpData && cds->cbData) {
                voice_inline::Feedback f;
                if (voice_inline::decode_feedback(static_cast<const uint8_t*>(cds->lpData), cds->cbData, f)) {
                    inline_handle_feedback(f);
                    return 1;
                }
            }
            return 0;
        }
        case WM_INLINE:
            g_inbox = reinterpret_cast<HWND>(uintptr_t(lp));
            g_inline = g_inbox != nullptr;
            g_inline_waiting = false;
            g_inline_pending = InlinePending();
            hide_tip();
            if (g_inline) ShowWindow(h, SW_HIDE);
            return 0;
        case WM_MOUSEACTIVATE: return g_editing ? MA_ACTIVATE : MA_NOACTIVATE;
        case WM_CTLCOLOREDIT:   // 直す欄もダークモードに
            SetTextColor(HDC(wp), TC(RGB(20, 20, 20)));
            SetBkColor(HDC(wp), TC(RGB(255, 255, 255)));
            return LRESULT(SB(TC(RGB(255, 255, 255))));
        case WM_COMMAND:   // 直している欄の字が変わった: 札に写して並べ直し、欄を札の位置へ
            if (g_editing && g_edit && HWND(lp) == g_edit && HIWORD(wp) == EN_CHANGE && g_edit_seg >= 0 && g_edit_seg < int(g_segs.size())) {
                wchar_t buf[512] = {};
                GetWindowTextW(g_edit, buf, 512);
                g_segs[size_t(g_edit_seg)].text = buf;
                InvalidateRect(h, nullptr, FALSE);
                UpdateWindow(h);
                if (g_edit_seg < int(g_hit_seg.size())) {
                    const RECT r = g_hit_seg[size_t(g_edit_seg)];
                    MoveWindow(g_edit, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
                }
            }
            return 0;
        case WM_APP + 6: if (g_editing && GetFocus() != g_edit) end_edit(true, false); return 0;   // 編集の欄からフォーカスが外れた
        case WM_FIT: place_mini(); return 0;   // 押してもフォーカスを取らない (送り先の入力欄のまま)
        case WM_LBUTTONDOWN: {
            const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            const Layout l = layout();
            if (in(l.button, x, y)) { toggle(); return 0; }
            if (in(g_hit_close, x, y)) {   // 閉じる: 録音中なら捨てる
                if (g_state == State::Recording) { g_discard = true; KillTimer(g_wnd, TIMER_LIMIT); stop_capture(); }
                g_cands.clear(); clear_tree();
                set_status(State::Ready, T(238));
                hide_mini();
                return 0;
            }
            // 候補がまだ無いときは、窓のどこを押しても録音の開始・終了 (12/25「押して話す」では押す所が分からなかった)
            if (g_cands.empty() && g_segs.empty() && !g_form && (g_state == State::Ready || g_state == State::Recording)) { toggle(); return 0; }
            if (VOICE_LOG && g_last && g_state == State::Ready && !g_form && in(l.keep, x, y)) { open_form(); return 0; }
            if (!g_segs.empty()) {   // 文節ツリー
                const std::wstring all = sentence();
                if (in(g_hit_sent, x, y)) { learn_from_segs(); sent_done(all, !g_cands.empty() && all == g_cands[0] ? 0 : -2); return 0; }
                for (size_t i = 0; i < g_hit_seg.size(); i++)
                    if (in(g_hit_seg[i], x, y)) { g_sel = g_sel == int(i) ? -1 : int(i); g_alt = 0; InvalidateRect(h, nullptr, FALSE); return 0; }
                if (g_sel >= 0 && g_sel < int(g_segs.size())) {
                    if (in(g_hit_short, x, y)) { move_end(-1); InvalidateRect(h, nullptr, FALSE); return 0; }
                    if (in(g_hit_long, x, y)) { move_end(+1); InvalidateRect(h, nullptr, FALSE); return 0; }
                    const Seg& s = g_segs[size_t(g_sel)];
                    auto it = g_tree.span.find({s.s, s.e});
                    for (size_t k = 0; k < g_hit_cand.size(); k++)
                        if (in(g_hit_cand[k], x, y) && it != g_tree.span.end() && k < it->second.size()) {
                            g_segs[size_t(g_sel)].text = wstr(it->second[k].text);
                            g_segs[size_t(g_sel)].picked = true;
                            InvalidateRect(h, nullptr, FALSE);
                            return 0;
                        }
                }
                for (size_t i = 0; i < g_hit_alt.size(); i++)
                    if (in(g_hit_alt[i], x, y) && i + 1 < g_cands.size()) { sent_done(g_cands[i + 1], int(i + 1)); return 0; }
                return 0;
            }
            for (int i = 0; i < N_CAND && i < int(g_cands.size()); i++)
                if (in(l.cands[i], x, y)) {
                    send_text(g_cands[size_t(i)]);
                    g_last_chosen = i;
                    g_cands.clear();
                    set_status(State::Ready, T(238));
                    return 0;
                }
            return 0;
        }
        case MM_WIM_DATA: on_data(reinterpret_cast<WAVEHDR*>(lp)); return 0;
        case WM_TIMER:
            if (wp == TIMER_LIMIT) {
                KillTimer(h, TIMER_LIMIT);
                if (g_state == State::Recording) toggle();
            }
            return 0;
        case WM_PREPARING:
            set_status(State::Loading, T(291));
            return 0;
        case WM_TOGGLE:
            if (g_editing) return 0;
            if (g_inline) {
                if (lp) g_anchor = {GET_X_LPARAM(lp), short(LOWORD(wp)), GET_X_LPARAM(lp) + 1, GET_Y_LPARAM(lp)};
            } else if (g_mini && lp) {   // ショートカットキー: 入力欄の新しい位置へ
                g_anchor = {GET_X_LPARAM(lp), short(LOWORD(wp)), GET_X_LPARAM(lp) + 1, GET_Y_LPARAM(lp)};
                if (!IsWindowVisible(h)) { g_cands.clear(); clear_tree(); }
                place_mini();
                ShowWindow(h, SW_SHOWNOACTIVATE);
            }
            if (g_state == State::Ready || g_state == State::Recording) toggle();
            update_keys();
            return 0;
        case WM_HOLD_START:
            if (g_editing) return 0;
            if (g_inline) {
                if (wp || lp) g_anchor = {GET_X_LPARAM(lp), short(LOWORD(wp)), GET_X_LPARAM(lp) + 1, GET_Y_LPARAM(lp)};
            } else if (g_mini && (wp || lp)) {
                g_anchor = {GET_X_LPARAM(lp), short(LOWORD(wp)), GET_X_LPARAM(lp) + 1, GET_Y_LPARAM(lp)};
                if (!IsWindowVisible(h)) { g_cands.clear(); clear_tree(); }
                place_mini();
                ShowWindow(h, SW_SHOWNOACTIVATE);
            }
            if (g_state == State::Ready) {
                toggle();
                if (g_state == State::Recording) g_hold = true;
            } else if (g_state == State::Recording) {   // 切替の設定: もう一度長押しで止める
                toggle();
            } else if (g_state == State::Loading) {
                g_autostart = true;
                g_autostart_hold = true;
            }
            update_keys();
            return 0;
        case WM_HOLD_END:
            g_autostart = false;
            g_autostart_hold = false;
            if (g_state == State::Recording && g_hold) {
                g_hold = false;
                toggle();
            } else {
                g_hold = false;
            }
            return 0;
        case WM_HOTKEY: on_hotkey(int(wp)); return 0;
        case WM_LOADED:
            if (wp) {
                set_status(State::Ready, T(238));
                if (g_autostart) {
                    const bool hold = g_autostart_hold;
                    g_autostart = false;
                    g_autostart_hold = false;
                    toggle();
                    if (hold && g_state == State::Recording) g_hold = true;
                }
            } else set_status(State::Error, T(240));
            return 0;
        case WM_RESULT: {
            std::unique_ptr<Done> d(reinterpret_cast<Done*>(lp));
            if (g_discard) { g_discard = false; discard(); return 0; }   // 録音中・変換中に Esc で取り消した
            const voice::Result* r = &d->r;
            g_cands.clear();
            for (auto& c : r->cands) if (!c.empty()) g_cands.emplace_back(c.begin(), c.end());
            clear_tree();
            g_ipa.assign(r->ipa.begin(), r->ipa.end());
            if (g_use_heard && !g_cands.empty()) {
                g_tree = std::move(d->tree);
                if (!fill_from(0)) g_segs.clear();   // ツリーが文の最後まで届かなければ、文の候補だけを並べる
                apply_learned();
            }
            wchar_t t[160];
            if (g_cands.empty()) wcscpy_s(t, T(242));
            else if (!g_segs.empty()) swprintf_s(t, g_fancy ? T(304) : T(301), (r->ac_ms + r->conv_ms) / 1000.0);
            else if (r->conf >= 0) swprintf_s(t, T(283), (r->ac_ms + r->conv_ms) / 1000.0, 100.0 * r->conf);
            else swprintf_s(t, T(243), (r->ac_ms + r->conv_ms) / 1000.0, std::wstring(r->base.begin(), r->base.end()).c_str());
            set_status(State::Ready, t);
            g_auto_send = false;   // 12/09 終了の自動検知は止めて変換するまで (送るのは Enter で)
            if (VOICE_LOG) {
                wchar_t ts[32];
                const std::time_t now = std::time(nullptr);
                std::tm tm{};
                localtime_s(&tm, &now);
                wcsftime(ts, 32, L"%Y%m%d_%H%M%S", &tm);
                g_last_time = ts;
                g_last_chosen = -1;
                g_last = std::move(d);
            }
            if (g_inline) {
                if (g_cands.empty() && g_segs.empty()) { set_status(State::Ready, T(242)); hide_tip(); return 0; }
                if (inline_send_result()) {
                    g_inline_waiting = true;
                    set_status(State::Ready, T(238));   // 案内を消す (確定・取り消しの知らせは後で来る)
                } else {   // IME の窓に届かない (フォーカスが変わった・UIPI など): 今までどおり 1 位の文を送る
                    g_inline_waiting = false;
                    g_inline_pending = InlinePending();
                    if (!g_segs.empty()) {
                        learn_from_segs();
                        const std::wstring all = sentence();
                        sent_done(all, !g_cands.empty() && all == g_cands[0] ? 0 : -2);
                    } else {
                        sent_done(g_cands[0], 0);
                    }
                }
                return 0;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) DestroyWindow(h);
            return 0;
        case WM_DPICHANGED: {
            g_dpi = HIWORD(wp);
            make_fonts();
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_DESTROY:
            if (g_wi) { g_capturing = false; waveInReset(g_wi); for (int i = 0; i < NBUF; i++) waveInUnprepareHeader(g_wi, &g_hdr[i], sizeof(WAVEHDR)); waveInClose(g_wi); g_wi = nullptr; }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto parse_inline = [](const wchar_t* cmd) -> HWND {
        const wchar_t* in = wcsstr(cmd, L"--inline ");
        if (!in) return nullptr;
        unsigned long long v = 0;
        if (swscanf_s(in + 9, L"%llu", &v) != 1) return nullptr;
        return reinterpret_cast<HWND>(uintptr_t(v));
    };
    // 2 つ目は開かない: 開いている窓を前に出すだけ
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"shunti_voice_single");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (wcsstr(GetCommandLineW(), L"--preload")) return 0;   // ログイン直後は複数のアプリが同時に --preload で起こす: 隠れて待つ窓を出さない
        if (HWND w = FindWindowW(L"shunti_voice", nullptr)) {
            const wchar_t* cmd = GetCommandLineW();
            const bool hold_end = wcsstr(cmd, L"--hold-end") != nullptr;
            const HWND inbox = parse_inline(cmd);
            if (!hold_end) {
                DWORD_PTR res = 0;
                SendMessageTimeoutW(w, WM_INLINE, 0, LPARAM(inbox), SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &res);
            }
            if (!hold_end && !inbox && !wcsstr(cmd, L"--at ")) ShowWindow(w, SW_SHOWNOACTIVATE);
            long v[4] = {};
            const wchar_t* at = wcsstr(cmd, L"--at ");
            const bool has = at && swscanf_s(at + 5, L"%ld,%ld,%ld,%ld", &v[0], &v[1], &v[2], &v[3]) == 4;
            // 入力欄の四角は 16 ビットずつに詰めて送る (左・下を lParam、上を wParam)
            const LPARAM rect_lp = has ? MAKELPARAM(WORD(short(v[0])), WORD(short(v[3]))) : 0;
            const WPARAM rect_wp = has ? WPARAM(WORD(short(v[1]))) : 0;
            if (wcsstr(cmd, L"--toggle"))
                PostMessageW(w, WM_TOGGLE, rect_wp, rect_lp);
            else if (wcsstr(cmd, L"--hold-start"))
                PostMessageW(w, WM_HOLD_START, rect_wp, rect_lp);
            else if (hold_end)
                PostMessageW(w, WM_HOLD_END, 0, 0);
        }
        return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--hold-end")) {   // 起動していない所へ「離した」だけが来た
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    g_inbox = parse_inline(GetCommandLineW());
    g_inline = g_inbox != nullptr;
    g_autostart = wcsstr(GetCommandLineW(), L"--toggle") != nullptr || wcsstr(GetCommandLineW(), L"--hold-start") != nullptr;
    g_autostart_hold = wcsstr(GetCommandLineW(), L"--hold-start") != nullptr;
    if (const wchar_t* at = wcsstr(GetCommandLineW(), L"--at ")) {   // 入力欄のカーソルの四角 (左,上,右,下)
        long v[4] = {};
        if (swscanf_s(at + 5, L"%ld,%ld,%ld,%ld", &v[0], &v[1], &v[2], &v[3]) == 4) { g_mini = true; g_anchor = {v[0], v[1], v[2], v[3]}; }
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"shunti_voice";
    RegisterClassW(&wc);
    g_dpi = GetDpiForSystem();
    make_fonts();
    // 画面の右下 (作業領域の中) に出す
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    // 文節ツリー (voice_e3.bin があるとき) は文・文節 2 段・区切りのボタン・候補 5 段・ほかの文 3 つの高さ
    std::error_code fe;
    const bool tree = std::filesystem::exists(exe_dir() / L"voice_e3.bin", fe);
    const int body = tree ? 46 + 26 + 38 + 9 * 27 + 10 + 20 + 87 : N_CAND * 37;
    RECT r{0, 0, px(460), px(8 + 48 + 4 + 22 + 4 + body + 8 + (VOICE_LOG ? 34 : 0))};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, g_dpi);
    const int w = r.right - r.left, hgt = r.bottom - r.top;
    if (g_mini)   // 枠だけの小さい窓 (位置と高さは place_mini)
        g_wnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"shunti_voice", T(233), WS_POPUP | WS_BORDER | WS_CLIPCHILDREN,
                                0, 0, px(440), px(34), nullptr, nullptr, inst, nullptr);
    else
        g_wnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"shunti_voice", T(233),
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, wa.right - w - px(16), wa.bottom - hgt - px(16), w, hgt,
                                nullptr, nullptr, inst, nullptr);
    if (!g_wnd) return 1;
    g_status = T(237);
    dark_caption();
    g_dark = read_dark();
        g_pal = load_palette();
    if (g_mini && !g_inline) { g_fancy = read_setting("cand_tree"); apply_style(); g_need_h = px(34); place_mini(); }
    if (!g_inline && !wcsstr(GetCommandLineW(), L"--preload")) ShowWindow(g_wnd, SW_SHOWNOACTIVATE);   // --preload: 見えないまま待つ
    load_async();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (g_form && IsDialogMessageW(g_form, &m)) continue;   // 記録の窓の Tab・Enter
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (mutex) CloseHandle(mutex);
    // 認識のスレッドが走っている途中で閉じても、プロセスごと終わるので待たない
    ExitProcess(0);
}
