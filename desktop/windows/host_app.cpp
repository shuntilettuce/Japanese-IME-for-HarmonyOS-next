// shunti_host.exe: 変換エンジン・学習・ユーザー辞書と、アプリごとの組み立て (Composer) を持つ常駐のプロセス (12/06)。
// アプリの中の DLL (composer_api.cpp の RemoteComposer) が名前付きパイプでキーを渡し、見せ方を受け取る。
// 学習と設定はこのプロセスだけが書くので、ストア形式のアプリ (Claude のデスクトップアプリなど) の中で打っても、
// 書き込みが Windows にアプリ専用の写しへリダイレクトされない。やりとりの形は host_proto.h。
// 窓は出さない。同じログインのセッションに 1 つだけ (2 つ目はすぐ終わる)。
#include <windows.h>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/composer_wire.h"
#include "../core/layout.h"
#include "composer_api.h"
#include "dict_sync_win.h"
#include "globals.h"
#include "host_proto.h"
#include "input_log.h"
#include "shortcut_key.h"
#include "voice_target.h"

#include <chrono>
#include <filesystem>

using namespace shunti;
using namespace shunti::win;

namespace {

std::mutex g_core_mu;   // Core (変換エンジン・学習・ユーザー辞書) を使うのは 1 度に 1 つの組み立てだけ

// 設定が変わっていたら、変換エンジンに効く分を反映する (g_core_mu を持って呼ぶ)
void refresh_engine() {
    static bool applied = false;   // Core を開いたときに設定は読んでいる (refresh が false を返す) ので、最初は必ず反映する
    Core& c = core();
    if (c.settings.refresh() || !applied) {
        applied = true;
        c.apply(c.settings.get());
        Composer::PAGE = c.settings.get().page_size;
    }
}

// アプリ 1 つ分 (パイプの 1 つのつながり)
struct Session {
    bool stable = false;   // 版を含めないパイプ (Hello で版を決める)
    int proto = 0;         // 話す版 (版つきのパイプは最初から決まっている)
    bool close_after = false;
    std::string app;
    std::unique_ptr<Composer> c;
    Layout layout;
    std::string layout_name;
    std::vector<std::string> units;
    bool units_ok = false;
    u16 left_ctx;
    bool keep_saved = false;

    void load_layout(const std::string& name) {
        layout_name = name;
        layout = Layout();
        if (name.empty()) return;
        const std::wstring file = L"layout_" + std::wstring(name.begin(), name.end()) + L".tsv";
        for (const auto& dir : {user_dir(), module_dir()}) {   // 自分で足した配列 (設定のフォルダ) が先
            std::string t;
            if (read_file(dir / file, t) && layout.load(t)) return;
        }
    }

    void open(const std::string& a) {
        app = a;
        Core& k = core();
        c = std::make_unique<Composer>(k.conv.ok() ? &k.conv : nullptr, &k.learning, &k.dict, user_dir() / L"unknown_words.json");
        if (const size_t kp = k.cached_keep()) { c->set_keep(kp); keep_saved = true; }   // 前に測った打つ速さ
        if (INPUT_LOG_ENABLED) c->perf_hook = [](const char* op, double ms) { perf_log(op, ms); };
        if (INPUT_LOG_ENABLED)
            c->set_unk_trace([this](const char* what, const u16& r, const u16& s, const std::string& extra) {
                if (!c->options.secure_field && !c->options.private_mode) input_log_unk(what, r, s, extra);
            });
        c->set_style_log(&k.style);
        c->set_rephrase(&k.synonyms, &k.proof);
        c->set_app(app);
        c->flow = &k.flow;
        c->set_context_provider([this] { return left_ctx; });
        c->layout_typo = [this](Composer::LayoutTypo& lt) {
            return fill_layout_typo(&layout, units, units_ok, c->raw_keys(), c->raw_keys_valid(), lt);
        };
        if (INPUT_LOG_ENABLED)
            c->on_log = [this](const LogEvent& e) {
                if (!c->options.secure_field && !c->options.private_mode) input_log(e);   // パスワードの欄・プライベートの間は残さない
            };
    }
};

std::string key_name(const KeyEvent& ev) {   // 入力の記録用 (TextService と同じ)
    if (ev.key == Key::Char) return to_utf8(u16(1, ev.ch));
    static const char* names[] = {"", "sp", "enter", "bs", "del", "esc", "left", "right", "up", "down", "home", "end", "tab",
                                  "pgup", "pgdn", "f6", "f7", "f8", "f9", "f10", "henkan", "muhenkan"};
    const int k = int(ev.key);
    return std::string("{") + (ev.shift ? "S-" : "") + (k >= 0 && k < int(std::size(names)) ? names[k] : "?") + "}";
}

// 書いてよいファイル (設定のフォルダの中だけ)
bool user_file_allowed(const u16& name) { return name == u"settings.json" || name == u"app_open.tsv"; }

// 戻り値と組み立ての状態の写し (版 proto の形)
void write_state(wire::Writer& w, Composer& c, bool ret, const u16& ret_str, int proto) {
    w.b(ret);
    w.str(ret_str);
    w.i32(c.state_code());
    w.b(c.live_waiting());
    w.str(c.undoable().first);
    w.str(c.undoable().second);
    w.str(c.raw_keys());
    w.b(c.raw_keys_valid());
    w.str(c.take_commit());
    wire::put(w, c.view(), proto);
}

// 1 つの要求を扱って、応答を返す。壊れた要求なら false (つながりを切る)
bool handle(Session& s, const std::string& in, std::string& out) {
    wire::Reader r(in.data(), in.size());
    const uint8_t op = r.u8();
    wire::Writer w;
    bool ret = false;
    u16 ret_str;
    s.close_after = false;
    std::lock_guard<std::mutex> lock(g_core_mu);
    set_log_app(&s.app);
    struct Reset { ~Reset() { set_log_app(nullptr); } } reset;
    refresh_engine();
    int agreed = 0;
    if (op == host::Hello) {
        std::string app;
        if (s.stable) {
            // 版をやりとりして決める (合意できなければ 1 を返して切る)
            const uint32_t dll_proto = r.u32(), dll_min = r.u32();
            app = r.bytes();
            if (!r.ok()) return false;
            agreed = host::agree_version(int(dll_min), int(dll_proto), host::MIN_PROTO, host::PROTO);
        } else {
            if (r.u32() != uint32_t(s.proto)) return false;
            app = r.bytes();
            if (!r.ok()) return false;
            agreed = s.proto;
        }
        if (agreed > 0) { s.proto = agreed; s.open(app); }
        else s.close_after = true;
    } else {
        if (!s.c) return false;
        // 手元の文脈
        s.left_ctx = r.str();
        const std::string lname = r.bytes();
        s.units_ok = r.b();
        const uint32_t n = r.count(4);
        s.units.resize(n);
        for (auto& u : s.units) u = r.bytes();
        if (r.b()) s.c->options = wire::get_options(r, s.proto);
        if (!r.ok()) return false;
        if (lname != s.layout_name) s.load_layout(lname);
        Composer& c = *s.c;
        switch (op) {
            case host::Press: {
                const KeyEvent ev = wire::get_key(r);
                if (!r.ok()) return false;
                ret = c.press(ev);
                if (!s.keep_saved && c.calibrated()) { core().save_keep(c.keep()); s.keep_saved = true; }
                if (INPUT_LOG_ENABLED && !c.options.secure_field && !c.options.private_mode) input_log_key(key_name(ev), c.view().text);
                break;
            }
            case host::Passthrough: { const KeyEvent ev = wire::get_key(r); if (!r.ok()) return false; c.passthrough(ev); break; }
            case host::TypeKana: { const u16 t = r.str(); if (!r.ok()) return false; c.type_kana(t); break; }
            case host::SelectCandidate: { const int i = r.i32(); if (!r.ok()) return false; c.select_candidate(i); break; }
            case host::SelectSuggestion: { const int i = r.i32(); if (!r.ok()) return false; c.select_suggestion(i); break; }
            case host::SelectPost: { const int i = r.i32(); if (!r.ok()) return false; c.select_post(i); break; }
            case host::Finish: c.finish(); break;
            case host::Cancel: c.cancel(); break;
            case host::FlushLive: ret = c.flush_live(); break;
            case host::UndoCommit: ret = c.undo_commit(); break;
            case host::StartReconvert: {
                const u16 rd = r.str(), orig = r.str();
                if (!r.ok()) return false;
                ret = c.start_reconvert(rd, orig);
                break;
            }
            case host::ResetHistory: c.reset_history(); break;
            case host::ClearRecent: c.clear_recent(); break;
            case host::RomajiReading: { const u16 t = r.str(); if (!r.ok()) return false; ret_str = c.romaji_reading(t); break; }
            case host::ReadingOf: { const u16 t = r.str(); if (!r.ok()) return false; ret_str = c.reading_of(t); break; }
            case host::SetRomaji: {
                const bool ext = r.b(), clear = r.b();
                const uint32_t np = r.count(8);
                std::vector<std::pair<u16, u16>> pairs(np);
                for (auto& [k, v] : pairs) { k = r.str(); v = r.str(); }
                if (!r.ok()) return false;
                c.reset_romaji();
                if (ext) c.set_romaji_extended(true);
                if (clear) c.clear_romaji_table();
                for (auto& [k, v] : pairs) c.add_romaji(k, v);
                break;
            }
            case host::WriteUserFile: {
                const u16 name = r.str();
                const std::string data = r.bytes();
                if (!r.ok()) return false;
                ret = user_file_allowed(name) && write_file_atomic(user_dir() / std::wstring(name.begin(), name.end()), data);
                if (ret && name == u"settings.json") refresh_engine();
                break;
            }
            case host::LogSimple: {
                const std::string kind = r.bytes(), extra = r.bytes();
                if (!r.ok()) return false;
                if (INPUT_LOG_ENABLED && !c.options.private_mode && !c.options.secure_field) input_log_simple(kind.c_str(), extra);
                break;
            }
            case host::Sync: break;
            case host::ConfirmInferred: ret = c.confirm_inferred(); break;
            case host::CancelInferred: c.cancel_inferred(); break;
            case host::EditInferred: {
                const u16 rd = r.str(), sf = r.str();
                if (!r.ok()) return false;
                ret = c.edit_inferred(rd, sf);
                break;
            }
            default: return false;
        }
    }
    // 応答: 版を含めないパイプの Hello は、先に版のやりとりを返す
    if (op == host::Hello && s.stable) {
        w.u8(agreed > 0 ? 0 : 1);
        w.u32(uint32_t(host::PROTO));
        w.u32(uint32_t(host::MIN_PROTO));
        w.u32(uint32_t(host::PROTO));
        w.u32(uint32_t(agreed));
        if (agreed <= 0) {   // 合意できない: 版の欄だけ返して切る (DLL はすぐ予備に替える)
            out.swap(w.buf);
            return true;
        }
    } else {
        w.u8(0);
    }
    // 応答: 戻り値と組み立ての状態の写し
    Composer& c = *s.c;
    write_state(w, c, ret, ret_str, s.proto);
    out.swap(w.buf);
    return true;
}

bool read_all(HANDLE h, char* p, DWORD n) {
    while (n > 0) {
        DWORD got = 0;
        if (!ReadFile(h, p, n, &got, nullptr) || got == 0) return false;
        p += got;
        n -= got;
    }
    return true;
}
bool write_all(HANDLE h, const char* p, DWORD n) {
    while (n > 0) {
        DWORD put = 0;
        if (!WriteFile(h, p, n, &put, nullptr) || put == 0) return false;
        p += put;
        n -= put;
    }
    return true;
}

void serve(HANDLE pipe, int legacy_proto) {
    Session s;
    s.stable = legacy_proto == 0;
    s.proto = legacy_proto;
    std::string in, out;
    for (;;) {
        uint32_t len = 0;
        if (!read_all(pipe, reinterpret_cast<char*>(&len), 4) || len == 0 || len > (16u << 20)) break;
        in.resize(len);
        if (!read_all(pipe, in.data(), len)) break;
        if (!handle(s, in, out)) break;
        const uint32_t olen = uint32_t(out.size());
        if (!write_all(pipe, reinterpret_cast<const char*>(&olen), 4) || !write_all(pipe, out.data(), olen)) break;
        if (s.close_after) break;
    }
    {   // 組み立てを消すときも Core に触る (学習の書き出しなど)
        std::lock_guard<std::mutex> lock(g_core_mu);
        set_log_app(&s.app);
        s.c.reset();
        set_log_app(nullptr);
    }
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

void listen_on(const std::wstring& name, int legacy_proto) {
    bool first = true;
    for (;;) {
        HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                       PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                       PIPE_UNLIMITED_INSTANCES, 1 << 16, 1 << 16, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            // 同じ名前のパイプを別の常駐が持っている (更新直後など) こともある。あきらめずに待つ
            Sleep(first ? 500 : 100);
            continue;
        }
        first = false;
        if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
            CloseHandle(pipe);
            continue;
        }
        std::thread(serve, pipe, legacy_proto).detach();
    }
}

// ---- 声の入力の長押し (12/25)。キーボード全体を見て、設定で「声の入力」に割り当てた長押しを数え、
// 今フォーカスのあるアプリの IME に知らせる (voice_target.h)。IME の中だけでは Ctrl だけの押下が届かないアプリがあった
struct VoiceHook {
    PressDetector det;
    std::filesystem::file_time_type seen{};
    bool any = false;
    HWND started = nullptr;   // 長押しで知らせた先 (離したときも同じ所へ)
} g_vh;

void vh_reload() {
    std::error_code ec;
    const auto p = user_dir() / L"settings.json";
    const auto t = std::filesystem::last_write_time(p, ec);
    if (ec || t == g_vh.seen) return;
    g_vh.seen = t;
    Settings st;
    load_settings(p, st);
    g_vh.det.clear();
    g_vh.any = false;
    for (const auto& sc : st.shortcuts) {
        if (sc.second != "voice_input") continue;
        const ShortcutKey k = parse_shortcut_key(sc.first);
        if (!k.ok || k.press != PressKind::Long) continue;
        g_vh.det.add_binding(PressKey{normalize_shortcut_vk(k.vk), k.ctrl, k.shift, k.alt}, PressKind::Long);
        g_vh.any = true;
    }
}

void vh_fire(const std::vector<PressDetector::Trigger>& trigs) {
    for (const auto& t : trigs) {
        if (t.kind != PressKind::Long) continue;
        if (t.release) {
            if (g_vh.started) PostMessageW(g_vh.started, voice_target::kMsgHold, 0, 0);
            g_vh.started = nullptr;
            continue;
        }
        const voice_target::Target* vt = voice_target::view();
        if (!vt || !vt->inbox) continue;
        DWORD fpid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &fpid);
        if (fpid != vt->pid) continue;   // 前に出ているアプリで shunti IME が使われていない
        HWND inbox = reinterpret_cast<HWND>(uintptr_t(vt->inbox));
        if (!IsWindow(inbox)) continue;
        g_vh.started = inbox;
        PostMessageW(inbox, voice_target::kMsgHold, 1, 0);
    }
}

uint64_t vh_now() { return uint64_t(GetTickCount64()); }

LRESULT CALLBACK vh_proc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && g_vh.any) {
        const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(l);
        if (!(k->flags & LLKHF_INJECTED)) {
            const bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
            vh_fire(g_vh.det.feed({k->vkCode, down, vh_now()}));
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}

void voice_hook_thread() {
    vh_reload();
    HHOOK hk = SetWindowsHookExW(WH_KEYBOARD_LL, vh_proc, GetModuleHandleW(nullptr), 0);
    if (!hk) return;
    SetTimer(nullptr, 0, 15, nullptr);
    MSG m;
    int n = 0;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_TIMER) {
            vh_fire(g_vh.det.tick(vh_now()));
            if (++n % 130 == 0) vh_reload();   // 約 2 秒ごとに設定を見る
        }
        DispatchMessageW(&m);
    }
    UnhookWindowsHookEx(hk);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g_inst = nullptr;   // module_dir はこの exe のフォルダ (DLL と同じ所に入れる)
    (void)inst;
    HANDLE single = CreateMutexW(nullptr, TRUE, host::host_mutex());
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);   // 打鍵の応答を待たせない
    // 辞書とモデルを先に開いておく (最初につないだアプリを待たせない)
    std::thread([] {
        std::lock_guard<std::mutex> lock(g_core_mu);
        refresh_engine();
    }).detach();
    // 辞書の同期 (設定で同期ファイルを選んだときだけ働く)
    std::thread([] {
        dict_sync_win::loop(user_dir(), [](const std::function<void()>& write) {
            std::lock_guard<std::mutex> lock(g_core_mu);
            write();
        });
    }).detach();
    std::thread(voice_hook_thread).detach();
    // 版つきの名前のパイプ (すでに入っている古い DLL 用): その版の形で話す
    for (int v = host::MIN_PROTO; v <= host::PROTO; v++)
        std::thread([v] { listen_on(host::legacy_pipe_name(v), v); }).detach();
    // 版を含めない名前のパイプ (Hello で版を決める)
    listen_on(host::pipe_name(), 0);
    return 0;
}
