// PC 版の共通部分 (desktop/core) の試験。IME なしで打鍵を流し込み、入力中の見せ方と確定した文を確かめる。
//   core_test.exe <kkc_lex.bin> <kkc_model.bin> [作業用のフォルダ]
// 期待と違えば FAIL を出し、終了コードを 1 にする。変換の時間も出す。
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../core/composer.h"
#include "../core/composer_wire.h"
#include "../core/release_info.h"
#include "../core/datetime.h"
#include "../core/layout.h"
#include "../core/layout_import.h"
#include "../core/pos_classes.h"
#include "../core/romaji.h"
#include "../core/settings.h"
#include "../core/shortcut.h"
#include "../core/text.h"
#include "../core/typo_alts.h"
#include "../core/unknown_words.h"
#include "../windows/voice_inline.h"

#ifdef _WIN32
#include <windows.h>
#include "../windows/host_proto.h"
#endif

#ifdef __GLIBC__
#include <malloc.h>
#if __GLIBC_PREREQ(2, 33)
#define HEAP_USED() ([] { const auto m = mallinfo2(); return double(m.uordblks + m.hblkhd) / 1048576; }())   // 使っているヒープ (MB)
#endif
#endif

using namespace shunti;
namespace fs = std::filesystem;

static int failures = 0;

static std::string u8(const u16& s) { return to_utf8(s); }

static void expect(const char* name, const u16& got, const u16& want) {
    if (got == want) { printf("ok   %s: %s\n", name, u8(got).c_str()); return; }
    printf("FAIL %s: got [%s] want [%s]\n", name, u8(got).c_str(), u8(want).c_str());
    failures++;
}

static std::vector<char> slurp(const char* p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// 打鍵の並び: 普通の字はそのまま、{sp} {enter} {esc} {bs} {del} {left} {right} {up} {down} {home} {end} {tab}
// {pgdn} {pgup} {f6}〜{f10} {henkan} {muhenkan}、Shift つきは {S-left} のように
static void keys(Composer& c, const std::string& seq) {
    u16 s = from_utf8(seq);
    for (size_t i = 0; i < s.size(); i++) {
        KeyEvent ev;
        if (s[i] == u'{') {
            size_t j = s.find(u'}', i);
            std::string name = to_utf8(s.substr(i + 1, j - i - 1));
            i = j;
            if (name.rfind("S-", 0) == 0) { ev.shift = true; name = name.substr(2); }
            struct { const char* n; Key k; } names[] = {
                {"sp", Key::Space}, {"enter", Key::Enter}, {"esc", Key::Escape}, {"bs", Key::Backspace}, {"del", Key::Delete},
                {"left", Key::Left}, {"right", Key::Right}, {"up", Key::Up}, {"down", Key::Down}, {"home", Key::Home},
                {"end", Key::End}, {"tab", Key::Tab}, {"pgdn", Key::PageDown}, {"pgup", Key::PageUp}, {"f6", Key::F6},
                {"f7", Key::F7}, {"f8", Key::F8}, {"f9", Key::F9}, {"f10", Key::F10}, {"henkan", Key::Henkan},
                {"muhenkan", Key::Muhenkan}, {"eisu", Key::Eisu},
            };
            bool found = false;
            for (auto& n : names) if (name == n.n) { ev.key = n.k; found = true; }
            if (!found) { printf("unknown key %s\n", name.c_str()); failures++; }
        } else {
            ev.key = Key::Char;
            ev.ch = s[i];
            ev.shift = s[i] >= u'A' && s[i] <= u'Z';
        }
        c.press(ev);
    }
}

static u16 segs_of(const View& v) {
    u16 o;
    for (auto& sp : v.spans) {
        if (!o.empty()) o += u"|";
        if (sp.kind == SpanKind::Focused) o += u"[";
        o += v.text.substr(size_t(sp.start), size_t(sp.len));
        if (sp.kind == SpanKind::Focused) o += u"]";
    }
    return o;
}

// 同梱の配列 (desktop/layouts の <名前>.bnz と .txt) を表に直して読む。name は古い形の名前 (dvorak.tsv) でもよい
static std::string layout_text(const fs::path& dir, std::string name) {
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".tsv") == 0) name.resize(name.size() - 4);
    std::string t;
    auto rd = [&](const std::string& f, std::string& out) {
        std::ifstream in(dir / f, std::ios::binary);
        if (!in) return false;
        out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return true;
    };
    shunti::load_layout_files(rd, name, t);
    return t;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    if (argc < 3) { printf("usage: core_test <lex> <model> [workdir]\n"); return 2; }
    fs::path work = argc > 3 ? fs::path(argv[3]) : fs::temp_directory_path() / "shunti_core_test";
    fs::create_directories(work);
    fs::remove(work / "learned.json");
    fs::remove(work / "userdict.json");

    // ---- 常駐のプロセスとのやりとりの形 (composer_wire.h、12/06): 書いて読むと同じになる。途中で切れた中身は壊れているとわかる
    {
        View v;
        v.text = u"今日はRevolution";
        v.spans = {{0, 3, SpanKind(1)}, {3, 10, SpanKind(2)}};
        v.typed = u"きょうは";
        v.typed_fixed = true;
        v.typed_mark = {true, false, true};
        v.caret = 5; v.anchor = 2; v.cand_open = true;
        v.cands = {u"今日は", u"京は"}; v.cand_notes = {u"", u"地名"}; v.cand_inferred = {true, false}; v.cand_sel = 1;
        v.notice = u"「俊値」を「しゅんち」で覚えますか"; v.notice_id = 7;
        v.notice_reading = u"しゅんち"; v.notice_surface = u"俊値";
        v.sugg = {u"今日はいい天気"}; v.sugg_text = {u"いい天気"}; v.sugg_kinds = {3}; v.sugg_sel = -1;
        v.post = {u"です"};
        TreeWord tw;
        tw.surface = u"今日"; tw.rs = 0; tw.re = 3; tw.s = 1.5f; tw.link = 0.25f; tw.alts = {{u"京", 0.5f}};
        v.tree.resize(1);
        v.tree[0].main = {tw}; v.tree[0].p = 0.75f;
        v.tree_rs = 1; v.tree_re = 4; v.cand_short = 2; v.cand_scores = {0.9f, 0.1f}; v.cand_fork = 1;
        v.typed_heat = {0.5f, 1.5f};
        ComposerOptions o;
        o.live_wait = true; o.half_symbols = u"!?"; o.ctx_max = 40; o.rctx_max = 7; o.punct = 2; o.private_mode = true; o.infer_readings = false; o.learn_unknown_words = false;
        KeyEvent k;
        k.key = Key::Char; k.ch = u'R'; k.shift = true;
        wire::Writer w;
        wire::put(w, v);
        wire::put(w, o);
        wire::put(w, k);
        wire::Reader r(w.buf.data(), w.buf.size());
        const View v2 = wire::get_view(r);
        const ComposerOptions o2 = wire::get_options(r);
        const KeyEvent k2 = wire::get_key(r);
        const bool same = r.ok() && r.done() && v2.text == v.text && v2.spans.size() == 2 && v2.spans[1].len == 10 && v2.typed == v.typed &&
                          v2.typed_fixed && v2.typed_mark == v.typed_mark && v2.caret == 5 && v2.anchor == 2 && v2.cand_open && v2.cands == v.cands &&
                          v2.cand_notes == v.cand_notes && v2.cand_inferred == v.cand_inferred && v2.cand_sel == 1 &&
                          v2.notice == v.notice && v2.notice_id == v.notice_id && v2.notice_reading == v.notice_reading &&
                          v2.notice_surface == v.notice_surface && v2.sugg == v.sugg && v2.sugg_text == v.sugg_text &&
                          v2.sugg_kinds == v.sugg_kinds && v2.sugg_sel == -1 && v2.post == v.post && v2.tree.size() == 1 &&
                          v2.tree[0].main.size() == 1 && v2.tree[0].main[0].surface == u"今日" && v2.tree[0].main[0].alts.size() == 1 &&
                          v2.tree[0].main[0].alts[0].second == 0.5f && v2.tree[0].p == 0.75f && v2.tree_re == 4 && v2.cand_short == 2 &&
                          v2.cand_scores == v.cand_scores && v2.cand_fork == 1 && v2.typed_heat == v.typed_heat && o2.live_wait &&
                          o2.half_symbols == u"!?" && o2.ctx_max == 40 &&
                          o2.rctx_max == 7 && o2.punct == 2 && o2.private_mode && !o2.infer_readings && !o2.learn_unknown_words &&
                          k2.key == Key::Char && k2.ch == u'R' && k2.shift;
        printf("%s wire roundtrip\n", same ? "ok  " : "FAIL");
        if (!same) failures++;
        // 前の版 (proto 1): infer_readings と cand_inferred・notice を送らない。読むと既定のまま。すでに入っている古い DLL 用
        wire::Writer w1;
        wire::put(w1, v, 1);
        wire::put(w1, o, 1);
        wire::put(w1, k);
        wire::Reader r1(w1.buf.data(), w1.buf.size());
        const View v1 = wire::get_view(r1, 1);
        const ComposerOptions o1 = wire::get_options(r1, 1);
        const KeyEvent k1 = wire::get_key(r1);
        const bool same1 = r1.ok() && r1.done() && w1.buf.size() < w.buf.size() && v1.text == v.text && v1.cands == v.cands &&
                           v1.cand_notes == v.cand_notes && v1.cand_sel == 1 && v1.cand_inferred.empty() && v1.notice.empty() &&
                           v1.notice_id == 0 && v1.notice_reading.empty() && v1.notice_surface.empty() &&
                           v1.sugg == v.sugg && v1.sugg_text == v.sugg_text && v1.post == v.post &&
                           v1.tree.size() == 1 && v1.cand_scores == v.cand_scores && v1.cand_fork == 1 && v1.typed_heat == v.typed_heat &&
                           o1.live_wait && o1.half_symbols == u"!?" && o1.ctx_max == 40 && o1.rctx_max == 7 && o1.punct == 2 &&
                           o1.private_mode && o1.infer_readings && o1.learn_unknown_words && k1.key == Key::Char && k1.ch == u'R' && k1.shift;
        printf("%s wire roundtrip proto 1 (old DLL)\n", same1 ? "ok  " : "FAIL");
        if (!same1) failures++;
        // 前の版 (proto 3): infer_readings までは送るが learn_unknown_words は送らない。読むと既定 (オン) のまま
        wire::Writer w3;
        wire::put(w3, v, 3);
        wire::put(w3, o, 3);
        wire::put(w3, k);
        wire::Reader r3(w3.buf.data(), w3.buf.size());
        const View v3 = wire::get_view(r3, 3);
        const ComposerOptions o3 = wire::get_options(r3, 3);
        const KeyEvent k3 = wire::get_key(r3);
        const bool same3 = r3.ok() && r3.done() && v3.text == v.text && v3.notice_reading == v.notice_reading &&
                           v3.notice_surface == v.notice_surface && o3.live_wait && o3.half_symbols == u"!?" &&
                           o3.ctx_max == 40 && o3.rctx_max == 7 && o3.punct == 2 && o3.private_mode && !o3.infer_readings &&
                           o3.learn_unknown_words && k3.key == Key::Char && k3.ch == u'R' && k3.shift;
        printf("%s wire roundtrip proto 3 (previous version)\n", same3 ? "ok  " : "FAIL");
        if (!same3) failures++;
        bool all_cut_bad = true;   // 途中で切れたものは ok() が false (読みすぎない)
        for (size_t n = 0; n + 1 < w.buf.size(); n += 7) {
            wire::Reader rc(w.buf.data(), n);
            wire::get_view(rc);
            wire::get_options(rc);
            wire::get_key(rc);
            if (rc.ok()) { all_cut_bad = false; break; }
        }
        for (size_t n = 0; n + 1 < w1.buf.size(); n += 7) {
            wire::Reader rc(w1.buf.data(), n);
            wire::get_view(rc, 1);
            wire::get_options(rc, 1);
            wire::get_key(rc);
            if (rc.ok()) { all_cut_bad = false; break; }
        }
        for (size_t n = 0; n + 1 < w3.buf.size(); n += 7) {
            wire::Reader rc(w3.buf.data(), n);
            wire::get_view(rc, 3);
            wire::get_options(rc, 3);
            wire::get_key(rc);
            if (rc.ok()) { all_cut_bad = false; break; }
        }
        printf("%s wire truncated input is rejected\n", all_cut_bad ? "ok  " : "FAIL");
        if (!all_cut_bad) failures++;
        // 数が大きすぎる (壊れた) 並びで大きな確保をしない
        wire::Writer bad;
        bad.str(u"");
        bad.u32(0x7fffffff);
        wire::Reader rb(bad.buf.data(), bad.buf.size());
        wire::get_view(rb);
        printf("%s wire huge count is rejected\n", !rb.ok() ? "ok  " : "FAIL");
        if (rb.ok()) failures++;
#ifdef _WIN32
        // 常駐と DLL の版の決め方・パイプの名前 (版を含めない・古い版つきも残す)
        using namespace shunti::win;
        const bool neg = host::agree_version(1, 2, 1, 2) == 2 && host::agree_version(1, 2, 2, 3) == 2 &&
                         host::agree_version(2, 3, 1, 2) == 2 && host::agree_version(3, 4, 1, 2) == 0 &&
                         host::agree_version(1, 2, 3, 4) == 0 && host::pipe_name().find(L"-v") == std::wstring::npos &&
                         host::legacy_pipe_name(1).find(L"-v1-") != std::wstring::npos;
        printf("%s host proto agreement and pipe names\n", neg ? "ok  " : "FAIL");
        if (!neg) failures++;
#endif
    }

    // ---- 声の入力のやりとり (voice_inline.h): 結果と知らせを書いて読むと同じになる
    {
        shunti::voice_inline::Result res;
        res.request_id = 42;
        res.segments.push_back({{u"今日は", u"京は"}});
        res.segments.push_back({{u"いい", u"良い", u"好い"}});
        res.segments.push_back({{u"天気", u"転機"}});
        const std::vector<uint8_t> buf = shunti::voice_inline::encode_result(res);
        shunti::voice_inline::Result got;
        bool ok = shunti::voice_inline::decode_result(buf.data(), buf.size(), got) && got.request_id == 42 &&
                  got.segments.size() == 3 && got.segments[0].cands == res.segments[0].cands &&
                  got.segments[1].cands == res.segments[1].cands && got.segments[2].cands == res.segments[2].cands;
        bool bad = true;
        for (size_t n = 0; n + 1 < buf.size(); n += 3) {
            shunti::voice_inline::Result t;
            if (shunti::voice_inline::decode_result(buf.data(), n, t)) { bad = false; break; }
        }
        printf("%s voice_inline result roundtrip\n", ok ? "ok  " : "FAIL");
        if (!ok) failures++;
        printf("%s voice_inline result truncated rejected\n", bad ? "ok  " : "FAIL");
        if (!bad) failures++;
        printf("%s voice_inline result wrong magic rejected\n",
               !shunti::voice_inline::decode_result(buf.data() + 1, buf.size() - 1, got) ? "ok  " : "FAIL");
        if (shunti::voice_inline::decode_result(buf.data() + 1, buf.size() - 1, got)) failures++;
        shunti::voice_inline::Feedback fb;
        fb.request_id = 42;
        fb.kind = shunti::voice_inline::FeedbackKind::Commit;
        fb.chosen = {1, 0, 0};
        fb.text = u"京は良い天気";
        const std::vector<uint8_t> fbuf = shunti::voice_inline::encode_feedback(fb);
        shunti::voice_inline::Feedback fgot;
        const bool fok = shunti::voice_inline::decode_feedback(fbuf.data(), fbuf.size(), fgot) && fgot.request_id == 42 &&
                         fgot.kind == shunti::voice_inline::FeedbackKind::Commit && fgot.chosen == fb.chosen && fgot.text == fb.text;
        printf("%s voice_inline feedback roundtrip\n", fok ? "ok  " : "FAIL");
        if (!fok) failures++;
        shunti::voice_inline::Feedback cancel;
        cancel.request_id = 43;
        cancel.kind = shunti::voice_inline::FeedbackKind::Cancel;
        const std::vector<uint8_t> cbuf = shunti::voice_inline::encode_feedback(cancel);
        shunti::voice_inline::Feedback cgot;
        const bool cok = shunti::voice_inline::decode_feedback(cbuf.data(), cbuf.size(), cgot) && cgot.request_id == 43 &&
                         cgot.kind == shunti::voice_inline::FeedbackKind::Cancel && cgot.chosen.empty() && cgot.text.empty();
        printf("%s voice_inline cancel feedback roundtrip\n", cok ? "ok  " : "FAIL");
        if (!cok) failures++;
    }

    // ---- 声の入力の長押しの設定 (voice_hold_mode): 既定は hold、toggle を保存して読み直せる
    {
        Settings a;
        const bool def_hold = a.voice_hold_mode == "hold";
        a.voice_hold_mode = "toggle";
        save_settings(work / "voice_hold_settings.json", a);
        Settings b;
        const bool loaded = load_settings(work / "voice_hold_settings.json", b);
        const bool ok = def_hold && loaded && b.voice_hold_mode == "toggle";
        save_settings(work / "voice_hold_settings.json", Settings());
        Settings c;
        c.voice_hold_mode = "bogus";
        save_settings(work / "voice_hold_bad.json", c);
        Settings d;
        load_settings(work / "voice_hold_bad.json", d);
        const bool bad = d.voice_hold_mode == "hold";
        printf("%s voice_hold_mode setting roundtrip\n", ok ? "ok  " : "FAIL");
        if (!ok) failures++;
        printf("%s voice_hold_mode unknown value falls back to hold\n", bad ? "ok  " : "FAIL");
        if (!bad) failures++;
    }

    // ---- 打ち間違いの直しの強さ・文脈を読む字数 (詳細設定) が保存して読み直せる 2026-11-06
    {
        Settings a;
        a.typo_level = 2;
        a.ctx_left = 10;
        a.ctx_right = 999;
        save_settings(work / "knob_settings.json", a);
        Settings b;
        load_settings(work / "knob_settings.json", b);
        if (b.typo_level == 2 && b.ctx_left == 10 && b.ctx_right == CTX_LIMIT && typo_bias_of(2) < 0 && typo_bias_of(0) > 0 && typo_bias_of(1) == 0)
            printf("ok   typo/ctx level saved\n");
        else { printf("FAIL typo/ctx level: %d %d %d\n", b.typo_level, b.ctx_left, b.ctx_right); failures++; }
    }

    // ---- 見た目のテーマ (見た目の編集): 既定は 084ca84 の Windows 版の色と寸法、保存して読み直せる 2026-12-24
    {
        auto same_set = [](const ThemeSet& x, const ThemeSet& y) {
            return x.bg == y.bg && x.chip == y.chip && x.strip_bg == y.strip_bg && x.card == y.card && x.accent == y.accent &&
                   x.accent_soft == y.accent_soft && x.accent_strong == y.accent_strong && x.text == y.text && x.sub == y.sub &&
                   x.sel_bg == y.sel_bg && x.sel_text == y.sel_text && x.border == y.border && x.tip_bg == y.tip_bg &&
                   x.tip_border == y.tip_border && x.tip_text == y.tip_text && x.font == y.font &&
                   x.radius == y.radius && x.font_scale == y.font_scale && x.opacity == y.opacity && x.row_spacing == y.row_spacing;
        };
        Settings d;
        const ThemeSet& l = d.theme_custom.light;
        const ThemeSet& k = d.theme_custom.dark;
        const bool defaults = d.theme == "auto" && l.bg == "#FBFBFC" && l.chip == "#FBFBFC" && l.strip_bg == "#FBFBFC" &&
                              l.card == "#FBFBFC" && l.accent == "#1E54C7" && l.accent_soft == "#DCE7FD" && l.accent_strong == "#2F6FED" &&
                              l.text == "#1C1C1E" && l.sub == "#7A7F87" && l.sel_bg == "#DCE7FD" && l.sel_text == "#1C1C1E" &&
                              l.border == "#D7D8DB" && l.tip_bg == "#FFFFFF" && l.tip_border == "#C8C8CC" && l.tip_text == "#202020" &&
                              l.radius == 8 && l.font_scale == 100 && l.opacity == 100 && l.row_spacing == 8 && l.font.empty() &&
                              k.bg == "#2A2A2A" && k.chip == "#2A2A2A" && k.strip_bg == "#2A2A2A" && k.card == "#2A2A2A" &&
                              k.accent == "#5B9BFF" && k.accent_soft == "#274070" && k.accent_strong == "#2F6FED" &&
                              k.text == "#F2F2F7" && k.sub == "#9A9AA0" && k.sel_bg == "#274070" && k.sel_text == "#FFFFFF" &&
                              k.border == "#414141" && k.tip_bg == "#2A2A2A" && k.tip_border == "#555555" && k.tip_text == "#F2F2F7" &&
                              k.radius == 8 && k.font_scale == 100 && k.opacity == 100 && k.row_spacing == 8 && k.font.empty();
        expect("theme: defaults match 084ca84", defaults ? u"yes" : u"no", u"yes");

        Settings a;
        a.theme = "custom";
        a.theme_custom.light.bg = "#112233";
        a.theme_custom.light.chip = "#445566";
        a.theme_custom.light.strip_bg = "#778899";
        a.theme_custom.light.card = "#AABBCC";
        a.theme_custom.light.accent = "#123456";
        a.theme_custom.light.accent_soft = "#234567";
        a.theme_custom.light.accent_strong = "#345678";
        a.theme_custom.light.text = "#010203";
        a.theme_custom.light.sub = "#040506";
        a.theme_custom.light.sel_bg = "#070809";
        a.theme_custom.light.sel_text = "#0A0B0C";
        a.theme_custom.light.border = "#0D0E0F";
        a.theme_custom.light.tip_bg = "#111213";
        a.theme_custom.light.tip_border = "#141516";
        a.theme_custom.light.tip_text = "#171819";
        a.theme_custom.light.font = "Yu Mincho";
        a.theme_custom.light.radius = 18;
        a.theme_custom.light.font_scale = 125;
        a.theme_custom.light.opacity = 85;
        a.theme_custom.light.row_spacing = 12;
        a.theme_custom.dark.bg = "#101010";
        a.theme_custom.dark.accent = "#FF8800";
        a.theme_custom.dark.font = "Meiryo";
        a.theme_custom.dark.radius = 6;
        save_settings(work / "theme_settings.json", a);
        Settings b;
        load_settings(work / "theme_settings.json", b);
        const bool rt = b.theme == "custom" && same_set(a.theme_custom.light, b.theme_custom.light) && same_set(a.theme_custom.dark, b.theme_custom.dark);
        expect("theme: custom round-trip", rt ? u"yes" : u"no", u"yes");

        write_file_atomic(work / "theme_bad.json",
                          "{\"theme\":\"weird\",\"theme_custom\":{\"light\":{\"bg\":\"nope\",\"radius\":99,\"font_scale\":999,\"opacity\":1,\"row_spacing\":99},"
                          "\"dark\":{\"accent\":\"#abcdef\"}}}");
        Settings c;
        load_settings(work / "theme_bad.json", c);
        const bool cl = c.theme == "auto" && c.theme_custom.light.bg == "#FBFBFC" && c.theme_custom.light.radius == 32 &&
                        c.theme_custom.light.font_scale == 200 && c.theme_custom.light.opacity == 20 && c.theme_custom.light.row_spacing == 24 &&
                        c.theme_custom.dark.accent == "#ABCDEF";
        expect("theme: bad values clamped and normalized", cl ? u"yes" : u"no", u"yes");

        const std::string tj = theme_custom_json(a.theme_custom);
        ThemeCustom im;
        const bool imok = parse_theme_custom(tj, im) && same_set(a.theme_custom.light, im.light) && same_set(a.theme_custom.dark, im.dark);
        expect("theme: export/import json round-trip", imok ? u"yes" : u"no", u"yes");
        const bool act = &active_theme_set("custom", a.theme_custom, false) == &a.theme_custom.light &&
                         &active_theme_set("custom", a.theme_custom, true) == &a.theme_custom.dark &&
                         active_theme_set("light", a.theme_custom, true).bg == "#FBFBFC" &&
                         active_theme_set("dark", a.theme_custom, false).bg == "#2A2A2A" &&
                         active_theme_set("auto", a.theme_custom, true).bg == "#2A2A2A";
        expect("theme: auto/light/dark/custom choice", act ? u"yes" : u"no", u"yes");
    }

    // ---- 配列 (同時押し・親指・空白シフト・3 キー、同梱の表が読めること) 2026-10-16
    {
        auto texts = [](const std::vector<Layout::Out>& v) {
            u16 t;
            for (auto& o : v) t += o.key.empty() ? o.text : u"{" + from_utf8(o.key) + u"}";
            return t;
        };
        Layout L;
        std::string err;
        L.load("#! kind chord\na\tう\nk\tの\nlthumb+a\tを\nrthumb+a\tゔ\na+k\tA\nj+k+l\tX\nj\tj\nk+l\tY\nspace+a\tS\n", &err);
        // 押す・離すを順に (式の中で並べると呼ぶ順番が決まらないので、1 つずつ足していく)
        u16 got;
        auto D_ = [&](const char* k, uint64_t t) { got += texts(L.down(k, false, t)); };
        auto U_ = [&](const char* k, uint64_t t) { got += texts(L.up(k, t)); };
        auto T_ = [&](uint64_t t) { got += texts(L.tick(t)); };
        auto check = [&](const char* name, const u16& want) { expect(name, got, want); got.clear(); L.reset(); };
        D_("a", 0); D_("k", 20); U_("a", 80); U_("k", 85); check("chord: 時間内の同時押し", u"A");
        D_("a", 100); T_(200); U_("a", 210); check("chord: 時間切れは単打", u"う");
        D_("a", 300); U_("a", 310); check("chord: 離したら単打", u"う");
        D_("a", 400); D_("lthumb", 410); U_("a", 460); U_("lthumb", 470); check("thumb: 文字→親指 (順不同)", u"を");
        D_("lthumb", 450); U_("lthumb", 460); check("thumb: 単独は無変換", u"{muhenkan}");
        D_("rthumb", 500); D_("a", 520); U_("a", 530); U_("rthumb", 540); check("thumb: 親指→文字", u"ゔ");
        D_("j", 600); D_("k", 605); D_("l", 610); U_("j", 670); U_("k", 672); U_("l", 674); check("3 キー", u"X");
        D_("space", 700); D_("a", 800); U_("a", 810); U_("space", 820); check("space シフト", u"S");
        D_("space", 900); U_("space", 950); check("space 単独", u"{space}");
        D_("a", 1000); D_("k", 1200); T_(1400); U_("a", 1410); U_("k", 1410); check("時間をおいた 2 打は別々", u"うの");
        D_("a", 1500); D_("k", 1540); U_("a", 1570); U_("k", 1610); check("速打ちの重なり (ロールオーバー) は別々", u"うの");
        D_("a", 1600); D_("j", 1620); U_("j", 1640); T_(1720); check("押したままの字の中でタップ: 長押しの字は待たずに出る", u"うj");
        U_("a", 1730); got.clear(); L.reset();
        D_("a", 1650); D_("k", 1660); D_("a", 2200); D_("k", 2230); U_("a", 2300); U_("k", 2310); check("組を押したままのリピートは重ならない", u"A");
        D_("lthumb", 1700); D_("a", 1720); U_("a", 1780); D_("a", 1800); U_("a", 1860); U_("lthumb", 1900); check("連続シフト", u"をを");
        // 流儀の設定 (連続シフト・親指キーの割り当て・単独打鍵・キーリピート)
        L.continuous = false;
        D_("lthumb", 2400); D_("a", 2420); U_("a", 2480); D_("a", 2500); U_("a", 2560); U_("lthumb", 2600); check("連続シフトを切る: 2 字目は単打", u"をう");
        L.continuous = true;
        L.thumbs = 1;   // 無変換・空白: 空白が右親指
        if (L.map_key("space") != "rthumb" || !L.map_key("rthumb").empty()) { printf("FAIL map_key 無変換・空白\n"); failures++; }
        D_("rthumb", 2700); D_("a", 2710); U_("a", 2770); U_("rthumb", 2780); check("空白を右親指に: 空白+字", u"ゔ");
        D_("rthumb", 2800); U_("rthumb", 2850); check("空白を右親指に: 単独は空白", u"{space}");
        L.thumbs = 0;
        L.thumb_tap = false;
        D_("lthumb", 2900); U_("lthumb", 2950); check("親指の単独打鍵を切る", u"");
        L.thumb_tap = true;
        L.repeat = false;
        D_("j", 3000); T_(3200); D_("j", 3500); D_("j", 3530); U_("j", 3600); check("キーリピートを切る", u"j");
        L.repeat = true;
        Layout D;
        D.load("#! kind letters\nq\t'\nw\t,\na\ta\n");
        expect("letters: Shift の行が無い英字は大文字", texts(D.down("a", true, 0)), u"A");
        fs::path dir = fs::path(argv[1]).parent_path() / ".." / ".." / ".." / ".." / ".." / "desktop" / "layouts";
        {   // 前置シフト (月配列): d を打ってから e
            Layout P;
            P.load("#! kind kana\nd\t{p1}\ne\tし\np1>e\tね\n");
            u16 t;
            for (auto& o : P.down("d", false, 0)) t += o.text;
            P.up("d", 10);
            for (auto& o : P.down("e", false, 20)) t += o.text;
            P.up("e", 30);
            for (auto& o : P.down("e", false, 40)) t += o.text;
            expect("前置シフト", t, u"ねし");
        }
        int n_layouts = 0;
        for (auto& de : fs::directory_iterator(dir)) {   // 同梱の配列が全部読めること
            if (de.path().extension() != ".bnz") continue;
            n_layouts++;
            const std::string t = layout_text(dir, de.path().stem().string());
            Layout x;
            std::string e;
            if (!x.load(t, &e)) { printf("FAIL layout %s: %s\n", de.path().filename().string().c_str(), e.c_str()); failures++; }
        }
        printf("     layouts: %d 個\n", n_layouts);
        {   // AZIK (kind romaji): キーは読み替えず、ローマ字の表に綴りを足す
            const std::string t = layout_text(dir, "azik");
            Layout A;
            A.load(t);
            if (A.kind() != Layout::Kind::Romaji || A.handles("k") || A.romaji_pairs().size() < 400) { printf("FAIL azik layout\n"); failures++; }
            Romaji r;
            r.set_extended(true);
            for (auto& [k, v] : A.romaji_pairs()) r.add_pair(k, v);
            auto run = [&](const char* in) {
                u16 out;
                for (const char* p = in; *p; p++) out += r.process(char16_t(*p)).committed;
                return out + r.flush();
            };
            expect("azik にゅうじょうけん", run("nghjpkd"), u"にゅうじょうけん");   // 解説書の例 (NGHJPKD)
            expect("azik 撥音・二重母音", run("kzkqsh"), u"かんかいすう");
            expect("azik っ ん ー", run("a;taaqra:mzn"), u"あったあんらーまんん");
            expect("azik kk は きん", run("kk"), u"きん");
            expect("azik 表に無い重ね", run("ccu"), u"っちゅ");
            expect("azik 特殊拡張", run("wtsihadsms"), u"わたしはですます");
            expect("azik n の後", run("nkangi"), u"にんあんぎ");
            expect("azik 拗音互換", run("kgpxa"), u"きょうしゃ");
            Romaji s;   // ふつうのローマ字は変わらない
            u16 o;
            for (const char* p = "kkanzh"; *p; p++) o += s.process(char16_t(*p)).committed;
            expect("standard kk nz zh", o + s.flush(), u"っかん←");
        }
        {   // ACT・DvorakJP・SKY・gACT10 (kind romaji + キーの読み替え・元の表なし。例は作者の解説書から)
            auto load = [&](const char* name) {
                const std::string t = layout_text(dir, name);
                Layout x;
                if (!x.load(t)) { printf("FAIL %s load\n", name); failures++; }
                return x;
            };
            auto romaji_of = [&](const Layout& x) {
                Romaji r;
                r.set_extended(true);
                if (x.romaji_base_empty()) r.clear_table();
                for (auto& [k, v] : x.romaji_pairs()) r.add_pair(k, v);
                return r;
            };
            auto feed = [&](Romaji& r, const u16& keys) {
                u16 out;
                for (char16_t c : keys) out += r.process(c).committed;
                return out + r.flush();
            };
            auto keys_of = [&](Layout& x, const char* phys) {   // 物理キー (1 字ずつ) を読み替えた字の列
                u16 t;
                uint64_t now = 0;
                for (const char* p = phys; *p; p++) {
                    std::string k(1, *p);
                    for (auto& o : x.down(k, false, now)) t += o.text;
                    for (auto& o : x.up(k, now + 5)) t += o.text;
                    now += 100;
                }
                return t;
            };
            Layout act = load("act.tsv");
            if (act.kind() != Layout::Kind::Romaji || !act.handles("f") || act.romaji_base_empty()) { printf("FAIL act layout\n"); failures++; }
            expect("act キーは Dvorak", keys_of(act, "jfu"), u"hug");
            Romaji ra = romaji_of(act);
            auto act_run = [&](const char* s) { return feed(ra, from_utf8(s)); };
            expect("act 過去・国家", act_run("cacoco'ca"), u"かここっか");
            expect("act 許可・乗車・社長", act_run("cgocazmoushashathou"), u"きょかじょうしゃしゃちょう");
            expect("act 逆・病気・発表", act_run("gracubvouciha'pnou"), u"ぎゃくびょうきはっぴょう");
            expect("act 撥音・二重母音", act_run("c;zjqsjc,c,s."), u"かんぜんおんせんこうこうせい");
            expect("act ヤ行の省略", act_run("yoysytydyfyrynys"), u"よやくよってよいよりよるよくやく");
            expect("act 特殊拡張", act_run("hrhrndtdctnc"), u"ひとりひとりなどということについて");
            expect("act 外来語", act_run("twi-pa-twi"), u"てぃーぱーてぃ");
            expect("act n' は ない", act_run("n'nn"), u"ないん");
            Layout djp = load("dvorakjp.tsv");
            Romaji rd = romaji_of(djp);
            expect("dvorakjp 拗音拡張", feed(rd, u"cnarha"), u"きゃりゃ");
            expect("dvorakjp 撥音・二重母音", feed(rd, u"hqc;s.cn,"), u"ほんかんせいきょう");
            expect("dvorakjp ふつうのローマ字", feed(rd, u"kyakkasyouchi"), u"きゃっかしょうち");
            Layout sky = load("sky.tsv");
            Romaji rs = romaji_of(sky);
            expect("sky 論文の例", feed(rs, keys_of(sky, "uakjehhshfhdllbndgi")), u"あいのあるうつくしいぶんしょう");
            Layout g = load("gact10.tsv");
            if (!g.romaji_base_empty() || g.handles("a")) { printf("FAIL gact10 layout\n"); failures++; }
            Romaji rg = romaji_of(g);
            expect("gact10 ファイト", feed(rg, u".qks"), u"ふぁいと");
            expect("gact10 ヴォーカル", feed(rg, u"twiaof"), u"ゔぉーかる");
            expect("gact10 ティーパーティ", feed(rg, u"k,g:pa:k,g"), u"てぃーぱーてぃ");
            expect("gact10 ディスク", feed(rg, u"hng;fif"), u"でぃすく");
            expect("gact10 テュートリアル", feed(rg, u"k,f:ksogaof"), u"てゅーとりある");
            expect("gact10 ツィッター", feed(rg, u"kfrgrka:"), u"つぃったー");
            expect("gact10 ふつうのローマ字は効かない", feed(rg, u"ka"), u"た");
        }
    }

    // ---- ローマ字
    {
        Romaji r;
        auto run = [&](const char* in) {
            u16 out;
            for (const char* p = in; *p; p++) out += r.process(char16_t(*p)).committed;
            out += r.flush();
            return out;
        };
        expect("romaji konnnichiha", run("konnnichiha"), u"こんにちは");
        expect("romaji kanji", run("kanji"), u"かんじ");
        expect("romaji n'a", run("kan'i"), u"かんい");
        expect("romaji tte", run("kitte"), u"きって");
        expect("romaji z/", run("z/"), u"・");
        expect("romaji ca", run("cocoa"), u"ここあ");
        expect("romaji end n", run("hon"), u"ほん");
        expect("to_romaji", r.to_romaji(u"とうきょうでしゅっぱつ"), u"toukyoudeshuppatsu");
        expect("to_romaji n", r.to_romaji(u"かんい"), u"kanni");
    }
    expect("halfwidth kana", to_halfwidth_kana(u"ガッコウ　パン"), u"ｶﾞｯｺｳ ﾊﾟﾝ");

    // ---- 言い換えと校正の表 (2026-11-28)
    Synonyms syn;
    Proofreader proof;
    {
        std::string t;
        const fs::path rf = fs::path(argv[1]).parent_path();
        {
            std::ifstream f(rf / "kkc_synonyms.tsv", std::ios::binary);
            t.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }
        const int ng = syn.load(t);
        {
            std::ifstream f(rf / "kkc_proof.tsv", std::ios::binary);
            t.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }
        const int nr = proof.load(t);
        printf("     synonyms %d groups, proof %d rules\n", ng, nr);
        if (ng < 1000 || nr < 50) { printf("FAIL rephrase tables\n"); failures++; }
        auto has = [](const std::vector<u16>& v, const char16_t* w) { return std::find(v.begin(), v.end(), u16(w)) != v.end(); };
        auto a = syn.lookup(u"宛先", 8);   // 異表記から引ける・自分の語の別の表記 (宛て先・あて先) は出さない
        if (!has(a, u"送り先") || has(a, u"宛て先") || has(a, u"あて先") || has(a, u"宛先")) { printf("FAIL synonyms 宛先\n"); failures++; }
        else printf("ok   synonyms 宛先 -> %s ...\n", u8(a[0]).c_str());
        if (!syn.lookup(u"ぬるぽがっ", 8).empty()) { printf("FAIL synonyms unknown\n"); failures++; }
        auto f1 = proof.check(u"先生がおっしゃられた通りです");
        expect("proof 二重敬語", f1.empty() ? u16() : f1[0].text + u"/" + f1[0].reason, u"先生がおっしゃった通りです/二重敬語");
        auto f2 = proof.check(u"的を得た意見で汚名挽回した");
        expect("proof 2 つ", f2.size() == 2 ? f2[0].text + u"|" + f2[1].text : u16(), u"的を得た意見で汚名返上した|的を射た意見で汚名挽回した");
        if (!proof.check(u"今日はいい天気ですね").empty()) { printf("FAIL proof false alarm\n"); failures++; }
    }

    // ---- 日付・時刻 (2026-10-17 土曜 14:05 を固定して。HarmonyOS 版 DateTimePredictor と同じ決まり)
    {
        auto make_time = [](int y, int m, int d, int hh, int mi) {
            std::tm t{};
            t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_hour = hh; t.tm_min = mi; t.tm_isdst = -1;
            return std::mktime(&t);
        };
        const std::time_t now = make_time(2026, 10, 17, 14, 5);
        auto pred = [&](const char* r) { return datetime_predict(from_utf8(r), now); };
        auto at = [](const std::vector<u16>& v, size_t i) { return i < v.size() ? v[i] : u16(); };

        auto ky = pred("きょう");
        expect("datetime きょう[0]", at(ky, 0), u"2026年10月17日");
        expect("datetime きょう[1]", at(ky, 1), u"2026年10月17日(土)");
        expect("datetime きょう[2]", at(ky, 2), u"10月17日");
        expect("datetime きょう[3]", at(ky, 3), u"10月17日(土)");
        expect("datetime きょう[4]", at(ky, 4), u"10月17日(土曜日)");
        expect("datetime きょう[5]", at(ky, 5), u"10/17");
        expect("datetime きょう[6]", at(ky, 6), u"10/17(土)");
        expect("datetime きょう[7]", at(ky, 7), u"2026/10/17");
        expect("datetime きょう[8]", at(ky, 8), u"2026-10-17");
        expect("datetime きょう[9]", at(ky, 9), u"令和8年10月17日");
        expect("datetime きょう[10]", at(ky, 10), u"令和8年10月17日(土)");
        expect("datetime きょう 8 桁", at(ky, 11), u"20261017");
        expect("datetime きょう 6 桁", at(ky, 12), u"261017");
        if (ky.size() != 13) { printf("FAIL datetime きょう count %zu\n", ky.size()); failures++; }   // 11 形 + 数字 8 桁・6 桁
        // 1/7 (issue #92): 60 日より前なら来年。2026/10/17 から見て 1/7 は 2027 年の木曜
        auto has = [](const std::vector<u16>& v, const char16_t* w) { return std::find(v.begin(), v.end(), u16(w)) != v.end(); };
        if (!has(pred("1/7"), u"1月7日(木)")) { printf("FAIL datetime 1/7\n"); failures++; }
        expect("datetime 10/20", at(pred("10/20"), 3), u"10月20日(火)");
        expect("datetime 2025/1/7", at(pred("2025/1/7"), 0), u"2025年1月7日");
        if (!pred("13/1").empty() || !pred("2/30").empty() || !pred("1/").empty()) { printf("FAIL datetime slash reject\n"); failures++; }
        // 月・日を 2 桁にそろえた形。どちらも 2 桁の日 (2026/10/17) は 2026/10/17 と同じなので、きょう の数は変わらない
        expect("datetime 1/7 2 桁", at(pred("1/7"), 7) + u" " + at(pred("1/7"), 8), u"2027/1/7 2027/01/07");
        expect("datetime 20261107 2 桁", at(pred("20261107"), 8), u"2026/11/07");
        // 全角のカッコと先頭の形
        g_date_style.full_paren = true;
        g_date_style.top = 3;
        expect("datetime 全角カッコ・先頭", at(pred("きょう"), 0), u"10月17日（土）");
        expect("datetime 全角 ようび", at(pred("ようび"), 2), u"（土）");
        g_date_style = DateStyle{};

        expect("datetime あした", at(pred("あした"), 0), u"2026年10月18日");
        expect("datetime しあさって", at(pred("しあさって"), 0), u"2026年10月20日");
        expect("datetime さきおととい", at(pred("さきおととい"), 0), u"2026年10月14日");
        expect("datetime きのう", at(pred("きのう"), 0), u"2026年10月16日");

        // 曜日だけ (今日は土曜): 次のその曜日
        expect("datetime げつようび", at(pred("げつようび"), 0), u"2026年10月19日");
        expect("datetime かようび", at(pred("かようび"), 0), u"2026年10月20日");
        expect("datetime にちようび", at(pred("にちようび"), 0), u"2026年10月18日");
        expect("datetime げつよう (短縮)", at(pred("げつよう"), 0), u"2026年10月19日");

        // 週 + 曜日 (月曜はじまり)
        expect("datetime こんしゅうのげつようび", at(pred("こんしゅうのげつようび"), 0), u"2026年10月12日");
        expect("datetime らいしゅうのきんようび", at(pred("らいしゅうのきんようび"), 0), u"2026年10月23日");
        expect("datetime せんしゅうのすいようび", at(pred("せんしゅうのすいようび"), 0), u"2026年10月7日");
        expect("datetime さらいしゅうげつようび", at(pred("さらいしゅうげつようび"), 0), u"2026年10月26日");

        // ようび・なんようび -> 今日の曜日
        auto yb = pred("ようび");
        expect("datetime ようび", yb.empty() ? u16() : (yb[0] + u" " + yb[1] + u" " + yb[2]), u"土曜日 土 (土)");

        // 週の範囲 (月曜〜日曜)
        auto wk = pred("こんしゅう");
        expect("datetime こんしゅう", at(wk, 0), u"10月12日〜10月18日");
        expect("datetime こんしゅう 2", at(wk, 1), u"10/12〜10/18");
        expect("datetime らいしゅう", at(pred("らいしゅう"), 0), u"10月19日〜10月25日");
        expect("datetime せんしゅう", at(pred("せんしゅう"), 0), u"10月5日〜10月11日");

        // 月
        auto mo = pred("こんげつ");
        expect("datetime こんげつ", at(mo, 0), u"2026年10月");
        expect("datetime こんげつ 2", at(mo, 1), u"10月");
        expect("datetime らいげつ", at(pred("らいげつ"), 0), u"2026年11月");
        expect("datetime せんげつ", at(pred("せんげつ"), 0), u"2026年9月");

        // 日付に曜日をつける (<数>がつ<数>にち)
        auto md1 = pred("じゅうがつにじゅうにち");
        expect("datetime 10月20日", at(md1, 0), u"10月20日(火)");
        expect("datetime 10月20日 2", at(md1, 1), u"10月20日(火曜日)");
        expect("datetime 10月20日 3", at(md1, 2), u"10/20(火)");
        expect("datetime 10月20日 4", at(md1, 3), u"2026年10月20日(火)");
        auto md2 = pred("10がつ20にち");
        expect("datetime 10がつ20にち", at(md2, 0), u"10月20日(火)");
        if (!pred("にがつさんじゅうにち").empty()) { printf("FAIL datetime にがつさんじゅうにち\n"); failures++; }
        else printf("ok   datetime にがつさんじゅうにち\n");
        expect("datetime にがつにじゅうにち (60 日以上前は来年)", at(pred("にがつにじゅうにち"), 0), u"2月20日(土)");

        // 年
        expect("datetime 2026ねん", at(pred("2026ねん"), 0), u"令和8年");
        expect("datetime 20261018", at(pred("20261018"), 1), u"2026年10月18日(日)");
        {   // ありえない日は日付にしない (数字の書き換えだけ)
            const auto v = pred("20260230");
            bool date = false;
            for (auto& s : v) date = date || s.find(u'年') != u16::npos || s.find(u'/') != u16::npos;
            expect("datetime 20260230 (ありえない日)", u16(date ? u"あり" : u"なし"), u"なし");
        }
        expect("datetime れいわはちねん", at(pred("れいわはちねん"), 0), u"2026年");
        expect("datetime へいせいにねん", at(pred("へいせいにねん"), 0), u"1990年");
        expect("datetime しょうわごじゅうごねん", at(pred("しょうわごじゅうごねん"), 0), u"1980年");

        // いま (日付つきの時刻も)
        auto im = pred("いま");
        expect("datetime いま", at(im, 0), u"14:05");
        expect("datetime いま 2", at(im, 1), u"14時5分");
        expect("datetime いま 3", at(im, 2), u"午後2時5分");
        expect("datetime いま 4", at(im, 3), u"10月17日 14:05");
    }


    // ---- ショートカットキーの既定と移し替え (2026-10-16)
    {
        auto has = [](const std::vector<std::pair<std::string, std::string>>& v, const std::string& key, const std::string& func) {
            for (auto& p : v) if (p.first == key && p.second == func) return true;
            return false;
        };
        auto index_of = [](const std::vector<std::pair<std::string, std::string>>& v, const std::string& key, const std::string& func) {
            for (size_t i = 0; i < v.size(); i++) if (v[i].first == key && v[i].second == func) return int(i);
            return -1;
        };
        auto expect_shortcut = [&](const char* name, const std::vector<std::pair<std::string, std::string>>& v,
                                   const std::string& key, const std::string& func, bool want) {
            if (has(v, key, func) == want) { printf("ok   %s\n", name); return; }
            printf("FAIL %s: %s=%s\n", name, key.c_str(), func.c_str());
            failures++;
        };
        const auto msime = default_shortcuts("msime");
        expect_shortcut("shortcut msime Ctrl+U", msime, "Ctrl+U", "hiragana", true);
        expect_shortcut("shortcut msime Ctrl+M", msime, "Ctrl+M", "confirm", true);
        expect_shortcut("shortcut msime Ctrl+Space", msime, "Ctrl+Space", "ime_toggle", true);
        expect_shortcut("shortcut msime Henkan on", msime, "Henkan", "ime_on", true);
        expect_shortcut("shortcut msime Henkan reconvert", msime, "Henkan", "reconvert", true);
        expect_shortcut("shortcut msime Muhenkan off", msime, "Muhenkan", "ime_off", true);
        const int i_on = index_of(msime, "Henkan", "ime_on");
        const int i_rc = index_of(msime, "Henkan", "reconvert");
        if (i_on < 0 || i_rc < 0 || i_on >= i_rc) { printf("FAIL shortcut Henkan order\n"); failures++; }
        else printf("ok   shortcut Henkan order\n");
        const auto atok = default_shortcuts("atok");
        expect_shortcut("shortcut atok Ctrl+@", atok, "Ctrl+@", "han_alpha", true);
        expect_shortcut("shortcut atok Shift+Henkan", atok, "Shift+Henkan", "reconvert", true);
        const auto kotoeri = default_shortcuts("kotoeri");
        expect_shortcut("shortcut kotoeri Ctrl+I", kotoeri, "Ctrl+I", "seg_shrink", true);
        expect_shortcut("shortcut kotoeri Ctrl+Shift+R", kotoeri, "Ctrl+Shift+R", "reconvert", true);
        // 古い設定からの移し替え: オフにしていた機能は入れない (muhenkan_off=false なら Muhenkan が無い)
        const auto off = build_default_shortcuts("msime", "UIOPT", false, false, true);
        expect_shortcut("migrate no ctrl_space", off, "Ctrl+Space", "ime_toggle", false);
        expect_shortcut("migrate no muhenkan_off", off, "Muhenkan", "ime_off", false);
        expect_shortcut("migrate reconvert stays", off, "Henkan", "reconvert", true);
        // Ctrl + 字を変えていたらその字で (- はその F キーだけ割り当て無し)
        const auto custom = build_default_shortcuts("msime", "AB-C-", true, true, true);
        expect_shortcut("migrate custom ctrl", custom, "Ctrl+A", "hiragana", true);
        expect_shortcut("migrate custom pos C", custom, "Ctrl+C", "zen_alpha", true);
        bool any_halfkana = false;
        for (auto& p : custom) if (p.second == "halfkana") any_halfkana = true;
        if (!any_halfkana) printf("ok   migrate skip - (no halfkana)\n");
        else { printf("FAIL migrate skip -\n"); failures++; }
        printf("     shortcuts: %d\n", int(msime.size()));
        {
            const std::vector<std::pair<std::string, std::string>> custom = {{"Muhenkan", "ime_on"}, {"Muhenkan", "kana_cycle"}};
            auto pick = [&](bool open) {
                for (auto& p : custom)
                    if (p.first == "Muhenkan" && shortcut_active(p.second, open, true)) return p.second;
                return std::string();
            };
            if (pick(false) == "ime_on") printf("ok   shortcut ime_on off\n");
            else { printf("FAIL shortcut ime_on off\n"); failures++; }
            if (pick(true) == "kana_cycle") printf("ok   shortcut ime_on on falls through\n");
            else { printf("FAIL shortcut ime_on on falls through\n"); failures++; }
            if (!shortcut_active("ime_on", true, false) && !shortcut_active("ime_on", true, true) &&
                shortcut_active("ime_off", true, false) && !shortcut_active("ime_off", true, true))
                printf("ok   shortcut ime_on/off states\n");
            else { printf("FAIL shortcut ime_on/off states\n"); failures++; }
            auto pick_hira = [&](bool open) {
                for (auto& p : msime)
                    if (p.first == "Hiragana" && shortcut_active(p.second, open, true)) return p.second;
                return std::string();
            };
            if (pick_hira(false) == "ime_on" && pick_hira(true).empty()) printf("ok   shortcut Hiragana ime_on off only\n");
            else { printf("FAIL shortcut Hiragana ime_on off only\n"); failures++; }
        }
        expect_shortcut("shortcut default Ctrl long voice", msime, press_kind_key("Ctrl", PressKind::Long), "voice_input", true);
        expect_shortcut("shortcut default Ctrl+Shift+Space voice", msime, "Ctrl+Shift+Space", "voice_input", true);
    }

    // ---- ショートカットの押し方 (1回・2回・3回・長押し) の保存形式と判定 (2026-12-25)
    {
        auto ok_line = [&](const char* name, bool ok) {
            if (ok) printf("ok   %s\n", name);
            else { printf("FAIL %s\n", name); failures++; }
        };
        ShortcutBinding b;
        ok_line("press kind parse long",
                parse_shortcut_binding("Ctrl@long=voice_input", b) && b.key == "Ctrl" && b.press == PressKind::Long &&
                    b.func == "voice_input" && format_shortcut_binding(b) == "Ctrl@long=voice_input");
        ok_line("press kind parse single (old format)",
                parse_shortcut_binding("Ctrl+Shift+Space=voice_input", b) && b.key == "Ctrl+Shift+Space" && b.press == PressKind::Single &&
                    format_shortcut_binding(b) == "Ctrl+Shift+Space=voice_input");
        ok_line("press kind parse triple",
                parse_shortcut_binding("F6@3=convert", b) && b.key == "F6" && b.press == PressKind::Triple && b.func == "convert");
        ok_line("press kind parse double",
                parse_shortcut_binding("Shift@2=ime_toggle", b) && b.key == "Shift" && b.press == PressKind::Double && b.func == "ime_toggle");
        ok_line("press kind parse Ctrl+@ stays single",
                parse_shortcut_binding("Ctrl+@=han_alpha", b) && b.key == "Ctrl+@" && b.press == PressKind::Single);
        ok_line("press kind parse rejects broken", !parse_shortcut_binding("Ctrl@long", b) && !parse_shortcut_binding("=voice_input", b) &&
                                                     !parse_shortcut_binding("Ctrl@long=", b));
        const std::vector<std::pair<std::string, std::string>> kinds = {
            {"Shift@2", "ime_toggle"}, {"F6@3", "convert"}, {"Ctrl@long", "voice_input"}, {"Ctrl+U", "hiragana"}};
        Settings sa;
        sa.shortcuts = kinds;
        save_settings(work / "shortcut_kind_settings.json", sa);
        Settings sb;
        const bool loaded = load_settings(work / "shortcut_kind_settings.json", sb);
        ok_line("press kind settings roundtrip", loaded && sb.shortcuts == kinds);
        // 古い設定 (shortcuts_v 3) は元の割り当てをそのまま読み、後から増えた既定だけを 1 回足す
        {
            std::ofstream f(work / "shortcut_old_settings.json");
            f << "{\"keymap\":\"msime\",\"shortcuts_v\":3,\"shortcuts\":[\"Ctrl+U=hiragana\",\"Ctrl+Shift+Space=voice_input\"]}\n";
        }
        Settings old;
        const bool old_loaded = load_settings(work / "shortcut_old_settings.json", old);
        const bool old_ok = old_loaded && old.shortcuts.size() == 6 && old.shortcuts[0].first == "Ctrl+U" &&
                            old.shortcuts[0].second == "hiragana" && old.shortcuts[1].first == "Ctrl+Shift+Space" &&
                            old.shortcuts[2].first == press_kind_key("Ctrl", PressKind::Long) && old.shortcuts[2].second == "voice_input" &&
                            old.shortcuts[3] == std::make_pair(std::string("Ctrl+Down"), std::string("seg_commit")) &&
                            old.shortcuts[4] == std::make_pair(std::string("Ctrl+N"), std::string("seg_commit")) &&
                            old.shortcuts[5] == std::make_pair(std::string("Ctrl+F7"), std::string("register_word"));
        ok_line("press kind old settings keep entries and add default", old_ok);
        save_settings(work / "shortcut_old_settings.json", old);
        Settings old2;
        load_settings(work / "shortcut_old_settings.json", old2);
        ok_line("press kind old settings migration runs once", old2.shortcuts == old.shortcuts);
        std::string saved_text;
        if (std::ifstream f(work / "shortcut_old_settings.json", std::ios::binary); f) saved_text.assign(std::istreambuf_iterator<char>(f), {});
        ok_line("press kind settings writes v5", saved_text.find("\"shortcuts_v\": 5") != std::string::npos);

        const PressKey ctrl{SC_VK_CONTROL, false, false, false};
        const PressKey shift{SC_VK_SHIFT, false, false, false};
        const PressKey k_ctrl{'K', true, false, false};
        auto has_trig = [](const std::vector<PressDetector::Trigger>& v, const PressKey& key, PressKind kind, bool release) {
            for (auto& t : v) if (t.key == key && t.kind == kind && t.release == release) return true;
            return false;
        };
        auto feed = [](PressDetector& d, uint32_t vk, bool down, uint64_t t) { return d.feed({vk, down, t}); };
        {
            PressDetector d;
            d.add_binding(ctrl, PressKind::Long);
            ok_line("detector only manages registered keys", d.manages(ctrl) && !d.manages(shift));
            auto t0 = feed(d, SC_VK_CONTROL, true, 1000);
            auto t1 = d.tick(1399);
            auto t2 = d.tick(1400);
            auto t3 = feed(d, SC_VK_CONTROL, false, 1450);
            auto t4 = d.tick(1600);
            ok_line("detector Ctrl long fires at 400ms",
                    t0.empty() && t1.empty() && has_trig(t2, ctrl, PressKind::Long, false) && !has_trig(t2, ctrl, PressKind::Long, true) &&
                        has_trig(t3, ctrl, PressKind::Long, true) && t4.empty());
        }
        {
            PressDetector d;
            d.add_binding(ctrl, PressKind::Long);
            feed(d, SC_VK_CONTROL, true, 2000);
            feed(d, 'C', true, 2100);
            feed(d, 'C', false, 2120);
            feed(d, SC_VK_CONTROL, false, 2200);
            auto late = d.tick(2600);
            ok_line("detector Ctrl+C cancels Ctrl long", late.empty());
        }
        {
            PressDetector e;
            e.add_binding(ctrl, PressKind::Single);
            e.add_binding(ctrl, PressKind::Long);
            feed(e, SC_VK_CONTROL, true, 3000);
            feed(e, 'A', true, 3040);
            auto a_up = feed(e, 'A', false, 3050);
            auto c_up = feed(e, SC_VK_CONTROL, false, 3100);
            auto e_out = e.tick(3500);
            PressDetector f;
            f.add_binding(ctrl, PressKind::Single);
            f.add_binding(ctrl, PressKind::Long);
            feed(f, SC_VK_CONTROL, true, 3000);
            auto tap = feed(f, SC_VK_CONTROL, false, 3030);
            ok_line("detector Ctrl used with another key is not a press",
                    a_up.empty() && c_up.empty() && e_out.empty() && has_trig(tap, ctrl, PressKind::Single, false));
        }
        {
            PressDetector d;
            d.add_binding(ctrl, PressKind::Double);
            auto a = feed(d, SC_VK_CONTROL, true, 0);
            auto b1 = feed(d, SC_VK_CONTROL, false, 40);
            auto c = feed(d, SC_VK_CONTROL, true, 150);
            auto e = feed(d, SC_VK_CONTROL, false, 180);
            ok_line("detector Ctrl double press (alone)", a.empty() && b1.empty() && c.empty() && has_trig(e, ctrl, PressKind::Double, false));
            feed(d, SC_VK_CONTROL, true, 1000);
            feed(d, SC_VK_CONTROL, false, 1030);
            feed(d, 'A', true, 1100);
            feed(d, 'A', false, 1120);
            feed(d, SC_VK_CONTROL, true, 1200);
            feed(d, SC_VK_CONTROL, false, 1230);
            auto none = d.tick(1600);
            ok_line("detector Ctrl double resets when another key is between", none.empty());
        }
        {
            PressDetector d;
            d.add_binding(k_ctrl, PressKind::Single);
            d.add_binding(k_ctrl, PressKind::Double);
            auto t0 = feed(d, SC_VK_CONTROL, true, 0);
            auto t1 = feed(d, 'K', true, 10);
            auto t2 = feed(d, 'K', false, 30);
            auto single = d.tick(30 + PRESS_MULTI_WINDOW_MS - 1);
            auto single2 = d.tick(30 + PRESS_MULTI_WINDOW_MS);
            ok_line("detector single waits only for keys with double binding",
                    t0.empty() && t1.empty() && t2.empty() && single.empty() && has_trig(single2, k_ctrl, PressKind::Single, false));
            PressDetector e;
            e.add_binding(k_ctrl, PressKind::Single);
            e.add_binding(k_ctrl, PressKind::Double);
            feed(e, SC_VK_CONTROL, true, 500);
            feed(e, 'K', true, 510);
            feed(e, 'K', false, 530);
            feed(e, SC_VK_CONTROL, false, 540);
            feed(e, SC_VK_CONTROL, true, 600);
            feed(e, 'K', true, 610);
            auto dbl = feed(e, 'K', false, 630);
            ok_line("detector Ctrl+K double press", has_trig(dbl, k_ctrl, PressKind::Double, false));
        }
        {
            PressDetector d;
            d.add_binding(ctrl, PressKind::Triple);
            feed(d, SC_VK_CONTROL, true, 0);
            feed(d, SC_VK_CONTROL, false, 30);
            feed(d, SC_VK_CONTROL, true, 100);
            feed(d, SC_VK_CONTROL, false, 130);
            feed(d, SC_VK_CONTROL, true, 200);
            auto third = feed(d, SC_VK_CONTROL, false, 230);
            ok_line("detector Ctrl triple press", has_trig(third, ctrl, PressKind::Triple, false));
        }
        {
            PressDetector d;
            d.add_binding(k_ctrl, PressKind::Long);
            feed(d, SC_VK_CONTROL, true, 0);
            feed(d, 'K', true, 10);
            auto before = d.tick(409);
            auto at = d.tick(410);
            auto rel = feed(d, 'K', false, 450);
            ok_line("detector Ctrl+K long press", before.empty() && has_trig(at, k_ctrl, PressKind::Long, false) &&
                                                 has_trig(rel, k_ctrl, PressKind::Long, true));
        }
    }

    auto lex = slurp(argv[1]);
    auto model = slurp(argv[2]);
    Converter conv;
    const char* th = getenv("SHUNTI_THREADS");
    auto t_open = std::chrono::steady_clock::now();
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), th ? atoi(th) : 1)) { printf("engine open failed\n"); return 2; }
    printf("     engine open %.1f ms (threads %d)\n",
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_open).count(), th ? atoi(th) : 1);
    {   // AI学習 (2026-11-05): 確定した文で育て、保存し、別の Converter が読み直す。消したら初めの値に戻る
        const std::filesystem::path d = work / "ai";
        std::error_code ec;
        std::filesystem::remove_all(d, ec);
        std::filesystem::create_directories(d, ec);
        Converter ai;
        if (!ai.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL ai open\n"); failures++; }
        auto top = [](Converter& c, const u16& r) { auto v = c.convert(u"", r, 5).cands; return v.empty() ? u16() : v[0]; };
        const u16 base = top(ai, u"きしゃ");
        ai.ai_learn(u"", u"きしゃ", u"汽車");   // オフの間は何もしない
        if (std::filesystem::exists(d / "ai_learn.bin")) { printf("FAIL ai off writes\n"); failures++; }
        ai.set_ai_learn(d / "ai_learn.bin");
        // 1 位を覆すのは従来の学習の役目。AI学習は少しずつ寄せる (損失 = 確定した表記の経路の -log 確率) ので、下がるかを見る
        float l0 = -1, l1 = -1;
        for (int i = 0; i < 30; i++) { l1 = ai.ai_learn(u"", u"きしゃ", u"汽車"); if (i == 0) l0 = l1; }
        const auto sz = std::filesystem::file_size(ai.ai_file(), ec);
        // 保存先はモデルごと (ai_learn_<モデルの印>.bin。2026-11-06)
        if (ai.ai_file().filename().string().rfind("ai_learn_", 0) == 0 && !std::filesystem::exists(d / "ai_learn.bin")) printf("ok   ai per-model file: %s\n", ai.ai_file().filename().string().c_str());
        else { printf("FAIL ai per-model file: %s\n", ai.ai_file().string().c_str()); failures++; }
        if (ec || sz < 8) { printf("FAIL ai save\n"); failures++; }
        if (l0 > 0 && l1 >= 0 && l1 < l0 - 0.3f) printf("ok   ai learn: loss %.3f -> %.3f (%d bytes, top %s)\n", l0, l1, int(sz), to_utf8(top(ai, u"きしゃ")).c_str());
        else { printf("FAIL ai learn: loss %.3f -> %.3f\n", l0, l1); failures++; }
        Converter other;   // 別の窓 (別のプロセス) の代わり: 保存した続きから
        other.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        other.set_ai_learn(d / "ai_learn.bin");
        const float lr = other.ai_learn(u"", u"きしゃ", u"汽車");
        if (lr >= 0 && lr < l0 - 0.3f) printf("ok   ai reload: loss %.3f\n", lr);
        else { printf("FAIL ai reload: loss %.3f\n", lr); failures++; }
        forget_all(d);   // 学習を全部消しても AI学習の重みは残る (消すのは AI学習を外すときだけ)
        if (other.ai_learn(u"", u"きしゃ", u"汽車") < 0 || !std::filesystem::exists(other.ai_file())) { printf("FAIL ai kept by forget_all\n"); failures++; }
        forget_ai_learn(d);   // 外すとき: 消したら初めの値に戻る
        {   // 消したあとに開き直した窓は初めの値 (表記ごとの点数 ai_words.bin も消える)
            Converter fresh;
            fresh.open(lex.data(), lex.size(), model.data(), model.size(), 1);
            fresh.set_ai_learn(d / "ai_learn.bin");
            if (std::filesystem::exists(d / "ai_words.bin")) { printf("FAIL ai forget words\n"); failures++; }
            expect("ai forget top", top(fresh, u"きしゃ"), base);
            fresh.set_ai_learn({});
        }
        const float lf = other.ai_learn(u"", u"きしゃ", u"汽車");
        if (std::fabs(lf - l0) < 1e-3f) printf("ok   ai forget: loss %.3f\n", lf);
        else { printf("FAIL ai forget: loss %.3f (first %.3f)\n", lf, l0); failures++; }
        other.set_ai_learn({});
        ai.set_ai_learn({});
        // 確定した文の記録があるところでオンにしたら、裏でまとめて学ぶ (2026-11-05)。2 回目は記録が変わっていないので学ばない
        forget_all(d);
        forget_ai_learn(d);
        {
            std::ofstream log(d / RECENT_FILE, std::ios::binary);
            const long long t0 = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() - 1000;
            for (int i = 0; i < 30; i++) log << (t0 + i) << "\tC\t" << to_utf8(u"きしゃ") << "\t" << to_utf8(u"汽車") << "\t\n";
            log << (t0 + 40) << "\tL\t" << to_utf8(u"かわ") << "\t" << to_utf8(u"川") << "\t0\t0\n";   // 確定の記録でない行は飛ばす
        }
        Converter bulk;
        bulk.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        bulk.set_ai_learn(d / "ai_learn.bin");
        const bool was_busy = bulk.ai_busy();
        bulk.ai_wait();
        if (was_busy && bulk.ai_bulk_learned() == 30 && std::filesystem::exists(bulk.ai_file()) && !std::filesystem::exists(d / "ai_learn.lock"))
            printf("ok   ai bulk: 30\n");
        else { printf("FAIL ai bulk: busy %d learned %d\n", int(was_busy), bulk.ai_bulk_learned()); failures++; }
        const float lb = bulk.ai_learn(u"", u"きしゃ", u"汽車");
        if (lb >= 0 && lb < l0 - 0.3f) printf("ok   ai bulk loss: %.3f\n", lb);
        else { printf("FAIL ai bulk loss: %.3f\n", lb); failures++; }
        Converter again;
        again.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        again.set_ai_learn(d / "ai_learn.bin");
        if (again.ai_busy()) { again.ai_wait(); printf("FAIL ai bulk again\n"); failures++; }
        else printf("ok   ai bulk again: skipped\n");
        again.set_ai_learn({});
        // 前の 1 つだけの保存 (ai_learn.bin) は、今のモデルの名前に移して引き継ぐ。リセットはどのモデルの分も消す
        const std::filesystem::path per = bulk.ai_file();
        bulk.set_ai_learn({});
        std::filesystem::rename(per, d / "ai_learn.bin", ec);
        std::ofstream(d / "ai_learn_00000000.bin", std::ios::binary) << "x";   // ほかのモデルの分のつもり
        Converter old;
        old.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        old.set_ai_learn(d / "ai_learn.bin");
        old.ai_wait();
        const float lo = old.ai_learn(u"", u"きしゃ", u"汽車");
        if (std::filesystem::exists(per) && !std::filesystem::exists(d / "ai_learn.bin") && lo >= 0 && lo < l0 - 0.3f) printf("ok   ai adopt old file: loss %.3f\n", lo);
        else { printf("FAIL ai adopt old file: loss %.3f\n", lo); failures++; }
        old.set_ai_learn({});
        forget_ai_learn(d);
        if (!std::filesystem::exists(per) && !std::filesystem::exists(d / "ai_learn_00000000.bin")) printf("ok   ai forget all models\n");
        else { printf("FAIL ai forget all models\n"); failures++; }
    }
    {   // 数字だけの読みの書き換え (2026-10-30)
        auto at = [](const std::vector<u16>& v, size_t i) { return i < v.size() ? v[i] : u16(); };
        auto has = [](const std::vector<u16>& v, const u16& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
        expect("number 2026 era", at(number_forms(u"2026"), 0), u"令和8年");
        if (!has(number_forms(u"2026"), u"二千二十六") || !has(number_forms(u"2026"), u"2,026")) { printf("FAIL number 2026\n"); failures++; }
        if (!has(number_forms(u"20"), u"二十") || !has(number_forms(u"20"), u"⑳") || !has(number_forms(u"20"), u"⓴")) { printf("FAIL number 20\n"); failures++; }
        if (!has(number_forms(u"50"), u"㊿") || !has(number_forms(u"21"), u"㉑") || !has(number_forms(u"36"), u"㊱") || !has(number_forms(u"0"), u"⓪")) { printf("FAIL number circled\n"); failures++; }
        if (!has(number_forms(u"12345678"), u"1234万5678") || !has(number_forms(u"1000000"), u"100万") || !has(number_forms(u"1000000"), u"百万")) { printf("FAIL number big\n"); failures++; }
        if (!number_forms(u"01").empty() || !number_forms(u"3a").empty() || !number_forms(u"123456789012345678901").empty()) { printf("FAIL number reject\n"); failures++; }
    }
    {   // 小さい数の読みの数字 (いち -> 1・に -> 2・ご -> 5・じゅう -> 10) が普通の語を押しのけない (2026-12-24)
        auto cands = [&](const char16_t* r) { Conversion cv = conv.convert(u"", r, 10); return cv.cands; };
        auto is_digits = [](const u16& s) {
            if (s.empty()) return false;
            for (char16_t c : s) if (!((c >= u'0' && c <= u'9') || (c >= 0xFF10 && c <= 0xFF19))) return false;
            return true;
        };
        auto has_ascii_digit = [](const u16& s) {
            for (char16_t c : s) if (c >= u'0' && c <= u'9') return true;
            return false;
        };
        auto top = [&](const char16_t* r) { auto v = cands(r); return v.empty() ? u16() : v[0]; };
        auto first_digit_in = [&](const std::vector<u16>& v) {
            for (size_t i = 0; i < v.size(); i++) if (is_digits(v[i])) return int(i);
            return -1;
        };
        const u16 i_top = top(u"いち");
        if (i_top != u"1" && i_top != u"１" && (i_top == u"位置" || i_top == u"一")) printf("ok   small number いち top: %s\n", u8(i_top).c_str());
        else { printf("FAIL small number いち top: %s\n", u8(i_top).c_str()); failures++; }
        const u16 n_top = top(u"に");
        if (n_top != u"2" && n_top != u"２") printf("ok   small number に top: %s\n", u8(n_top).c_str());
        else { printf("FAIL small number に top: %s\n", u8(n_top).c_str()); failures++; }
        const u16 g_top = top(u"ご");
        if (g_top != u"5" && g_top != u"５") printf("ok   small number ご top: %s\n", u8(g_top).c_str());
        else { printf("FAIL small number ご top: %s\n", u8(g_top).c_str()); failures++; }
        const u16 sent_top = top(u"いちになる");
        if (!has_ascii_digit(sent_top)) printf("ok   small number いちになる top: %s\n", u8(sent_top).c_str());
        else { printf("FAIL small number いちになる top: %s\n", u8(sent_top).c_str()); failures++; }
        for (const char16_t* r : {u"いち", u"に", u"さん", u"よん", u"し", u"ご", u"ろく", u"なな", u"しち", u"はち", u"きゅう", u"く", u"ぜろ", u"れい", u"じゅう"}) {
            auto v = cands(r);
            const int at = first_digit_in(v);
            if (at < 0 || at >= 5) printf("ok   small number digit not in top 5: %s (%d)\n", u8(u16(r)).c_str(), at);
            else { printf("FAIL small number digit in top 5: %s at %d [%s]\n", u8(u16(r)).c_str(), at, u8(v[size_t(at)]).c_str()); failures++; }
        }
        auto big = cands(u"にせんえん");
        bool has_big = false;
        for (size_t i = 0; i < big.size() && i < 3; i++) has_big = has_big || big[i] == u"2000円" || big[i] == u"2,000円";
        if (has_big) printf("ok   number にせんえん top 3\n");
        else { printf("FAIL number にせんえん top 3\n"); failures++; }
        auto typed = cands(u"2000");
        if (!typed.empty() && typed[0] == u"2000") printf("ok   digits typed stay: %s\n", u8(typed[0]).c_str());
        else { printf("FAIL digits typed stay\n"); failures++; }
    }
    {   // 時間を指定して学習を戻す: 控えの時刻より新しい分だけ、元の値へ (2026-10-30)
        const std::filesystem::path d = work / "forget";
        std::error_code ec;
        std::filesystem::remove_all(d, ec);
        std::filesystem::create_directories(d, ec);
        {
            Learning l(d / "learned.json");
            StyleLog st(d / "style.json");
            l.record(u"かわ", u"川");
            l.record(u"かわ", u"川");
            std::filesystem::rename(d / RECENT_FILE, d / "keep.tsv", ec);
            std::ofstream old(d / RECENT_FILE, std::ios::binary);   // 2 回目までは 1 時間より前のこと
            old << "1000\tL\t" << to_utf8(u"かわ") << "\t" << to_utf8(u"川") << "\t0\t0\n";
            old.close();
            l.record(u"かわ", u"川");
            l.record(u"やま", u"山");
            st.record(u"山", {1.f, 0.f});
            const int n = forget_recent(d, 2000);
            if (n != 3) { printf("FAIL forget_recent count %d\n", n); failures++; }
            int kawa = 0;
            for (auto& c : l.counts(u"かわ")) if (c.first == u"川") kawa = c.second;
            if (kawa != 4 || !l.counts(u"やま").empty() || !st.counts().empty()) { printf("FAIL forget_recent restore %d\n", kawa); failures++; }
            l.hide(u"かわ", u"皮");
            if (!l.hidden(u"かわ", u"皮")) { printf("FAIL hide\n"); failures++; }
            forget_recent(d, 2000);
            if (l.hidden(u"かわ", u"皮")) { printf("FAIL forget_recent hide\n"); failures++; }
            auto u = l.record(u"かわ", u"川");
            l.restore({u});
            kawa = 0;
            for (auto& c : l.counts(u"かわ")) if (c.first == u"川") kawa = c.second;
            if (kawa != 4) { printf("FAIL learning restore %d\n", kawa); failures++; }
            // 確定した文は残さない (12/25)。前の版が残した C 行は、種類を指定して消せる・時間の指定でも消える
            l.note_commit(u"かわ", u"川", u"前の\t文\n");
            std::string rec;
            read_file(d / RECENT_FILE, rec);
            if (rec.find("\tC\t") != std::string::npos) { printf("FAIL note_commit writes\n"); failures++; }
            auto old_c = [&] { recent_add(d, {"C", to_utf8(u"かわ"), to_utf8(u"川"), ""}); };
            old_c();
            recent_drop(d, "C");
            read_file(d / RECENT_FILE, rec);
            if (rec.find("\tC\t") != std::string::npos) { printf("FAIL recent_drop\n"); failures++; }
            old_c();
            forget_recent(d, 2000, "LHSF");   // 変換の学習を消しても確定した文は残る
            read_file(d / RECENT_FILE, rec);
            if (rec.find("\tC\t") == std::string::npos) { printf("FAIL forget_recent kinds\n"); failures++; }
            forget_recent(d, 2000, "C");
            read_file(d / RECENT_FILE, rec);
            if (rec.find("\tC\t") != std::string::npos) { printf("FAIL forget_recent commit\n"); failures++; }
            // 記録だけ消す: 学習は残り、控えの行だけ無くなる
            old_c();
            const int cut = recent_cut(d, 0);
            read_file(d / RECENT_FILE, rec);
            if (cut < 1 || rec.find("\tC\t") != std::string::npos || l.counts(u"かわ").empty()) { printf("FAIL recent_cut %d\n", cut); failures++; }
            forget_all(d);
            if (!l.counts(u"かわ").empty() || std::filesystem::exists(d / RECENT_FILE)) { printf("FAIL forget_all\n"); failures++; }
            else printf("ok   forget recent learning\n");
        }
    }
    // ---- 期間を選んで学習を消すと、その期間に組み立てて覚えた未知語も消える (前は全期間のときだけ消えた)
    {
        const auto d = work / "forget_unknown";
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d, ec);
        const auto file = d / "unknown_words.json";
        auto unknown = [](const u16&, const u16&) { return false; };
        auto assemble = [&](const u16& r1, const u16& s1, const u16& r2, const u16& s2, const u16& typed_first = u16(), bool forget = false) {
            UnknownWordLearner w(file);
            if (!typed_first.empty()) w.note_abandoned_reading(typed_first);   // 変換せずに消した読み: 確度の印が付く
            w.observe(r1, s1, unknown);
            w.observe(r2, s2, unknown);
            w.end_run(unknown);
            if (!typed_first.empty() && !w.confirm_inferred()) { printf("FAIL forget unknown: no inferred reading\n"); failures++; }
            if (forget) w.forget(r1 + r2, s1 + s2);
            w.save();
        };
        assemble(u"ほし", u"星", u"ぐま", u"熊");
        std::string rec;
        read_file(d / RECENT_FILE, rec);
        write_file_atomic(d / RECENT_FILE, "1000" + rec.substr(std::min(rec.size(), rec.find('\t'))));   // 1 回目は前のこと
        assemble(u"ほし", u"星", u"ぐま", u"熊", u"ほしぐま");
        assemble(u"つき", u"月", u"うさ", u"兎");
        assemble(u"つき", u"月", u"うさ", u"兎");
        assemble(u"ゆき", u"雪", u"いぬ", u"犬", u16(), true);   // 途中で自分で消した語は戻らない
        const int before = UnknownWordLearner(file).count(u"ほしぐま", u"星熊");
        const int n = forget_recent(d, 2000);
        UnknownWordLearner w(file);
        const int old_word = w.count(u"ほしぐま", u"星熊"), new_word = w.count(u"つきうさ", u"月兎"), gone = w.count(u"ゆきいぬ", u"雪犬");
        read_file(d / RECENT_FILE, rec);
        if (before == 3 && n == 5 && old_word == 1 && !w.is_inferred(u"ほしぐま", u"星熊") && new_word == 0 && gone == 0 && rec.find(to_utf8(u"月兎")) == std::string::npos)
            printf("ok   forget_recent drops unknown words\n");
        else { printf("FAIL forget unknown: before %d n %d old %d inferred %d new %d gone %d\n", before, n, old_word, int(w.is_inferred(u"ほしぐま", u"星熊")), new_word, gone); failures++; }
        fs::remove_all(d, ec);
    }
    {   // 学習は読み 500 個を超えても消えない (以前は 500 で押し出されていた)・最後に選んだ日を覚えて、読み直しても残る
        Learning big(work / "learned_big.json");
        big.clear();
        for (int k = 0; k < 2; k++)   // top は 2 回以上選んだ表記だけ
            for (int i = 0; i < 1200; i++) big.record(u"よみ" + from_utf8(std::to_string(i)), u"読" + from_utf8(std::to_string(i)));
        Learning again(work / "learned_big.json");
        const bool kept = again.top(u"よみ0") == u"読0" && again.top(u"よみ1199") == u"読1199";
        const bool day = again.last_day(u"よみ0") == Learning::today();
        if (kept && day) printf("ok   learning keeps 1200 readings and the last day\n");
        else { printf("FAIL learning: kept %d day %d\n", int(kept), int(day)); failures++; }
        big.clear();
        // 消した表記は学習の枠を食わない・6 つ目の表記はいちばん少ないものと入れ替える
        for (int i = 0; i < 4; i++) big.hide(u"かい", u"消" + from_utf8(std::to_string(i)));
        for (int i = 0; i < 6; i++) big.record(u"かい", u"表" + from_utf8(std::to_string(i)));
        big.record(u"かい", u"表5");
        if (big.apply_order(u"かい", {u"表1", u"表5"})[0] == u"表5" && big.counts(u"かい").size() == 9) printf("ok   learning: hidden words do not take slots, 6th word replaces\n");
        else { printf("FAIL learning slots: top [%s]\n", u8(big.top(u"かい")).c_str()); failures++; }
        big.clear();
        // 壊れたファイルは別名で残す (空で上書きしない)
        {
            std::ofstream(work / "learned_broken.json") << "{ broken";
            Learning br(work / "learned_broken.json");
            br.record(u"てすと", u"テスト");
            bool kept = false;
            for (auto& f : std::filesystem::directory_iterator(work))
                kept |= f.path().filename().string().rfind("learned_broken.json.broken-", 0) == 0;
            if (kept) printf("ok   learning: broken file kept aside\n");
            else { printf("FAIL learning: broken file not kept\n"); failures++; }
            for (auto& f : std::filesystem::directory_iterator(work))
                if (f.path().filename().string().rfind("learned_broken.json", 0) == 0) std::filesystem::remove(f.path());
        }
    }
    Learning learning(work / "learned.json");
    UserDict dict(work / "userdict.json");
    Composer c(&conv, &learning, &dict);
    c.options.live_commit = false;   // リアルタイム確定は下でまとめて試す
    c.set_rephrase(&syn, &proof);

    // ---- 取り違えやすい同じ読みの語の表 (kkc_homophones.tsv、12/29 #109 の例文)
    {
        Homophones homo;
        {
            std::ifstream f(fs::path(argv[1]).parent_path() / "kkc_homophones.tsv", std::ios::binary);
            homo.load(std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()));
        }
        c.set_homophones(&homo);
        struct { const char* k; const char16_t* want; } t[] = {
            {"genkouwokouseisuru", u"原稿を校正する"},
            {"kouseimisugamitukatta", u"校正ミスが見つかった"},
            {"kizinokouseiwokimeru", u"記事の構成を決める"},
            {"genkouwosaikouseisita", u"原稿を再構成した"},
            {"kazokukouseiwooshietekudasai", u"家族構成を教えてください"},
            {"genkounokouseiwokangaeru", u"原稿の構成を考える"},
            {"genkouwoizisuru", u"現行を維持する"},
            {"genkounomamakeisaisuru", u"原稿のまま掲載する"},
            {"genkounosisutemunokouseiwokangaeru", u"現行のシステムの構成を考える"},
        };
        int bad = 0;
        for (auto& x : t) {
            keys(c, x.k);
            const u16 got = c.view().cands.empty() ? u16() : c.view().cands[0];
            if (got != x.want) { printf("     homophone %s: %s (want %s)\n", x.k, u8(got).c_str(), u8(x.want).c_str()); bad++; }
            keys(c, "{esc}{esc}{esc}");
            c.take_commit();
        }
        if (bad) { printf("FAIL homophones %d\n", bad); failures++; } else printf("ok   homophones %d\n", int(sizeof t / sizeof t[0]));
        c.set_homophones(nullptr);
    }
    // ---- 予測を増やしても インスト (ボーカル無しの曲) を塞がない・丸数字は 1 位にしない (12/28)
    {
        auto first_two = [&](const char* k, const char16_t* want) {
            keys(c, k);
            const View& v = c.view();
            int at = -1;
            for (size_t i = 0; i < v.cands.size(); i++) if (v.cands[i] == want) { at = int(i); break; }
            const u16 top = v.cands.empty() ? u16() : v.cands[0];
            printf("     %s: %s at %d (top %s)\n", k, u8(want).c_str(), at, u8(top).c_str());
            keys(c, "{esc}{esc}{esc}");
            c.take_commit();
            return std::make_pair(at, top);
        };
        auto a = first_two("insuto", u"インスト");
        if (a.first < 0 || a.first > 2) { printf("FAIL insuto kept\n"); failures++; } else printf("ok   insuto kept\n");
        auto b = first_two("maruiti{sp}", u"①");
        auto d = first_two("iti{sp}", u"①");
        if (b.first <= 0 || d.first == 0) { printf("FAIL circled not top\n"); failures++; } else printf("ok   circled not top\n");
    }
    // ---- 隠した語: 文の途中・文節の候補にも出さない (12/27 ブログの報告「愛はあるじゃないか」)
    {
        learning.hide_manual(u"あい", u"愛");
        auto any_ai = [&](const View& v) {
            if (v.text.find(u"愛は") != u16::npos) return true;
            for (auto& x : v.cands) if (x.find(u"愛は") != u16::npos) { printf("     hidden shown: %s\n", u8(x).c_str()); return true; }
            return false;
        };
        keys(c, "aihaarujanaika");
        const bool live_bad = any_ai(c.view());
        printf("     hidden live: %s\n", u8(c.view().text).c_str());
        keys(c, "{sp}");
        bool seg_bad = any_ai(c.view());
        keys(c, "{sp}");
        seg_bad = seg_bad || any_ai(c.view());
        printf("     hidden conv: %s\n", u8(c.view().text).c_str());
        if (live_bad || seg_bad) { printf("FAIL hidden in sentence (live %d conv %d)\n", live_bad, seg_bad); failures++; }
        else printf("ok   hidden in sentence\n");
        keys(c, "{esc}{esc}{esc}");
        c.take_commit();
        learning.unhide(u"あい", u"愛");
    }
    // ---- 校正: 打っている間の候補に直した文と理由 (1 位は変えない) 2026-11-28
    {
        keys(c, "senseigaossyarareta");
        const View& v = c.view();
        int at = -1;
        for (size_t i = 0; i < v.cands.size(); i++) if (v.cands[i] == u"先生がおっしゃった") at = int(i);
        printf("     proof live: top %s, fix at %d\n", v.cands.empty() ? "-" : u8(v.cands[0]).c_str(), at);
        if (at <= 0 || size_t(at) >= v.cand_notes.size() || v.cand_notes[size_t(at)] != u"二重敬語") { printf("FAIL proof live\n"); failures++; }
        else printf("ok   proof live\n");
        keys(c, "{esc}{esc}");
        c.take_commit();
    }
    // ---- 言い換え: 文節の候補の最後に、付属語を残して (宛先に → 送り先に)。選んでも学習しない
    {
        keys(c, "atesakini{sp}");
        const View& v = c.view();
        int at = -1;
        for (size_t i = 0; i < v.cands.size(); i++) if (v.cands[i] == u"送り先に") at = int(i);
        printf("     rephrase: %d cands, 送り先に at %d\n", int(v.cands.size()), at);
        if (at < 0 || size_t(at) >= v.cand_notes.size() || v.cand_notes[size_t(at)] != u"言い換え") { printf("FAIL rephrase\n"); failures++; }
        else {
            printf("ok   rephrase\n");
            c.select_candidate(at);
            keys(c, "{enter}");
            expect("rephrase commit", c.take_commit(), u"送り先に");
            if (learning.apply_order(u"あてさきに", {u"宛先に", u"送り先に"})[0] == u"送り先に") { printf("FAIL rephrase learned\n"); failures++; }
        }
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    // ---- 語の区切りと品詞 (文節の分け方を見る)
    for (const char16_t* r : {u"きょうはいいてんきですね", u"わたしはがくせいです", u"たべさせられなかった"}) {
        Conversion cv = conv.convert(u"", r, 3);
        printf("     words:");
        for (auto& w : cv.words) printf(" %s/%s(%d:%c,%d:%c)", u8(w.reading).c_str(), u8(w.surface).c_str(), w.lid,
                                        POS_CLASSES[w.lid], w.rid, POS_CLASSES[w.rid]);
        printf("\n");
    }

    {   // 1 位の区切りは辞書の語で: 同じ文になる経路のうち、1 字のかなに切れたもの (立て|る・こ|れ) を選ばない
        for (const auto& t : {std::pair<const char16_t*, const char16_t*>{u"りょこうのけいかくをたてる", u"旅行の|計画を|立てる|"}, {u"えぐいうまいこれ", u"えぐい|うまい|これ|"},
                              {u"たいちょうがわるいのでやすむ", u"体調が|悪いので|休む|"}}) {
            u16 got;
            for (auto& p : group_phrases(conv.convert(u"", t.first, 3).words)) got += p.surface + u"|";
            expect("phrases end at whole words", got, t.second);
        }
    }

    // ---- 予測: 言い切れる語 (サ変接続などの名詞・接尾で終わる語・連体詞) は出す。言いかけの形 (よろしけれ) と地名は出さないまま
    {
        auto check = [&](const u16& prefix, const u16& word, bool want) {
            const auto r = conv.complete(prefix, 8);
            const bool ok = (std::find(r.begin(), r.end(), word) != r.end()) == want;
            printf("%s complete %s: %s %s\n", ok ? "ok  " : "FAIL", u8(prefix).c_str(), u8(word).c_str(), want ? "in" : "not in");
            if (!ok) failures++;
        };
        check(u"いんすと", u"インストール", true);
        check(u"だうん", u"ダウンロード", true);
        check(u"いんたー", u"インターネット", true);
        check(u"べんき", u"勉強", true);
        check(u"じぶ", u"自分", true);
        check(u"じょうき", u"状況", true);
        check(u"きほんて", u"基本的", true);
        check(u"あんぜんせ", u"安全性", true);
        check(u"おおき", u"大きな", true);
        check(u"こうい", u"こういう", true);
        check(u"すまーと", u"スマートフォン", true);
        check(u"ほっかい", u"北海道", false);
        check(u"いんたー", u"IC", false);   // 接尾だけの項目 (東京IC)
        const auto inter = conv.complete(u"いんたー", 1);
        expect("complete いんたー: top", inter.empty() ? u"" : inter[0], u"インターネット");
        const auto fork = conv.complete(u"ふぉーく", 1);
        expect("complete ふぉーく: top", fork.empty() ? u"" : fork[0], u"フォークリフト");
        check(u"よろし", u"よろしけれ", false);
        check(u"ありが", u"ありがたかっ", false);
    }

    // ---- 1 打鍵ごとの重さ (打っている間の変換と予測)
    {
        auto ms_of = [](auto f) {
            auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 20; i++) f();
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / 20;
        };
        printf("     convert 8 kana %.1f ms, 16 kana %.1f ms, complete %.1f ms\n",
               ms_of([&] { conv.convert(u"今日は", u"いいてんきです", 10); }),
               ms_of([&] { conv.convert(u"今日は", u"いいてんきですねさんぽにいき", 10); }),
               ms_of([&] { conv.complete(u"いいてんき", 4); }));
    }

    // ---- 入力中の見せ方
    keys(c, "kyouha");
    expect("input text", c.view().text, u"きょうは");
    expect("typed strip kana", c.view().typed, u"きょうは");
    keys(c, "k");
    expect("pending romaji", c.view().text, u"きょうはk");
    expect("typed strip pending", c.view().typed, u"きょうはk");
    keys(c, "{bs}{esc}");
    expect("esc clears", c.view().text, u"");

    {   // 英数字の語・小数・桁区切りの途中では文節を分けない
        auto join = [](const std::vector<Word>& ws) { u16 s; for (auto& p : group_phrases(ws)) s += p.surface + u"|"; return s; };
        const Word s{u"s", u"s", 1851, 1851, true}, no{u"の", u"の", 433, 433}, three{u"3", u"3", 2044, 2044, true}, dot{u".", u".", 1851, 1851, true}, five{u"5", u"5", 2044, 2044, true};
        expect("latin word stays in one phrase", join({{u"うぃんどw", u"window", 1851, 1851}, s, no}), u"windowsの|");
        expect("latin word and digits stay in one phrase", join({{u"いp", u"ip", 1920, 1920}, {u"ほね", u"hone", 1851, 1851}, three, no}), u"iphone3の|");
        expect("decimal stays in one phrase", join({three, dot, five, {u"きろ", u"キロ", 2011, 2011}}), u"3.5キロ|");
        expect("period after a number still ends the phrase", join({three, dot, {u"はしる", u"走る", 837, 837}}), u"3.|走る|");
    }

    {   // ローマ字のまま打った英字の語の文節は、書き方の違いを候補に出す (読みだけの変換では出ない)
        Composer lc(&conv, nullptr, nullptr);
        lc.options.private_mode = true;
        lc.set_keep(32);   // 遅い機械で前の方が先に固定されないように
        keys(lc, "excelnofairuwohiraku{sp}");
        const auto cs = lc.view().cands;
        for (const char16_t* x : {u"Excelの", u"EXCELの"})
            if (std::find(cs.begin(), cs.end(), x) == cs.end()) { printf("FAIL latin phrase cands: no %s in [%s]\n", u8(x).c_str(), u8(segs_of(lc.view())).c_str()); failures++; }
            else printf("ok   latin phrase cands: %s\n", u8(x).c_str());
    }

    // ---- 変換と文節
    auto t0 = std::chrono::steady_clock::now();
    keys(c, "kyouhaiitenkidesune{sp}");
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("     convert took %.1f ms\n", ms);
    expect("convert", c.view().text, u"今日はいい天気ですね");
    printf("     phrases: %s\n", u8(segs_of(c.view())).c_str());
    keys(c, "{enter}");
    expect("commit", c.take_commit(), u"今日はいい天気ですね");

    {   // 付属語の付いた文節でも、候補を最後まで送ると、その読みの辞書の語が全部出る
        Composer lc(&conv, nullptr, nullptr);
        lc.options.private_mode = true;
        keys(lc, "akiraha{sp}");
        for (int i = 0; i < 40; i++) keys(lc, "{pgdn}");
        const auto& cs = lc.view().cands;
        for (const char16_t* x : {u"亮は", u"享は"})
            if (std::find(cs.begin(), cs.end(), x) == cs.end()) { printf("FAIL more cands: no %s in %zu\n", u8(x).c_str(), cs.size()); failures++; }
            else printf("ok   more cands: %s\n", u8(x).c_str());
    }

    keys(c, "watashihagakuseidesu{sp}");
    printf("     phrases: %s\n", u8(segs_of(c.view())).c_str());
    keys(c, "{right}{sp}");
    printf("     2nd phrase cands:");
    for (auto& x : c.view().cands) printf(" %s", u8(x).c_str());
    printf("\n");
    keys(c, "{esc}");
    expect("back to input", c.view().text, u"わたしはがくせいです");
    keys(c, "{esc}");

    {   // 伸び縮みさせて元の区切りに戻したら、表記も元に戻る (公園を|散歩する → 公演を|散歩する になっていた)
        Composer lc(&conv, nullptr, nullptr);
        lc.options.private_mode = true;
        keys(lc, "kouennwosannposuru{sp}");
        const u16 before = lc.view().text;
        keys(lc, "{S-left}{S-right}");
        expect("resize and back restores the text", lc.view().text, before);
    }
    // Shift+← で文節を縮める
    keys(c, "kaisyanidenwasuru{sp}");
    printf("     phrases: %s\n", u8(segs_of(c.view())).c_str());
    keys(c, "{S-left}");
    printf("     after S-left: %s\n", u8(segs_of(c.view())).c_str());
    keys(c, "{esc}{esc}");

    // ---- F6〜F10
    keys(c, "toukyou{f7}");
    expect("F7", c.view().text, u"トウキョウ");
    keys(c, "{f10}");
    expect("F10", c.view().text, u"toukyou");
    keys(c, "{f10}");
    expect("F10 again", c.view().text, u"TOUKYOU");
    keys(c, "{f10}");
    expect("F10 3rd", c.view().text, u"Toukyou");
    keys(c, "{f9}");
    expect("F9", c.view().text, u"ｔｏｕｋｙｏｕ");
    keys(c, "{f8}");
    expect("F8", c.view().text, u"ﾄｳｷｮｳ");
    keys(c, "{esc}{esc}");

    // ---- 無変換キーは押すたびに カタカナ → 半角カタカナ → ひらがな
    keys(c, "toukyou{muhenkan}");
    expect("muhenkan 1", c.view().text, u"トウキョウ");
    keys(c, "{muhenkan}");
    expect("muhenkan 2", c.view().text, u"ﾄｳｷｮｳ");
    keys(c, "{muhenkan}");
    expect("muhenkan 3", c.view().text, u"とうきょう");
    keys(c, "{esc}{esc}");

    // ---- 打っている間の候補と、↓ で選んで確定
    keys(c, "konnnichiha");
    printf("     live cands:");
    for (auto& x : c.view().cands) printf(" %s", u8(x).c_str());
    printf("\n");
    if (!c.view().cand_open) { printf("FAIL live cands not shown\n"); failures++; }
    keys(c, "{down}{enter}");
    expect("live select", c.take_commit(), u"こんにちは");

    // ---- 打っている間に気分の絵文字の提案は出さない (確定の後の予測で出す)
    for (const char* w : {"soresika", "hannkyouteii", "kyouhatukareta"}) {
        keys(c, w);
        printf("     mood %s:", w);
        bool mood = false;
        for (size_t i = 0; i < c.view().sugg.size(); i++) {
            printf(" [%s]", u8(c.view().sugg[i]).c_str());
            mood = mood || c.view().sugg_kinds[i] == 6;
        }
        printf("\n");
        if (mood) { printf("FAIL mood %s\n", w); failures++; }
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    // ---- 明らかな打ち間違いは直した形が 1 位 (よろしくおねぎあします)
    keys(c, "yorosikuonegiasimasu{sp}{enter}");
    expect("typo promoted", c.take_commit(), u"よろしくお願いします");
    {   // ライブ変換で直したときは、直した所に印 (SpanKind::Corrected)
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.live_display = true;
        keys(s, "yorosikuonegiasimasu");
        u16 marked;
        for (auto& sp : s.view().spans)
            if (sp.kind == SpanKind::Corrected) marked = s.view().text.substr(size_t(sp.start), size_t(sp.len));
        printf("     live: %s  corrected: [%s]\n", u8(s.view().text).c_str(), u8(marked).c_str());
        if (marked.empty()) { printf("FAIL live typo correction not marked\n"); failures++; }
        keys(s, "{esc}");
    }

    {   // 長い文の打ち直し: 固定した前の方の分を作らなくても、直しの読みは並びまで同じ
        std::string t;
        for (int i = 0; i < 12; i++) t += "kyouhaasakaraamegahutteirunodekaigihatyuusidesu";
        for (const std::string& k : {t, t + "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", t + "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnna"}) {
            std::vector<std::string> units;
            units_from_keys(from_utf8(k), units);
            std::vector<u16> orig, full, part;
            for (auto& u : units) orig.push_back(qwerty_layout().unit_text(u));
            Romaji rom;
            const u16 all = decode_unit_texts(orig, true, rom);
            const size_t off = all.size() - 5;
            alt_readings(orig, qwerty_layout().typo_variants(units), true, rom, all, off, full);
            size_t kana = 0;
            const size_t cut = settled_units(orig, rom, off, kana), n = units.size();
            units.erase(units.begin(), units.begin() + long(cut));
            orig.erase(orig.begin(), orig.begin() + long(cut));
            const auto alts = qwerty_layout().typo_variants(units);
            alt_readings(orig, alts, true, rom, all.substr(kana), off - kana, part);
            const bool few = k != t || n - cut <= 60;   // 同じ字の繰り返しのときは除かない
            printf("%s long text alternatives: %zu readings, %zu of %zu keys\n", part == full && !full.empty() && few ? "ok  " : "FAIL", full.size(), n - cut, n);
            if (part != full || full.empty() || !few) failures++;
        }
    }

    {   // キー配列の打ち間違いの直し (2026-11-15): 物理キーの 1 打を直した並びを、同じ配列で読みに直して変換に渡す。
        // Dvorak で隣の物理キーを打った (ふつうのローマ字の直しは QWERTY の隣を見るので直せない)
        fs::path ldir = fs::path(argv[1]).parent_path() / ".." / ".." / ".." / ".." / ".." / "desktop" / "layouts";
        auto load_layout = [&](const char* name) {
            const std::string t = layout_text(ldir, name);
            Layout x;
            if (!x.load(t)) { printf("FAIL %s load\n", name); failures++; }
            return x;
        };
        auto run = [&](Layout& lay, const char* typed, bool fix, double* ms) -> u16 {
            std::map<char16_t, std::string> phys;   // 出る字 → 物理キー
            for (const char* row : {"qwertyuiop[]", "asdfghjkl;'", "zxcvbnm,./"})
                for (const char* p = row; *p; p++) {
                    const u16 x = lay.unit_text(std::string(1, *p));
                    if (x.size() == 1 && !phys.count(x[0])) phys[x[0]] = std::string(1, *p);
                }
            Composer s(&conv, &learning, &dict);
            s.options.private_mode = true;
            std::vector<std::string> units;
            double spent = 0;
            if (fix)
                s.layout_typo = [&](Composer::LayoutTypo& lt) {
                    auto t0 = std::chrono::steady_clock::now();
                    lt.letters = true;
                    lt.orig.clear();
                    for (auto& u : units) lt.orig.push_back(lay.unit_text(u));
                    lt.alts = lay.typo_variants(units);
                    spent += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    return true;
                };
            uint64_t now = 0;
            const u16 typed16 = from_utf8(typed);
            for (char16_t ch : typed16) {
                const std::string k = phys[ch];
                for (auto& o : lay.down(k, false, now)) {
                    if (!o.unit.empty()) units.push_back(o.unit);
                    for (char16_t c2 : o.text) {
                        KeyEvent ev;
                        ev.key = Key::Char;
                        ev.ch = c2;
                        s.press(ev);
                    }
                }
                lay.up(k, now + 5);
                now += 100;
            }
            keys(s, "{sp}{enter}");
            if (ms) *ms = spent;
            return s.take_commit();
        };
        {   // かな入力の数字の段・端のキーも隣として直す (JIS かなの ぬ = 1 の隣は ふ = 2・た = q。ろ = ro の隣は め = /)
            Layout jk = load_layout("jis_kana.tsv");
            auto has = [](const std::vector<std::string>& v, const char* k) { return std::find(v.begin(), v.end(), k) != v.end(); };
            const auto a1 = jk.unit_alts("1"), aro = jk.unit_alts("ro");
            expect("kana typo 1 next 2", has(a1, "2") && has(a1, "q") ? u"ok" : u"ng", u"ok");
            expect("kana typo ro next /", has(aro, "/") ? u"ok" : u"ng", u"ok");
            const auto aq = qwerty_layout().unit_alts("q");   // ローマ字では数字に直さない
            expect("romaji typo q not 1", !has(aq, "1") && has(aq, "w") ? u"ok" : u"ng", u"ok");
        }
        {   // ほかの配列ソフトの配列定義ファイルを読む (2027-01-01)
            auto conv = [&](const char* name, const std::string& text, const char* key, const char* want) {
                LayoutImport r;
                std::string err;
                Layout x;
                const bool ok = import_layout(text, "t", r, err) && x.load(r.tsv);
                std::string got;
                if (ok) {
                    const std::string k = std::string("\n") + key + "\t";
                    const size_t i = ("\n" + r.tsv).find(k);
                    if (i != std::string::npos) got = r.tsv.substr(i - 1 + k.size(), r.tsv.find('\n', i - 1 + k.size()) - (i - 1 + k.size()));
                }
                expect(name, from_utf8(got), from_utf8(want));
            };
            const std::string yab =
                "[配列]\n名称=テスト\n[ローマ字シフト無し]\n１,２,３,４,５,６,７,８,９,０,無,無,無\n"
                "ｋａ,と, 1,こ,'「」'左,つ,ん,い,か,り,－,無\n後,し,て,け,せ,は,と,き,い,ん,無,無\n す,を,に,な,さ,っ,る,の,も,［］入左,無\n"
                "<k>\n無,無,無,無,無,無,無,無,無,無,無,無,無\nふぁ,ご\n"
                "[ローマ字１プリフィックスシフト]\n無,無,無,無,無,無,無,無,無,無,無,無,無\nぁ,ゃ,ね\n"
                "[ローマ字左親指シフト]\n無,無,無,無,無,無,無,無,無,無,無,無,無\nを,あ,濁\n";
            conv("import yab romaji", yab, "q", "か");
            conv("import yab prefix key", yab, "e", "{p1}");
            conv("import yab prefix", yab, "p1>w", "ゃ");
            conv("import yab thumb", yab, "lthumb+e", "゛");
            conv("import yab chord", yab, "k+w", "ご");
            conv("import yab quoted+cmd", yab, "t", "「」{left}");
            conv("import yab text+cmd", yab, "/", "［］{enter}{left}");
            conv("import yab bs", yab, "a", "{bs}");
            const std::string dj =
                "同時に打鍵する配列\n/* 単打 */\n[\n１|２|３|４|５|６|７|８|９|０|ー|＾|￥|\nー|に|は|、|ち|ぐ|ば|こ|が|ひ|げ|「|\n"
                "の|と|か|ん|っ|く|う|い|し|な|{BS}|」|\n]\n/* [K] */\n-25[\nぁ|ぃ|ぅ|ぇ|ぉ| | | | | | | | |\nふぁ|ご|\n]\n"
                "-muhenkan[\n | | | | | | | | | | | | |\nぁ|え|\n]\n";
            conv("import dvorakj single", dj, "w", "に");
            conv("import dvorakj cmd", dj, "'", "{bs}");
            conv("import dvorakj chord", dj, "k+w", "ご");
            conv("import dvorakj thumb", dj, "lthumb+w", "え");
            conv("import google romaji", "a\tあ\nka\tか\ntt\tっ\tt\n", "ka", "か");
            LayoutImport r;
            std::string err;
            expect("import dvorakj sequential rejected", import_layout("順に打鍵する配列\n[\na|b|\n]\n", "t", r, err) ? u"ng" : u"ok", u"ok");
        }
        Layout dv = load_layout("dvorak.tsv");
        for (const char* typed : {"yorosikuonedaisimasu", "yorosdkuonegaisimasu"}) {   // g (QWERTY の u) の隣の h (d)・i (g) の隣の d (h)
            double ms = 0;
            const u16 off = run(dv, typed, false, nullptr), on = run(dv, typed, true, &ms);
            printf("     dvorak typo %s: off %s / on %s (%.1f ms)\n", typed, u8(off).c_str(), u8(on).c_str(), ms);
            expect("dvorak 物理キーの打ち間違い", on, u"よろしくお願いします");
        }
        expect("dvorak 打ち間違いの無い文は同じ", run(dv, "yorosikuonegaisimasu", true, nullptr), run(dv, "yorosikuonegaisimasu", false, nullptr));
    }

    // ---- 提案 (日付など): 候補と交互に ✦ を付けて混ぜる (2 位の後ろから)。Shift+Enter で 1 つ目を確定
    keys(c, "kyou");
    u16 first_sugg;
    printf("     cands:");
    for (auto& x : c.view().cands) {
        printf(" [%s]", u8(x).c_str());
        (void)x;
    }
    printf("\n");
    for (size_t i = 0; i < c.view().cand_notes.size(); i++) if (first_sugg.empty() && c.view().cand_notes[i] == u"日付") first_sugg = c.view().cands[i];
    if (first_sugg.empty() || c.view().cands.size() < 3 || c.view().cands[2] != first_sugg) {
        printf("FAIL no suggestion after top for kyou\n");
        failures++;
    }
    keys(c, "{S-enter}");
    expect("suggestion commit", c.take_commit(), first_sugg);

    // ---- ↓ で候補に入って、3 つ目 (提案) を Enter で確定
    keys(c, "kyou{down}{down}{down}{enter}");
    expect("suggestion via cands", c.take_commit(), first_sugg);

    // ---- 候補の続き: 最後のページまで進むと読み足す (30 件で切れない)
    keys(c, "kou{sp}");
    for (int i = 0; i < 6; i++) keys(c, "{pgdn}");
    printf("     kou cands after paging: %d\n", int(c.view().cands.size()));
    if (c.view().cands.size() <= 31) { printf("FAIL no more candidates loaded\n"); failures++; }
    keys(c, "{esc}{esc}");

    // ---- 変換したらすぐ候補の窓が出る
    keys(c, "kawa{sp}");
    if (!c.view().cand_open) { printf("FAIL cands not open after convert\n"); failures++; }
    keys(c, "{esc}{esc}");

    // ---- 長い入力の前の方の固定 (保留): 入力欄には確定せず、変換した形で入力中の頭に見せる。空白で頭の文節になる
    c.options.live_commit = true;
    c.set_keep(8);   // 速さを測らずに、スマホ版と同じ 8 字で
    keys(c, "kyouhaiitenkidesunesanponiikitaikedoamegafurisoudesu");
    u16 held = c.take_commit();
    printf("     hold: committed [%s] composing [%s]\n", u8(held).c_str(), u8(c.view().text).c_str());
    if (!held.empty()) { printf("FAIL hold committed to the field\n"); failures++; }
    bool conv_head = !c.view().spans.empty() && c.view().spans[0].kind == SpanKind::Converted;
    if (!conv_head) { printf("FAIL hold head not shown converted\n"); failures++; }
    keys(c, "{sp}");
    printf("     hold -> segments: [%s] (%d spans)\n", u8(c.view().text).c_str(), int(c.view().spans.size()));
    if (c.view().spans.size() < 3) { printf("FAIL hold segments too few\n"); failures++; }
    keys(c, "{enter}");
    u16 all = c.take_commit();
    printf("     hold commit: %s\n", u8(all).c_str());
    if (all.size() < 15) { printf("FAIL hold commit lost the head\n"); failures++; }
    expect("hold commit keeps the whole reading", c.undoable().second, u"きょうはいいてんきですねさんぽにいきたいけどあめがふりそうです");
    // 固定は語の切れ目で少しずつ進むが、文節は付属語の手前で切れない (台風|が|築いて|いる)
    keys(c, "asitanokaiginosiryouwozyunnbisuruhituyougaarimasu{sp}");
    expect("hold: phrases keep their particles", segs_of(c.view()), u"[明日の]|会議の資料を|準備する|必要が|あります");
    keys(c, "{esc}{esc}{esc}");
    c.take_commit();
    // 読みを消し切って固定した文だけになっても、空白で文を失わない
    keys(c, "kyouhaiitenkidesunesanponiikitaikedoamegafurisoudesu{bs}{bs}{bs}{bs}{bs}{bs}{bs}{bs}{sp}");
    if (c.view().text.empty()) { printf("FAIL space with only the held part\n"); failures++; }
    keys(c, "{esc}{esc}{esc}");
    c.take_commit();
    // 固定した所を Backspace で消すと読みに戻る
    keys(c, "kyouhaiitenkidesunesanponiikitaikedoamegafurisoudesu{home}{end}");
    u16 v1 = c.view().text;
    keys(c, "{esc}");
    if (!c.take_commit().empty()) { printf("FAIL esc after hold committed\n"); failures++; }
    printf("     hold home/end: [%s]\n", u8(v1).c_str());

    // ---- ライブ変換: 入力中の文字を、空白を押す前から変換して見せ、Enter でそのまま確定する
    c.options.live_commit = false;
    c.options.live_display = true;
    keys(c, "kyouhaiitenki");
    printf("     live display: [%s]\n", u8(c.view().text).c_str());
    if (c.view().text == u"きょうはいいてんき") { printf("FAIL live display shows kana\n"); failures++; }
    u16 shown = c.view().text;
    keys(c, "{enter}");
    expect("live display enter commits what is shown", c.take_commit(), shown);
    {   // 句読点を打っても、その前の見えていた変換は変わらない (後ろを打ち続けても)
        int changed = 0;
        for (const char* s : {"kishaninoru", "sikounohansyou", "syuusyokunoki", "kyouhaameda", "kanojohakaetta"}) {
            keys(c, s);
            const u16 before = c.view().text;
            keys(c, ",soreha.");
            const u16 after = c.view().text;
            if (after.compare(0, before.size(), before) != 0) { printf("     punct changed: [%s] -> [%s]\n", u8(before).c_str(), u8(after).c_str()); changed++; }
            keys(c, "{esc}{esc}{esc}");
            c.take_commit();
        }
        if (changed) { printf("FAIL punct changed the live text %d\n", changed); failures++; }
    }
    keys(c, "yorosikuone{down}{enter}");   // 決まり文句は読みが打った字と違うので、打った読みでは覚えない
    expect("phrase committed", c.take_commit(), u"よろしくお願いします");
    if (!learning.counts(u"よろしくおね").empty()) { printf("FAIL phrase learned under the typed reading\n"); failures++; }
    keys(c, "kyouhaiiten{left}{enter}");   // 読みの途中にカーソルを動かしたら、かなで見せてかなで確定
    expect("live display falls back to kana mid-reading", c.take_commit(), u"きょうはいいてん");
    keys(c, "kyouhaiitenki");   // 英語入力に切り替えた (finish): 見えている変換のまま確定する
    shown = c.view().text;
    c.finish();
    expect("live display finish commits what is shown", c.take_commit(), shown);
    c.options.live_wait = true;   // 遅延: 打っている間は変換せず、手が止まったら変換する
    keys(c, "kyouhaiitenki");
    expect("live wait shows kana until flush", c.view().text, u"きょうはいいてんき");
    if (!c.live_waiting() || !c.flush_live()) { printf("FAIL live wait flush\n"); failures++; }
    shown = c.view().text;
    if (shown == u"きょうはいいてんき") { printf("FAIL live wait flush shows kana\n"); failures++; }
    keys(c, "desu");
    expect("live wait keeps the converted part", c.view().text, shown + u"です");
    keys(c, "{enter}");
    u16 waited = c.take_commit();
    if (waited == shown + u"です" || waited.find(u"きょう") != u16::npos) printf("     live wait enter: [%s]\n", u8(waited).c_str());
    if (c.live_waiting()) { printf("FAIL live wait pending after enter\n"); failures++; }
    keys(c, "kyouhaii{bs}");
    if (c.live_waiting()) { printf("FAIL live wait pending after backspace\n"); failures++; }
    keys(c, "{esc}");
    c.take_commit();
    c.options.live_wait = false;
    {   // かなのままの表記も学習する: 選んだ回数が多ければ漢字の学習に勝つ
        std::filesystem::remove(work / "learned_kana.json");   // 前回の試験の回数を持ち越さない
        Learning l(work / "learned_kana.json");
        l.record(u"した", u"下");
        expect("kana learn: kanji first", l.top(u"した"), u"下");
        auto has_mark = [&] {
            for (auto& m : l.marks()) if (m.first == u"下") return true;
            return false;
        };
        if (!has_mark()) { printf("FAIL kana learn: mark missing\n"); failures++; }
        l.record(u"した", u"した");
        if (has_mark()) { printf("FAIL kana learn: mark stays at a tie\n"); failures++; }
        l.record(u"した", u"した");
        expect("kana learn: kana wins", l.top(u"した"), u"した");
        l.record(u"ため", u"溜め");
        l.record(u"はし", u"橋");
        l.record(u"はし", u"はし");
        l.record(u"はし", u"はし");
        l.record(u"はし", u"はし");
        l.record(u"あいうえおかき", u"亜");
        int lifted = l.release_kana([](const u16& r) { return r != u"みず"; });
        if (lifted != 1) { printf("FAIL lift kana count %d\n", lifted); failures++; }
        expect("release kana: AI decides", l.top(u"ため"), u16());
        expect("release kana: long reading stays", l.top(u"あいうえおかき"), u"亜");
        l.record(u"ため", u"溜め");
        expect("release kana: one pick restores", l.top(u"ため"), u"溜め");
        std::filesystem::remove(work / "learned_live.json");
        Learning ll(work / "learned_live.json");
        ll.record(u"した", u"下");
        Composer lc(&conv, &ll, &dict);
        lc.options.live_display = true;
        keys(lc, "benkyouwoshita{enter}");
        lc.take_commit();
        int votes = 0;
        for (auto& x : ll.counts(u"した")) if (x.first == u"した") votes = x.second;
        if (votes != 1) { printf("FAIL live vote in a sentence %d\n", votes); failures++; }
        // ライブ変換の 1 位にも語の置き換えが効く。文脈が同じときだけ
        std::filesystem::remove(work / "learned_lc.json");
        Learning lw(work / "learned_lc.json");
        lw.record(u"した", u"下", 2, u"勉強を");
        Composer lw_c(&conv, &lw, &dict);
        lw_c.options.live_display = true;
        keys(lw_c, "benkyouwoshita{enter}");
        expect("live: learned word in the same context", lw_c.take_commit(), u"勉強を下");
        lw_c.set_context_provider([] { return u16(); });
        keys(lw_c, "sakanawoshita{enter}");
        const u16 other = lw_c.take_commit();
        if (other.find(u"下") != u16::npos) { printf("FAIL live: other context changed %s\n", u8(other).c_str()); failures++; }
    }
    {   // 回数の単位の印: 古い版が読みの項目として書き戻しても 2 倍にならない
        auto p = work / "learned_w.json";
        auto written = [&](const char* text) { std::ofstream(p, std::ios::binary | std::ios::trunc) << text; };
        auto count = [&]() {
            Learning a(p);
            auto v = a.counts(u"あ");
            return v.empty() ? 0 : v[0].second;
        };
        written(u8R"({"あ":{"亜":4},"@w":{"@w":2}})");
        if (count() != 4) { printf("FAIL weight marker as entry\n"); failures++; }
        written(u8R"({"@w":2,"あ":{"亜":4}})");
        if (count() != 4) { printf("FAIL weight marker as number\n"); failures++; }
        written(u8R"({"あ":{"亜":4}})");
        if (count() != 8) { printf("FAIL old counts not doubled\n"); failures++; }
        {
            Learning a(p);
            a.record(u"あ", u"亜");
        }
        if (count() != 10) { printf("FAIL weight marker after save\n"); failures++; }
    }
    {   // 文の流れ: お疲れ様です -> 。 -> 本日の進捗報告です。 (2 回あった流れ)
        SentenceFlow f;
        for (int i = 0; i < 2; i++) { f.feed(u"お疲れ様です。本日の進捗報告です。"); f.boundary(); }
        f.feed(u"お疲れ様です");
        auto p = f.predict();
        expect("flow: punct after clause", p.empty() ? u16() : p[0], u"。");
        c.flow = &f;
        keys(c, ".{enter}");
        c.take_commit();
        const auto& post = c.view().post;
        expect("flow: next clause after punct", post.empty() ? u16() : post[0], u"本日の進捗報告です。");
        keys(c, "{tab}");
        expect("flow: tab inserts it", c.take_commit(), u"本日の進捗報告です。");
        c.flow = nullptr;
    }
    {   // 。。。 は三点リーダーの形も候補に
        keys(c, "soredesu...{sp}");
        const auto& cs = c.view().cands;
        bool ell = false;
        for (const auto& x : cs) ell = ell || x.find(u"…") != u16::npos;
        printf("     ellipsis cands:");
        for (size_t i = 0; i < cs.size() && i < 4; i++) printf(" [%s]", u8(cs[i]).c_str());
        printf("\n");
        if (!ell) { printf("FAIL no ellipsis candidate\n"); failures++; }
        keys(c, "{esc}{esc}");
        c.take_commit();
    }
    for (auto [k, want] : {std::pair{",", u"，"}, std::pair{".", u"．"}, std::pair{"/", u"／"}, std::pair{"\\", u"\\"}, std::pair{"!", u"!"},
                                   std::pair{"~", u"〜"}, std::pair{"*", u"×"},std::pair{"(", u"「"}}) {   // 、。・ は仲間の記号も候補に
        keys(c, std::string(k) + "{sp}");
        const auto& cs = c.view().cands;
        printf("     mark cands %s:", k);
        for (size_t i = 0; i < cs.size() && i < 4; i++) printf(" [%s]", u8(cs[i]).c_str());
        printf("\n");
        if (std::find(cs.begin(), cs.end(), u16(want)) == cs.end()) { printf("FAIL no mark candidate %s\n", k); failures++; }
        keys(c, "{esc}{esc}");
        c.take_commit();
    }
    c.options.live_display = false;

    // ---- 打ち間違いを消して子音だけが残ったとき、続けて打った字とつながる
    keys(c, "ps{bs}a{enter}");
    expect("typo p+a", c.take_commit(), u"ぱ");
    keys(c, "kx{bs}ya{enter}");
    expect("typo k+ya", c.take_commit(), u"きゃ");
    keys(c, "kitx{bs}te{enter}");
    expect("typo t+te", c.take_commit(), u"きって");
    keys(c, "tq{bs}su{enter}");
    expect("typo t+su", c.take_commit(), u"つ");
    // ---- 打ちかけが無ければ Backspace はかなを 1 字消す (か を消して k が残らない)
    keys(c, "kaki{bs}{enter}");
    expect("bs kana", c.take_commit(), u"か");
    keys(c, "kanji{bs}{enter}");
    expect("bs after n", c.take_commit(), u"かん");
    keys(c, "itta{bs}{enter}");
    expect("bs after sokuon", c.take_commit(), u"いっ");
    keys(c, "kanji{bs}ji{enter}");
    expect("bs then type", c.take_commit(), u"かんじ");
    keys(c, "ka{bs}ki{enter}");
    expect("bs to empty", c.take_commit(), u"き");

    // ---- 英字・数字・記号
    c.options.caps_alpha = true;   // 既定はオフ (2026-11-11)。オンの動きを確かめる
    keys(c, "Google{enter}");
    expect("uppercase run", c.take_commit(), u"Google");
    c.options.caps_alpha = false;
    keys(c, "03-1234{enter}");
    expect("digits", c.take_commit(), u"03-1234");
    keys(c, "hai,sou.{enter}");
    expect("punct", c.take_commit(), u"はい、そう。");
    keys(c, "{sp}");
    expect("idle space", c.take_commit(), u"　");

    // ---- 変換中に次を打つと確定してから
    {   // 確定した文は既定では残さない
        std::error_code ec;
        std::filesystem::remove(work / RECENT_FILE, ec);
        keys(c, "neko{sp}{enter}");
        c.take_commit();
        std::string rec;
        read_file(work / RECENT_FILE, rec);
        if (rec.find("\tC\t") != std::string::npos) { printf("FAIL learn_log default\n"); failures++; }
        c.options.learn_log = true;
        keys(c, "neko{sp}{enter}");
        c.take_commit();
        read_file(work / RECENT_FILE, rec);
        if (rec.find("\tC\t") != std::string::npos) { printf("FAIL learn_log on writes\n"); failures++; }   // 12/25 から同意しても残さない
        c.options.secure_field = true;
        const size_t was = rec.size();
        keys(c, "neko{sp}{enter}");
        c.take_commit();
        read_file(work / RECENT_FILE, rec);
        if (rec.size() != was) { printf("FAIL learn_log secure\n"); failures++; }
        c.options.learn_log = false;
        c.options.secure_field = false;
    }
    // 変換中に打つと、その時の 1 位を確定してから次へ (1 位が 猫 か ねこ かはモデルと左の文脈次第。
    // 前のテストのかなの切れ端が左の文脈に残るので、S9 は ねこ を選ぶ。2026-11-18)
    keys(c, "neko{sp}");
    const u16 neko_top = c.view().text;
    keys(c, "ga");
    expect("type after convert", c.take_commit(), neko_top);
    if (neko_top != u"猫" && neko_top != u"ねこ") { printf("FAIL neko top [%s]\n", u8(neko_top).c_str()); failures++; }
    expect("new input", c.view().text, u"が");
    keys(c, "{esc}");

    // ---- 学習: 選び直した文節を覚える (前の文の文脈で 1 位が変わらないよう、毎回文脈を消す)
    c.reset_history();
    keys(c, "kawa{sp}");
    u16 first = c.view().text;
    keys(c, "{sp}");
    u16 second = c.view().text;
    keys(c, "{enter}");
    c.take_commit();
    // 手で 1 度選び直すと 2 回分で先頭へ (2026-10-30)
    c.reset_history();
    keys(c, "kawa{sp}");
    expect("learned once: chosen one goes first", c.view().text, second);
    printf("     (first was %s)\n", u8(first).c_str());
    keys(c, "{esc}{esc}");
    {   // 手で選ぶと 2 回分。選び直さずに確定すると 1 回分足し、回数の多い方が先頭 (2026-10-30)
        Learning l(work / "learned_once.json");
        l.clear();
        l.record(u"かわ", u"革");
        auto b = l.apply_order(u"かわ", {u"川", u"皮", u"革"});
        expect("learned once: chosen goes first", b[0], u"革");
        expect("learned once: top()", l.top(u"かわ"), u"革");
        l.confirm(u"かわ", u"川");
        l.confirm(u"かわ", u"川");
        l.confirm(u"かわ", u"川");
        b = l.apply_order(u"かわ", {u"川", u"皮", u"革"});
        expect("learned: confirmed takes it back", b[0], u"川");
        l.confirm(u"やま", u"山");
        if (!l.counts(u"やま").empty()) { printf("FAIL confirm unlearned reading\n"); failures++; }
        // 前の版のファイルの回数は手で選んだ回数なので 2 倍に
        { std::ofstream f(work / "learned_v1.json", std::ios::binary); f << "{\"" << to_utf8(u"かわ") << "\":{\"" << to_utf8(u"革") << "\":1}}"; }
        Learning v1(work / "learned_v1.json");
        expect("learned: old file", v1.counts(u"かわ")[0].second == 2 ? u16(u"2") : u16(u"?"), u"2");
        expect("learned: old file has no context", v1.top(u"かわ"), u16());
        // 語の学習は文脈ごと: 同じ文脈なら手で 1 回、別の文脈は手で 3 回で、その文脈に反対の票が無いときだけ
        Learning lc(work / "learned_ctx.json");
        lc.clear();
        lc.record(u"とった", u"撮った", 2, u"写真を");
        expect("context: same", lc.top(u"とった", u"古い写真を"), u"撮った");
        expect("context: other", lc.top(u"とった", u"メモを"), u16());
        lc.record(u"とった", u"撮った", 2, u"景色を");
        auto undone = lc.record(u"とった", u"撮った", 2, u"動画を");
        expect("context: three picks spread", lc.top(u"とった", u"メモを"), u"撮った");
        lc.restore({undone});
        expect("context: undo", lc.top(u"とった", u"メモを"), u16());
        lc.record(u"とった", u"撮った", 2, u"景色を");
        lc.confirm(u"とった", u"取った", u"メモを");
        expect("context: vote against", lc.top(u"とった", u"メモを"), u16());
        expect("context: other place stays", lc.top(u"とった", u"人物を"), u"撮った");
        Learning lc2(work / "learned_ctx.json");
        expect("context: saved", lc2.top(u"とった", u"写真を"), u"撮った");
        lc2.forget(u"とった", u"撮った");
        expect("context: forget", lc2.top(u"とった", u"写真を"), u16());
        {   // 確定の取り消しで、押し出した古い文脈の票と上書きした品詞も戻る (Muse 依頼 19 の A・B。2026-11-13)
            Learning lu(work / "learned_undo.json");
            lu.clear();
            const char16_t* lefts[] = {u"あい", u"かき", u"さし", u"たち", u"なに", u"はひ", u"まみ", u"やゆ"};
            for (auto l : lefts) lu.record(u"きごう", u"記号", 2, l, 5);
            auto slurp = [&] { std::ifstream f(work / "learned_undo.json", std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), {}); };
            const std::string before = slurp();
            auto u = lu.record(u"きごう", u"記号", 2, u"らり", 9);   // 9 個目の文脈で「あい」が押し出され、品詞は 9 に
            expect("undo: pos overwritten", lu.lid_of(u"きごう", u"記号") == 9 ? u16(u"9") : u16(u"?"), u"9");
            lu.restore({u});
            expect("undo: pos back", lu.lid_of(u"きごう", u"記号") == 5 ? u16(u"5") : u16(u"?"), u"5");
            expect("undo: file back (old context kept)", slurp() == before ? u16(u"same") : u16(u"differs"), u"same");
        }
        {   // 用途の違う表記を両方選ぶ短い読み (か/化): 初めての文脈では取り合わずモデルに任せ、選んだ文脈ではそれぞれ (2026-11-06)
            Learning lk(work / "learned_ka.json");
            lk.clear();
            for (const char16_t* left : {u"行く", u"本当", u"そう"}) lk.record(u"か", u"か", 2, left);
            for (const char16_t* left : {u"自動", u"電子", u"映画"}) lk.record(u"か", u"化", 2, left);
            lk.record(u"か", u"化", 2, u"高齢");
            expect("shared reading: new context", lk.top(u"か", u"できる"), u16());
            expect("shared reading: its context (か)", lk.top(u"か", u"本当"), u"か");
            expect("shared reading: its context (化)", lk.top(u"か", u"電子"), u"化");
            lk.record(u"かわ", u"革", 2, u"牛");
            lk.record(u"かわ", u"革", 2, u"本");
            bool ka = false, kawa = false;
            for (auto& st : lk.strong(4)) { ka |= st.reading == u"か"; kawa |= st.reading == u"かわ" && st.surface == u"革"; }
            if (!ka && kawa) printf("ok   shared reading: not strong\n");
            else { printf("FAIL shared reading strong: ka %d kawa %d\n", int(ka), int(kawa)); failures++; }
        }
        {   // 時間を指定して消すと文脈の票も戻る
            auto d = work / "ctx_recent";
            std::filesystem::remove_all(d);
            std::filesystem::create_directories(d);
            {
                Learning a(d / L"learned.json");
                for (int i = 0; i < 3; i++) a.record(u"かみ", u"紙", 2, u"白い");
            }
            forget_recent(d, 0);
            Learning a(d / L"learned.json");
            a.record(u"かみ", u"神", 2, u"白い");
            expect("context: forget_recent drops votes", a.top(u"かみ", u"白い"), u"神");
        }
        {   // 枠から押し出した表記・消した表記の票は残らない。取り消すと押し出した表記が戻る
            std::filesystem::remove(work / "learned_ev.json");
            Learning a(work / "learned_ev.json");
            a.record(u"かい", u"表1", 2, u"右の");
            for (int i = 2; i <= 5; i++) a.record(u"かい", u"表" + u16(1, char16_t(u'0' + i)), 4, u"左の");
            Learning::Undo u = a.record(u"かい", u"表6", 4, u"下の");
            bool gone = true;
            for (auto& c : a.counts(u"かい")) if (c.first == u"表1") gone = false;
            if (!gone) { printf("FAIL evict\n"); failures++; }
            a.record(u"かい", u"表2", 2, u"右の");
            expect("context: evicted votes dropped", a.top(u"かい", u"右の"), u"表2");
            a.record(u"かい", u"表3", 4, u"右の");
            a.hide(u"かい", u"表3");
            expect("context: hidden votes dropped", a.top(u"かい", u"右の"), u"表2");
            std::filesystem::remove(work / "learned_ev2.json");
            Learning b(work / "learned_ev2.json");
            for (int i = 1; i <= 5; i++) b.record(u"かい", u"表" + u16(1, char16_t(u'0' + i)), 4);
            Learning::Undo v = b.record(u"かい", u"表6", 4);
            b.restore({v});
            int n = 0;
            for (auto& c : b.counts(u"かい")) n += c.second > 0;
            if (n != 5 || v.evicted.empty()) { printf("FAIL evict undo %d\n", n); failures++; }
            (void)u;
        }
        {   // 押し出しで、消した候補 (回数 -1) と、読みに関係なく隠す表記の行 (読みが空) は残す・位置の詰めも正しい
            const std::filesystem::path f = work / "learned_evict_hidden.json";
            std::filesystem::remove(f);
            {
                std::ofstream out(f, std::ios::binary);
                out << "{\"@w\":{\"@w\":2}";
                out << ",\"kaku\":{\"sho\":-1}";
                out << ",\"\":{\"kakushi\":-1}";
                for (int i = 0; i < int(Learning::MAX_READINGS) - 2; i++) {
                    out << ",\"yomi" << i << "\":{\"s" << i << "\":2}";
                }
                out << "}";
            }
            Learning h(f);
            h.record(u"atara", u"snew", 2);
            const bool hidden_kept = h.hidden(u"kaku", u"sho") && h.hidden(u"nanika", u"kakushi");
            const bool old_gone = h.counts(u"yomi0").empty();
            const auto moved = h.counts(u"yomi19997");
            const auto added = h.counts(u"atara");
            h.record(u"yomi19997", u"s19997", 2);   // 末尾から移した行を引ける (索引が直っている)
            const auto moved2 = h.counts(u"yomi19997");
            const bool moved_kept = moved.size() == 1 && moved[0].first == u"s19997" && moved[0].second == 2 &&
                moved2.size() == 1 && moved2[0].second == 4;
            const bool added_kept = added.size() == 1 && added[0].first == u"snew" && added[0].second == 2;
            if (hidden_kept && old_gone && moved_kept && added_kept) printf("ok   learning: hidden survives eviction\n");
            else { printf("FAIL learning: hidden eviction hidden %d gone %d moved %d added %d\n", int(hidden_kept), int(old_gone), int(moved_kept), int(added_kept)); failures++; }
        }
    }

    // ---- ユーザー辞書
    std::string err = dict.add(u"しゅんてぃ", u"shunti", "noun", "");
    if (!err.empty()) { printf("FAIL userdict add: %s\n", err.c_str()); failures++; }
    keys(c, "shunnthiha{sp}");
    printf("     userdict: %s\n", u8(c.view().text).c_str());
    keys(c, "{esc}{esc}");
    // 変換中の Ctrl+Delete: 選んでいる候補を消すと、その読みでは以後出ない (2026-10-16)
    {
        keys(c, "kawa{sp}");
        const u16 top = c.view().text;
        KeyEvent del;
        del.key = Key::Delete;
        del.ctrl = true;
        c.press(del);
        keys(c, "{esc}{esc}{esc}");
        keys(c, "kawa{sp}");
        const u16 after = c.view().text;
        printf("     hide: %s -> %s\n", u8(top).c_str(), u8(after).c_str());
        if (after == top) { printf("FAIL hide candidate\n"); failures++; }
        keys(c, "{esc}{esc}{esc}");
        learning.record(u"かわ", top);   // 自分で選び直すと戻る (2 回選ぶと 1 位)
        learning.record(u"かわ", top);
        keys(c, "kawa{sp}");
        if (c.view().text != top) { printf("FAIL unhide by record\n"); failures++; }
        keys(c, "{esc}{esc}{esc}");
    }
    // かなを直接入れる (かな入力の配列): ゛ ゜ は前のかなに合わせる
    c.type_kana(u"か");
    c.type_kana(u"゛");
    c.type_kana(u"は゜");
    expect("type_kana", c.view().text, u"がぱ");
    keys(c, "{esc}{esc}{esc}");
    // 確定の取り消し: 確定の直後だけ (表記, 読み) を覚えていて、読みに戻して変換中にできる (2026-10-16)
    {
        keys(c, "kawa{sp}{enter}");
        const u16 t = c.take_commit();
        if (c.undoable().first != t || c.undoable().second != u"かわ") { printf("FAIL undoable\n"); failures++; }
        if (!c.undo_commit() || !c.composing()) { printf("FAIL undo commit\n"); failures++; }
        keys(c, "{esc}");   // 取り消しをやめたら元の文に戻る。読みに置き換えた字を消さない
        expect("undo cancelled", c.take_commit(), t);
        // 確定の取り消しは、その確定で覚えたことも戻す (2026-10-30)
        keys(c, "yamaba{sp}{sp}{enter}");
        const u16 picked = c.take_commit();
        int before = 0;
        for (auto& p : learning.counts(u"やまば")) if (p.first == picked) before = p.second;
        if (before > 0 && c.undo_commit()) {
            int after = 0;
            for (auto& p : learning.counts(u"やまば")) if (p.first == picked) after = p.second;
            if (after != before - 2) { printf("FAIL undo learning %d %d\n", before, after); failures++; }
        }
        keys(c, "{esc}{esc}{esc}");
        c.take_commit();
        expect("romaji reading", c.romaji_reading(u"konnichiha Sekai"), u"こんにちはせかい");
        expect("romaji reading bad", c.romaji_reading(u"hello2"), u16());
        expect("romaji reading word", c.romaji_reading(u"xyz"), u16());
        // 確定してすぐ全部消し、同じ読みで別の表記を確定したら、前の表記の票を減らす。確定の取り消しで戻る (2026-11-06)
        {
            auto count_of = [&](const u16& s) { int n = 0; for (auto& p : learning.counts(u"やまば")) if (p.first == s) n = p.second; return n; };
            KeyEvent bs;
            bs.key = Key::Backspace;
            keys(c, "yamaba{sp}{sp}{enter}");
            const u16 a = c.take_commit();
            const int before = count_of(a);
            for (size_t i = 0; i < a.size(); i++) c.passthrough(bs);
            keys(c, "yamaba{sp}");
            if (c.view().text == a) keys(c, "{sp}");
            keys(c, "{enter}");
            const u16 b = c.take_commit();
            const int after = count_of(a);
            printf("     retype: %d -> %d\n", before, after);
            if (b == a || before <= 0 || after != std::max(0, before - 2)) { printf("FAIL retype demote\n"); failures++; }
            if (!c.undo_commit()) { printf("FAIL retype undo\n"); failures++; }
            else if (count_of(a) != before) { printf("FAIL retype restore %d %d\n", before, count_of(a)); failures++; }
            keys(c, "{esc}{esc}{esc}");
            c.take_commit();
            // 同じ表記を打ち直したとき・一部だけ消したときは減らさない
            keys(c, "yamaba{sp}");
            const u16 t1 = c.view().text;
            keys(c, "{enter}");
            c.take_commit();
            const int b1 = count_of(t1);
            for (size_t i = 0; i < t1.size(); i++) c.passthrough(bs);
            keys(c, "yamaba{sp}{enter}");
            const u16 t2 = c.take_commit();
            if (t2 == t1 && count_of(t1) < b1) { printf("FAIL retype same\n"); failures++; }
            keys(c, "yamaba{sp}{enter}");
            const u16 t3 = c.take_commit();
            const int b3 = count_of(t3);
            c.passthrough(bs);
            keys(c, "yamaba{sp}{sp}{enter}");
            c.take_commit();
            if (count_of(t3) < b3) { printf("FAIL retype partial\n"); failures++; }
            keys(c, "{esc}{esc}{esc}");
        }
        keys(c, "kawa{sp}{enter}a{esc}");   // ほかのキーを押したら取り消せない
        c.take_commit();
        if (!c.undoable().first.empty()) { printf("FAIL undoable after key\n"); failures++; }
    }
    // 空白の変換も、打っている間の一覧 (Tab・スマホ) と同じ 1 位: 読み全体に当たるユーザー辞書の語 (2026-10-16)
    dict.add(u"てすとよみ", u"試験読語", "noun", "");
    keys(c, "tesutoyomi{sp}");
    expect("space = live top (userdict)", c.view().text, u"試験読語");
    keys(c, "{esc}{esc}");

    {   // ---- 部分確定: 選んでいる文節までを確定して、残りは変換中のまま
        auto check = [&](const char* name, bool ok, const std::string& note = "") {
            printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, note.empty() ? "" : ": ", note.c_str());
            if (!ok) failures++;
        };
        auto key = [](Composer& c, Key k, bool shift = false) { KeyEvent e; e.key = k; e.shift = shift; c.press(e); };
        Converter conv;
        conv.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        conv.set_suggest(true);
        auto type = [](Composer& c, const char* s) { for (; *s; s++) { KeyEvent k; k.ch = char16_t(*s); c.press(k); } };
        fs::remove(work / "ud_commit.json");
        fs::remove(work / "learn_commit.json");
        UserDict dict(work / "ud_commit.json");
        Learning learn(work / "learn_commit.json");
        Composer c(&conv, &learn, &dict, work / "unk2.json");
        c.options.cand_tree = true;
        auto start = [&] {
            type(c, "kyouhakaiginosiryouwotukurimasu");
            key(c, Key::Space);
            c.take_commit();
            return c.view().text;
        };
        const u16 all = start();
        const Span f0 = c.view().spans[0];
        const u16 first = all.substr(0, size_t(f0.len));
        const size_t n = c.view().spans.size();
        key(c, Key::CommitSeg);
        u16 got = c.take_commit();
        check("commit front", got == first && c.converting() && c.view().text == all.substr(first.size()) && c.view().spans.size() == n - 1,
              to_utf8(got) + " | " + to_utf8(c.view().text));
        check("commit front focus", c.view().spans[0].kind == SpanKind::Focused && c.view().cand_open && !c.view().cands.empty());
        bool tree_ok = !c.view().tree.empty();
        int re = -1;
        for (auto& t : c.view().tree) for (auto& w : t.main) { tree_ok = tree_ok && w.rs >= 0 && (re < 0 || w.rs == re); re = w.re; }
        check("commit front tree", tree_ok && c.view().tree_rs == c.view().tree[0].main[0].rs);
        // 残りの文節は、今までどおり選べる・全部確定できる
        key(c, Key::Space);
        const u16 rest = c.view().text;
        key(c, Key::Enter);
        check("commit front rest", c.take_commit() == rest && !c.composing());

        // 2 つ目の文節を選んでいれば、そこまでを確定する
        const u16 all2 = start();
        key(c, Key::Right);
        const Span f1 = c.view().spans[1];
        key(c, Key::CommitSeg);
        check("commit to focus", c.take_commit() == all2.substr(0, size_t(f1.start + f1.len)) && c.converting());
        // Esc で残りだけが読みに戻る
        key(c, Key::Escape);
        check("commit front escape", c.composing() && !c.converting() && c.view().typed.find(u"きょう") == u16::npos, to_utf8(c.view().typed));
        c.cancel();

        // 1 つずつ最後まで
        const u16 all3 = start();
        u16 sum;
        for (int i = 0; i < 20 && c.composing(); i++) { key(c, Key::CommitSeg); sum += c.take_commit(); }
        check("commit one by one", sum == all3 && !c.composing(), to_utf8(sum));

        // ↓ に割り当てたとき (shift つき): 候補を選び始めたら次の候補、そうでなければ部分確定
        start();
        key(c, Key::Down);
        const int sel = c.view().cand_sel;
        key(c, Key::CommitSeg, true);
        check("down browses", c.take_commit().empty() && c.view().cand_sel == sel + 1);
        key(c, Key::Right);
        key(c, Key::CommitSeg, true);
        check("down commits", !c.take_commit().empty() && c.converting());
        c.cancel();

        // 再変換の途中で一部を確定したら、Esc で元の文は戻さない (確定した分と二重になる)
        c.start_reconvert(u"きょうはかいぎです", u"今日は会議です");
        key(c, Key::CommitSeg);
        const u16 part = c.take_commit();
        key(c, Key::Escape);
        check("commit front in reconvert", !part.empty() && c.take_commit().empty() && c.composing());
        c.cancel();
    }

    // ---- まとめて登録 (MS-IME の一覧の出力の形)・読みに記号と英数字
    {
        auto r = dict.import_text(u"!Microsoft IME Dictionary Tool\r\nあっとほーむ\tアットホーム株式会社\t固有名詞\r\n＠ほーむ\t@home\t短縮よみ\r\nｗｗ\t(笑)\t顔文字\r\nかいしゃ\t会社\r\nだめ\t駄目\t動詞\r\n");
        printf("     import: %d ok, %zu bad\n", r.first, r.second.size());
        if (r.first != 4 || r.second.size() != 1) { printf("FAIL import\n"); failures++; }
        auto hit = dict.lookup(u"@ほーむ");   // 半角で引いても全角の登録に当たる
        if (hit.empty() || hit[0] != u"@home") { printf("FAIL symbol reading\n"); failures++; }
        if (UserDict::pos_from_label(u"顔文字").first != "kaomoji") { printf("FAIL pos label\n"); failures++; }
        if (UserDict::pos_from_label(u"感動詞").first != "interjection") { printf("FAIL pos label 感動詞\n"); failures++; }
    }
    {   // ---- ATOK の単語ファイルの読み込み (品詞の読み替え・語尾)
        auto check = [&](const char* name, bool ok, const std::string& note = "") {
            printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, note.empty() ? "" : ": ", note.c_str());
            if (!ok) failures++;
        };
        fs::remove(work / "ud_import.json");
        fs::remove(work / "ud_import2.json");
        UserDict d(work / "ud_import.json");
        auto r = d.import_text(u"!!ATOK_TANGO_TEXT_HEADER_1\r\n"
                               u"ほしぐま\t星熊\t固有人姓\r\nゆうぎ\t勇儀\t固有人名\r\nたまも\t玉藻\t固有人他*\r\n"
                               u"ぐぐる\tググる\tラ行五段\r\nばずる\tバズる\tラ行五段*\r\nえが\t描\tカ行五段\r\nたべる\t食べる\t一段動詞\r\n"
                               u"えもい\tエモい\t形容詞\r\nかわい\t可愛\t形容詞\r\nしんちょく\t進捗\t名詞サ変\r\nあいする\t愛する\tサ変動詞\r\n"
                               u"きゅうと\t京都\t固有地名\r\nじゃすと\tジャスト\t固有組織\r\nすまほ\tスマホ\t固有商品\r\nしずか\t静か\t形容動詞\r\n"
                               u"おつかれ\tお疲れ\t独立語\r\n");
        struct Want { const char16_t *r, *w; const char *pos, *group; };
        const Want want[] = {
            {u"ほしぐま", u"星熊", "person", ""}, {u"ゆうぎ", u"勇儀", "person", ""}, {u"たまも", u"玉藻", "person", ""},
            {u"ぐぐる", u"ググる", "verb", "godan"}, {u"ばずる", u"バズる", "verb", "godan"}, {u"えがく", u"描く", "verb", "godan"},
            {u"たべる", u"食べる", "verb", "ichidan"}, {u"えもい", u"エモい", "adjective", ""}, {u"かわいい", u"可愛い", "adjective", ""},
            {u"しんちょく", u"進捗", "noun", ""}, {u"あい", u"愛", "noun", ""}, {u"きゅうと", u"京都", "place", ""},
            {u"じゃすと", u"ジャスト", "org", ""}, {u"すまほ", u"スマホ", "org", ""}, {u"しずか", u"静か", "noun", ""}, {u"おつかれ", u"お疲れ", "noun", ""},
        };
        check("atok import count", r.first == int(std::size(want)) && r.second.empty(), std::to_string(r.first) + (r.second.empty() ? "" : " " + r.second[0]));
        for (size_t i = 0; i < std::size(want) && i < d.entries().size(); i++) {
            const auto& e = d.entries()[i];
            check("atok import", e.reading == want[i].r && e.word == want[i].w && e.pos == want[i].pos && e.group == want[i].group,
                  to_utf8(e.reading) + " " + to_utf8(e.word) + " " + e.pos + " " + e.group);
        }
        // ATOK の見出しが無いファイルでは、語尾を足さない (形の合わない行は今までどおり断る)
        UserDict m(work / "ud_import2.json");
        auto r2 = m.import_text(u"!Microsoft IME Dictionary Tool\r\nだめ\t駄目\t動詞\r\nつかう\t使う\t動詞ワ行五段\r\n");
        check("other import unchanged", r2.first == 1 && r2.second.size() == 1 && m.entries()[0].pos == "verb");
    }

    {   // 単語の前後の空白: 既定は取り除く。チェックを外したときは表記の前後を残す (読みは取り除く)
        UserDict td(work / "userdict_trim.json");
        std::error_code ec;
        fs::remove(work / "userdict_trim.json", ec);
        auto r = td.import_text(u"  よみ  \t  ことば  \t名詞\r\n", "", false);
        if (r.first != 1 || td.entries().size() != 1) { printf("FAIL import trim off count\n"); failures++; }
        else {
            expect("import trim off reading", td.entries()[0].reading, u"よみ");
            expect("import trim off surface", td.entries()[0].word, u"  ことば  ");
        }
        auto r2 = td.import_text(u"  よみ2  \t  ことば2  \t名詞\r\n");
        if (r2.first == 1 && td.entries().size() == 2) {
            expect("import trim on reading", td.entries()[1].reading, u"よみ2");
            expect("import trim on surface", td.entries()[1].word, u"ことば2");
        } else { printf("FAIL import trim on count\n"); failures++; }
        if (!td.add(u" よみ3 ", u" ことば3 ", "noun", "", "", false).empty()) { printf("FAIL add trim off\n"); failures++; }
        else if (td.entries().size() == 3) {
            expect("add trim off reading", td.entries()[2].reading, u"よみ3");
            expect("add trim off surface", td.entries()[2].word, u" ことば3 ");
        }
        if (!td.add(u" よみ4 ", u" ことば4 ", "noun", "", "", true).empty()) { printf("FAIL add trim on\n"); failures++; }
        else if (td.entries().size() == 4) {
            expect("add trim on reading", td.entries()[3].reading, u"よみ4");
            expect("add trim on surface", td.entries()[3].word, u"ことば4");
        }
        fs::remove(work / "userdict_trim.json", ec);
    }

    // ---- 詳細設定: 記号ごとの半角、テンキー、プライベート、再変換、ローマ字の表、辞書の書き出し
    c.options.half_symbols = u"!?@";
    keys(c, "hai!{enter}");
    expect("half symbol !", c.take_commit(), u"はい!");
    keys(c, "hai#{enter}");
    expect("full symbol #", c.take_commit(), u"はい＃");
    c.options.half_symbols.clear();
    {
        KeyEvent np;
        np.key = Key::Char;
        np.ch = u'5';
        np.raw = true;
        c.options.numpad = 2;
        c.press(np);
        keys(c, "{enter}");
        expect("numpad full", c.take_commit(), u"５");
        c.options.numpad = 0;
        c.press(np);
        keys(c, "{enter}");
        expect("numpad half", c.take_commit(), u"5");
    }
    {   // テンキー直接入力: 打っていないときは半角で即確定、入力中は読みに足し、変換中は確定してから数字
        KeyEvent np;
        np.key = Key::Char;
        np.raw = true;
        c.options.numpad = 3;
        c.reset_history();
        np.ch = u'7';
        c.press(np);
        expect("numpad direct idle digit", c.take_commit(), u"7");
        if (c.composing()) { printf("FAIL numpad direct idle not idle\n"); failures++; }
        np.ch = u'+';
        c.press(np);
        expect("numpad direct idle symbol", c.take_commit(), u"+");
        keys(c, "ka");
        np.ch = u'8';
        c.press(np);
        expect("numpad direct during kana", c.view().text, u"か8");
        keys(c, "{enter}");
        expect("numpad direct during kana commit", c.take_commit(), u"か8");
        keys(c, "ka{sp}");
        if (!c.converting()) { printf("FAIL numpad direct setup convert\n"); failures++; }
        np.ch = u'*';
        c.press(np);
        u16 got = c.take_commit();
        if (got.size() < 2 || got.back() != u'*') { printf("FAIL numpad direct during convert [%s]\n", u8(got).c_str()); failures++; }
        else printf("ok   numpad direct during convert: %s\n", u8(got).c_str());
        c.options.numpad = 0;
        c.reset_history();
        c.take_commit();
        keys(c, "{esc}{esc}");
    }
    c.reset_history();   // 前の試験の確定 (数字など) を文脈にしない (モデルによって 1 位が揺れる)
    keys(c, "kaigiwotyuusisuru{sp}{enter}");
    u16 rc_text = c.take_commit();
    c.reset_history();
    u16 back = c.reading_of(rc_text);
    printf("     reconvert: %s -> %s\n", u8(rc_text).c_str(), u8(back).c_str());
    if (back != u"かいぎをちゅうしする") { printf("FAIL reading_of\n"); failures++; }
    if (!c.start_reconvert(back) || c.view().text.empty()) { printf("FAIL start_reconvert\n"); failures++; }
    keys(c, "{enter}");
    expect("reconvert commit", c.take_commit(), rc_text);
    if (!c.start_reconvert(back, rc_text)) { printf("FAIL start_reconvert original\n"); failures++; }
    keys(c, "{bs}{esc}");   // 読みに戻してからやめても元の文に戻る
    expect("reconvert cancelled", c.take_commit(), rc_text);
    expect("reading_of unknown", c.reading_of(u"ほかで入れた漢字"), u"ほかでいれたかんじ");   // 確定の記録に無い文は辞書から推し量る
    c.options.private_mode = true;
    keys(c, "himitunokotoba{f10}{enter}");   // 英字は辞書から推し量らないので、読みが返れば確定の記録が残っている
    u16 secret = c.take_commit();
    if (secret.empty() || !c.reading_of(secret).empty()) { printf("FAIL private kept\n"); failures++; }
    c.options.private_mode = false;
    c.add_romaji(u"xn", u"ん");
    keys(c, "kaxn{enter}");
    expect("custom romaji", c.take_commit(), u"かん");
    c.reset_romaji();   // 足した綴りを外すと元の表 (xn は ん にならない)
    keys(c, "kaxn{enter}");
    if (c.take_commit() == u"かん") { printf("FAIL reset romaji\n"); failures++; }
    {   // ---- 再変換: 確定の記録に無い文の読みと、元の語を先頭に
        auto check = [&](const char* name, bool ok, const std::string& note = "") {
            printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, note.empty() ? "" : ": ", note.c_str());
            if (!ok) failures++;
        };
        auto key = [](Composer& c, Key k, bool shift = false) { KeyEvent e; e.key = k; e.shift = shift; c.press(e); };
        Converter conv;
        conv.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        conv.set_suggest(true);
        fs::remove(work / "ud_reading.json");
        struct Case { const char16_t *text, *want; };
        const Case cases[] = {
            {u"今日は天気がいい", u"きょうはてんきがいい"},
            {u"会議の資料を確認しました", u"かいぎのしりょうをかくにんしました"},
            {u"お世話になっております", u"おせわになっております"},
            {u"東京都千代田区", u"とうきょうとちよだく"},
            {u"人々", u"ひとびと"},
            {u"スマートフォンの設定", u"すまーとふぉんのせってい"},
            {u"資料", u"しりょう"},
            {u"Windowsの更新を確認", u"Windowsのこうしんをかくにん"},
            {u"3月の予定", u"さんがつのよてい"},
            {u"12月25日に発売", u"じゅうにがつ25にちにはつばい"},
            {u"食べられなかった", u"たべられなかった"},
            {u"魚市場で買った", u"うおいちばでかった"},   // 読みが 2 つある語: モデルで選ぶ (12/29)
            {u"株式市場が荒れた", u"かぶしきしじょうがあれた"},
            {u"今日は晴れ", u"きょうははれ"},
            {u"。", u""},
        };
        UserDict dict(work / "ud_reading.json");
        dict.add(u"しゅんてぃ", u"俊亭", "noun", "");
        Composer c(&conv, nullptr, &dict, work / "unk.json");
        for (auto& x : cases) {
            const auto t0 = std::chrono::steady_clock::now();
            const u16 r = c.reading_of(x.text);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            char b[32];
            snprintf(b, sizeof b, " (%.0f ms)", ms);
            check("reading", r == x.want, to_utf8(x.text) + " -> " + to_utf8(r) + b);
        }
        check("reading user dict", c.reading_of(u"俊亭") == u"しゅんてぃ");
        check("reading ascii only", c.reading_of(u"hello 123").empty());
        check("reading newline", c.reading_of(u"今日\n明日").empty());
        // 読みに戻して変換し、やめたら元の文に戻る
        check("reconvert start", c.start_reconvert(c.reading_of(u"会議の資料"), u"会議の資料") && c.converting(), to_utf8(c.view().text));
        key(c, Key::Escape);
        check("reconvert cancel", c.take_commit() == u"会議の資料" && !c.composing());
        {   // 再変換の始まりは元の表記のまま。次の候補で変わり、Enter ならそのまま、Esc でも元に戻る
            fs::remove(work / "ud_orig.json");
            fs::remove(work / "learn_orig.json");
            UserDict dict(work / "ud_orig.json");
            Learning learn(work / "learn_orig.json");
            Composer c(&conv, &learn, &dict, work / "unk_orig.json");
            conv.set_typo(true, -1.f);   // 打ち間違いの直しを強めても、元の語が別の語にならない
            for (const char16_t* t : {u"記者", u"帰社", u"史料", u"会議の史料を確認した", u"記者が帰社した", u"Windowsの更新", u"髙橋さん", u"食べられる", u"12月25日に発売"}) {
                const u16 text = t, r = c.reading_of(text);
                const bool started = c.start_reconvert(r, text);
                const View v = c.view();
                check("original first", started && v.text == text && v.cand_open && !v.cands.empty() && v.cand_sel == 0 && text.compare(0, v.cands[0].size(), v.cands[0]) == 0,
                      to_utf8(text) + " [" + std::to_string(v.spans.size()) + "] " + to_utf8(v.cands.size() > 1 ? v.cands[1] : u16()) + " " + to_utf8(v.cands.size() > 2 ? v.cands[2] : u16()));
                key(c, Key::Space);
                check("original next", c.view().text != text && c.converting());
                key(c, Key::Escape);
                check("original escape", c.take_commit() == text && !c.composing());
                c.start_reconvert(r, text);
                key(c, Key::Enter);
                check("original enter", c.take_commit() == text && !c.composing());
            }
            check("original kana converts", c.start_reconvert(u"かいぎのしりょう", u"かいぎのしりょう") && c.view().text == u"会議の資料", to_utf8(c.view().text));
            c.cancel();
            conv.set_typo(true);
        }
    }
    {   // AZIK: ; : を打っても記号にならず っ ー に (Backspace で打ち直しても同じ)
        c.reset_romaji();
        c.set_romaji_extended(true);
        c.add_romaji(u";", u"っ");
        c.add_romaji(u":", u"ー");
        c.add_romaji(u"kz", u"かん");
        keys(c, "a;ta{enter}");
        expect("azik composer っ", c.take_commit(), u"あった");
        keys(c, "ra:kzz{bs}{enter}");
        expect("azik composer ー bs", c.take_commit(), u"らーかん");
        c.reset_romaji();
    }
    {   // gACT10 (元の表なし): , ; / も子音、r = っ は続きを待つ。最後に元の表に戻す
        c.reset_romaji();
        c.set_romaji_extended(true);
        c.clear_romaji_table();
        for (auto [k, v] : {std::pair<const char16_t*, const char16_t*>{u"k", u""}, {u"kf", u"つ"}, {u"ka", u"た"}, {u"r", u"っ"}, {u"rg", u"ぃ"},
                            {u":", u"ー"}, {u".a", u"ふぁ"}, {u"a", u"あ"}})
            if (*v) c.add_romaji(k, v);
        keys(c, "kfrgrka:{enter}");
        expect("gact10 composer ツィッター", c.take_commit(), u"つぃったー");
        keys(c, ".a{enter}");
        expect("gact10 composer , . は子音", c.take_commit(), u"ふぁ");
        c.reset_romaji();
        c.set_romaji_extended(false);
        keys(c, "ka{enter}");
        expect("元の表に戻る", c.take_commit(), u"か");
    }
    {
        u16 ex = dict.export_text();
        if (ex.find(u"\t@home\t短縮よみ") == u16::npos) { printf("FAIL export\n"); failures++; }
    }
    {   // パック: 読み込み先・移動・名前の変更・書き出し (CSV の "" 囲み)・消す
        UserDict pd(work / "userdict_pack.json");
        std::error_code ec;
        fs::remove(work / "userdict_pack.json", ec);
        pd.refresh();
        auto r = pd.import_text(u"てすとご\tテスト語\t名詞\r\nかんま\tA,B\t名詞\r\n", "ゲーム");
        auto r2 = pd.import_text(u"かんま,\"A,B\",名詞\r\nくおーと,\"say \"\"hi\"\"\",名詞\r\n", "");
        pd.add(u"みしゅう", u"未収", "noun", "");
        if (r.first != 2 || r2.first != 1 || pd.packs() != std::vector<std::string>{"ゲーム"}) { printf("FAIL pack import %d %d\n", r.first, r2.first); failures++; }
        if (pd.move_to_pack({{u"みしゅう", u"未収"}}, "ゲーム") != 1) { printf("FAIL pack move\n"); failures++; }
        pd.rename_pack("ゲーム", "遊び");
        UserDict again(work / "userdict_pack.json");   // ファイルから読み直しても残る
        again.refresh();
        int n = 0;
        const std::string csv = again.export_bytes(UserDict::Format::Csv, nullptr, &n);
        const std::string pk = "遊び";
        int np = 0;
        again.export_bytes(UserDict::Format::Mozc, &pk, &np);
        if (n != 4 || np != 3 || csv.find("\"A,B\"") == std::string::npos || csv.find("\"say \"\"hi\"\"\"") == std::string::npos) { printf("FAIL pack export %d %d\n", n, np); failures++; }
        if (again.remove_pack("遊び", false) != 3 || !again.packs().empty() || again.entries().size() != 4) { printf("FAIL pack remove\n"); failures++; }
    }
    {   // 編集: 同じ場所で書き換える。ほかの語と重なる・形の違うもの・無い語は、元のまま理由を返す
        std::error_code ec;
        fs::remove(work / "userdict_edit.json", ec);
        UserDict d(work / "userdict_edit.json");
        d.add(u"いち", u"一語", "noun", "");
        d.add(u"に", u"二語", "noun", "", "組");
        const bool same = d.update(u"いち", u"一語", u"いち", u"一語", "person", "", "").empty();   // 品詞だけ替える
        const bool ok = d.update(u"いち", u"一語", u"ぐぐる", u"ググる", "verb", "godan", "組").empty();
        const bool dup = !d.update(u"ぐぐる", u"ググる", u"に", u"二語", "noun", "", "").empty();
        const bool bad = !d.update(u"ぐぐる", u"ググる", u"漢字", u"ググる", "noun", "", "").empty();
        const bool gone = !d.update(u"いち", u"一語", u"さん", u"三語", "noun", "", "").empty();
        d.add(u"くう", u" 空 ", "noun", "", "", false);
        const bool keep = d.update(u"くう", u" 空 ", u"から", u" 空 ", "noun", "", "", false).empty() && d.entries().back().word == u" 空 ";   // 前後の空白を残す
        const bool trimmed = d.update(u"から", u" 空 ", u"から", u" 空 ", "noun", "", "").empty() && d.entries().back().word == u"空";
        if (!keep || !trimmed) { printf("FAIL userdict update trim\n"); failures++; }
        d.remove(u"から", u"空");
        UserDict again(work / "userdict_edit.json");   // ファイルから読み直しても残る
        again.refresh();
        const auto& es = again.entries();
        if (!same || !ok || !dup || !bad || !gone || es.size() != 2 || es[0].reading != u"ぐぐる" || es[0].word != u"ググる" ||
            es[0].pos != "verb" || es[0].group != "godan" || es[0].pack != "組" || es[1].word != u"二語") { printf("FAIL userdict update\n"); failures++; }
        fs::remove(work / "userdict_edit.json", ec);
    }
    {   // 10 万語の辞書: 読み込み・読み直し・網に入れる・変換の速さ (8000 語で 2 分止まった。2026-11-18)
        const u16 kana = u"あいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわ";
        const int N = 100000;
        u16 text;
        for (int i = 0; i < N; i++) {
            u16 r;
            for (int v = i, d = 0; d < 4; d++, v /= int(kana.size())) r += kana[size_t(v) % kana.size()];
            text += r + u"\t試" + from_utf8(std::to_string(i)) + u"\t名詞\r\n";
        }
        auto ms_since = [](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
        std::error_code ec;
        fs::remove(work / "userdict_big.json", ec);
        UserDict big(work / "userdict_big.json");
        big.refresh();
        auto t = std::chrono::steady_clock::now();
        auto res = big.import_text(text, "大きい");
        const double t_import = ms_since(t);
        t = std::chrono::steady_clock::now();
        auto res2 = big.import_text(text, "大きい");   // 2 回目は全部重なり
        const double t_again = ms_since(t);
        UserDict big2(work / "userdict_big.json");
        t = std::chrono::steady_clock::now();
        big2.refresh();
        const double t_load = ms_since(t);
        Converter bc;
        bc.open(lex.data(), lex.size(), model.data(), model.size(), th ? atoi(th) : 1);
        const u16 q = u"きょうはいいてんきですね";
        auto conv_ms = [&]() { auto t1 = std::chrono::steady_clock::now(); for (int i = 0; i < 10; i++) bc.convert(u"", q, 10); return ms_since(t1) / 10; };
        const double c0 = conv_ms();
        t = std::chrono::steady_clock::now();
        const int placed = bc.set_user_words(big2.engine_forms());
        const double t_place = ms_since(t);
        const double c1 = conv_ms();
        std::vector<std::pair<u16, u16>> half;
        for (size_t i = 0; i < big2.entries().size(); i += 2) half.push_back({big2.entries()[i].reading, big2.entries()[i].word});
        t = std::chrono::steady_clock::now();
        const int removed = big2.remove_many(half);
        const double t_remove = ms_since(t);
        printf("     big dict %d words: import %.0f ms, again %.0f ms, load %.0f ms, place %d in %.0f ms, convert %.1f -> %.1f ms, remove %d in %.0f ms\n",
               res.first, t_import, t_again, t_load, placed, t_place, c0, c1, removed, t_remove);
        if (res.first != N || res2.first != 0 || big2.entries().size() != size_t(N - removed) || removed != N / 2) { printf("FAIL big dict counts\n"); failures++; }
        if (t_import > 10000 || t_load > 5000 || c1 > c0 + 50) { printf("FAIL big dict slow\n"); failures++; }
        fs::remove(work / "userdict_big.json", ec);
    }

    // ---- Tab は予測 (読みの続く語) から選び始める、↓ は 1 位から
    keys(c, "kaisi{tab}");
    printf("     tab sel %d: %s\n", c.view().cand_sel, c.view().cand_sel >= 0 && c.view().cand_sel < int(c.view().cands.size()) ? u8(c.view().cands[size_t(c.view().cand_sel)]).c_str() : "-");
    keys(c, "{esc}{esc}");

    // ---- 短縮よみで登録した語も Tab で選べる (予測があると飛ばしていた)
    {
        std::error_code ec;
        fs::remove(work / "learned_abbrev.json", ec);
        fs::remove(work / "userdict_abbrev.json", ec);
        Learning al(work / "learned_abbrev.json");
        UserDict ad(work / "userdict_abbrev.json");
        ad.add(u"かいし", u"株式会社テスト", "abbrev", "");
        ad.add(u"＠ほ", u"@home", "abbrev", "");
        ad.add(u"ぬぬぬ", u"縫い物", "abbrev", "");
        Composer p(&conv, &al, &ad);
        auto check = [&](const char* name, bool ok) {
            printf("%s %s\n", ok ? "ok  " : "FAIL", name);
            if (!ok) failures++;
        };
        keys(p, "kaisi");
        check("abbrev tab: not the live top", p.view().text != u"株式会社テスト");
        keys(p, "{tab}");
        expect("abbrev tab: first", p.view().text, u"株式会社テスト");
        keys(p, "{tab}");
        check("abbrev tab: then a prediction", p.view().text != u"株式会社テスト" && p.view().cand_sel > 0);
        keys(p, "{S-tab}{enter}");
        expect("abbrev tab: commit", p.take_commit(), u"株式会社テスト");
        keys(p, "@ho{tab}");
        expect("abbrev tab: symbol", p.view().text, u"@home");
        keys(p, "{esc}{esc}{esc}");
        // 予測が無ければ、これまでどおり Tab で普通の候補へ進む
        keys(p, "nununu{tab}");
        expect("abbrev tab: no predictions", p.view().text, u"縫い物");
        keys(p, "{tab}");
        check("abbrev tab: moves on without predictions", p.view().cand_sel == 1);
        keys(p, "{esc}{esc}{esc}");
    }

    // ---- スペースで変換した後も、文節が 1 つなら予測を候補に足す (1 位は変えない・打った読みでは覚えない)
    {
        std::error_code ec;
        fs::remove(work / "learned_pred.json", ec);
        Learning pl(work / "learned_pred.json");
        Composer p(&conv, &pl, &dict);
        p.options.live_commit = false;
        p.options.cand_tree = true;
        const u16 phone = u"スマートフォン";
        auto at = [&] {
            const auto& cs = p.view().cands;
            return int(std::find(cs.begin(), cs.end(), phone) - cs.begin());
        };
        auto check = [&](const char* name, bool ok) {
            printf("%s %s\n", ok ? "ok  " : "FAIL", name);
            if (!ok) failures++;
        };
        keys(p, "suma-to{sp}");
        expect("space prediction: top", p.view().text, u"スマート");
        keys(p, "{sp}");
        const int n = int(p.view().cands.size()), i = at();
        check("space prediction: in the first page, not near the top", i >= 2 && i < 9 && i < n);
        for (int k = 1; k < i && i < n; k++) keys(p, "{sp}");
        expect("space prediction: pick", p.view().text, phone);
        keys(p, "{enter}");
        expect("space prediction: commit", p.take_commit(), phone);
        keys(p, "suma-to{sp}");
        expect("space prediction: not learned", p.view().text, u"スマート");
        keys(p, "{esc}{esc}{esc}");
        keys(p, "atarasiisuma-towotukau{sp}{sp}");
        check("space prediction: none in a sentence", at() == int(p.view().cands.size()));
        keys(p, "{esc}{esc}{esc}");
        // 文の途中: 打っている間は最後の文節の続きを出す。付属語で終わる文・表記の続かない語 (開始 → 会社) は出さない
        auto has = [&](const u16& x) { const auto& cs = p.view().cands; return std::find(cs.begin(), cs.end(), x) != cs.end(); };
        keys(p, "atarasiisuma-to");
        check("sentence prediction: live", has(u"新しいスマートフォン") && p.view().cands[0] == u"新しいスマート");
        keys(p, "{tab}");
        expect("sentence prediction: tab", p.view().text, u"新しいスマートフォン");
        keys(p, "{enter}");
        expect("sentence prediction: commit", p.take_commit(), u"新しいスマートフォン");
        keys(p, "atarasiisuma-to");
        check("sentence prediction: not learned", !p.view().cands.empty() && p.view().cands[0] == u"新しいスマート");
        keys(p, "wo");
        check("sentence prediction: none after a particle", !has(u"新しいスマートフォンを") && !has(u"新しいスマートフォン"));
        keys(p, "{esc}{esc}{esc}");
        keys(p, "sigotowokaisi");
        check("sentence prediction: surface must continue", !has(u"仕事を会社"));
        keys(p, "{esc}{esc}{esc}");
    }

    // ---- 長い文
    std::string longr;
    for (int i = 0; i < 12; i++) longr += "kyouhaiitenkidesune";
    t0 = std::chrono::steady_clock::now();
    keys(c, longr + "{sp}");
    ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("     long (%zu kana) convert %.1f ms: %s\n", size_t(12 * 11), ms, u8(c.view().text).substr(0, 60).c_str());
    keys(c, "{esc}{esc}");

    // ---- 括弧は全種類を候補に出す (24 種類。打った字が 1 位、かっこ は組で)
    {
        auto count_in = [](const std::vector<u16>& cands, std::initializer_list<const char16_t*> want) {
            int n = 0;
            for (auto* w : want) n += std::find(cands.begin(), cands.end(), u16(w)) != cands.end();
            return n;
        };
        auto check = [&](const char* name, const std::string& seq, const char16_t* top, std::initializer_list<const char16_t*> want) {
            keys(c, seq);
            const std::vector<u16>& cs = c.view().cands;
            expect(name, cs.empty() ? u"" : cs[0], top);
            int n = count_in(cs, want);
            if (n != int(want.size())) { printf("FAIL %s: %d / %zu kinds in cands\n", name, n, want.size()); failures++; }
            keys(c, "{esc}{esc}");
        };
        std::initializer_list<const char16_t*> opens = {u"（", u"(", u"「", u"『", u"【", u"［", u"[", u"｛", u"{", u"〔", u"〈", u"《",
                                                         u"〖", u"〘", u"〚", u"｢", u"＜", u"<", u"«", u"‹", u"“", u"‘", u"〝", u"｟"};
        std::initializer_list<const char16_t*> closes = {u"）", u")", u"」", u"』", u"】", u"］", u"]", u"｝", u"}", u"〕", u"〉", u"》",
                                                          u"〗", u"〙", u"〛", u"｣", u"＞", u">", u"»", u"›", u"”", u"’", u"〟", u"｠"};
        check("bracket open (live)", "[", u"「", opens);
        check("bracket open (convert)", "[{sp}", u"「", opens);
        check("bracket close (convert)", "]{sp}", u"」", closes);
        check("bracket paren (convert)", "({sp}", u"（", opens);
        keys(c, "kakko{sp}");
        int pairs = count_in(c.view().cands, {u"（）", u"「」", u"『』", u"【】", u"〘〙", u"〚〛", u"｟｠", u"«»", u"“”", u"〝〟"});
        if (pairs != 10) { printf("FAIL kakko: %d / 10 pairs in cands\n", pairs); failures++; }
        else printf("ok   kakko: all pairs in cands\n");
        keys(c, "{esc}{esc}");
    }

    // ---- 空白キーで変換しない (space_literal): 空白も読みに入れて変換を続け、幅は前後の字で決める
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.space_literal = true;
        // 英字の語の判定はモデル次第 (S8 は空白で区切った英語の文を学んでいない: push -> puSH)。ここでは空白で途切れず、
        // 英字の後の空白が半角になることだけ見る
        keys(s, "git push{enter}");
        {
            u16 got = s.take_commit();
            if (got.size() == 8 && got.compare(0, 4, u"git ") == 0) printf("ok   space literal latin: %s\n", u8(got).c_str());
            else { printf("FAIL space literal latin: got [%s]\n", u8(got).c_str()); failures++; }
        }
        keys(s, "kyouha iitenki{enter}");
        expect("space literal kana", s.take_commit(), u"今日は　いい天気");
        keys(s, "kyouha{S-sp}iitenki{enter}");   // Shift+空白も空白 (この設定では変換に使わない。ユーザー 2026-10-27)
        expect("space literal Shift+space", s.take_commit(), u"今日は　いい天気");
        keys(s, "kyouhaiitenki{left}{sp}");   // 矢印で入った変換中の空白は、確定して空白
        expect("space literal space after arrow", s.take_commit(), u"今日はいい天気　");
        keys(s, "kyouhaiitenki{left}");   // 矢印キーで文節に分ける変換に入る (← は最後の文節から)
        {
            const View& v = s.view();
            const bool last = !v.spans.empty() && v.spans.back().kind == SpanKind::Focused && v.spans.size() >= 2;
            if (last) printf("ok   space literal: left arrow enters phrases (%d)\n", int(v.spans.size()));
            else { printf("FAIL space literal: left arrow did not enter phrases\n"); failures++; }
        }
        keys(s, "{esc}{esc}");
    }

    // ---- 句読点で確定 (punct_commit): 、。 を打ったら句読点を添えて確定する。変換中の句読点も、選んだ候補と句読点で確定
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.punct_commit = true;
        s.options.live_display = true;
        keys(s, "kyouhaiitenki.");
        expect("punct commit live", s.take_commit(), u"今日はいい天気。");
        if (s.composing()) { printf("FAIL punct commit: still composing\n"); failures++; }
        s.options.live_display = false;
        keys(s, "kyouhaiitenki,");   // ライブ変換がオフでも変換して確定する (空白 → Enter と同じ)
        expect("punct commit converts", s.take_commit(), u"今日はいい天気、");
        if (s.composing()) { printf("FAIL punct commit converts: still composing\n"); failures++; }
        keys(s, "kyouha{sp}");
        {
            const u16 shown = s.view().text;
            keys(s, ",");
            expect("punct commit after convert", s.take_commit(), shown + u"、");
        }
        keys(s, "honntou?");   // 感嘆符・疑問符でも切る
        {
            u16 got = s.take_commit();
            if (!got.empty() && got.back() == u'？' && !s.composing()) printf("ok   punct commit question: %s\n", u8(got).c_str());
            else { printf("FAIL punct commit question: got [%s]\n", u8(got).c_str()); failures++; }
        }
        keys(s, "3.5{enter}");   // 数字の後の . は句読点にならないので確定しない
        {
            u16 got = s.take_commit();
            if (got.find(u'5') != u16::npos) printf("ok   punct commit: decimal kept (%s)\n", u8(got).c_str());
            else { printf("FAIL punct commit decimal: got [%s]\n", u8(got).c_str()); failures++; }
        }
        s.options.punct_commit = false;
        keys(s, "kyouha,");
        if (s.composing()) printf("ok   punct commit off: still composing\n");
        else { printf("FAIL punct commit off: committed\n"); failures++; }
        keys(s, "{esc}{esc}");
    }

    // ---- 数字の後の . , は句読点の設定どおり。数字が続いたときだけ半角 (3.14・1,000)
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.live_display = false;   // 読みのまま確定して、打った字だけを見る
        u16 left = u"価格は";   // 左の文 (文の途中)
        s.set_context_provider([&] { return left; });
        auto typed = [&](const char* name, const char* seq, const char16_t* want) {
            keys(s, std::string(seq) + "{enter}");
            expect(name, s.take_commit(), want);
        };
        typed("digit period end", "100.", u"100。");
        typed("digit comma end", "100,", u"100、");
        typed("digit decimal", "3.14", u"3.14");
        typed("digit decimal then period", "3.14.", u"3.14。");
        typed("digit thousands", "1,000,000.", u"1,000,000。");
        typed("digit period kana", "100.a", u"100。あ");
        typed("digit decimal backspace", "3.1{bs}a", u"3。あ");
        typed("digit decimal retype", "3.1{bs}4", u"3.4");
        typed("digit other symbols", "12:30", u"12:30");
        typed("kana period digit", "a.1", u"あ。1");
        s.options.punct = 1;
        typed("digit period fullwidth", "100.", u"100．");
        typed("digit decimal fullwidth punct", "3.14", u"3.14");
        s.options.punct = 0;
        s.options.half_symbols = u".";
        typed("digit period half symbol", "100.", u"100.");
        s.options.half_symbols.clear();
        KeyEvent np;   // テンキーの数字でも小数になる
        np.key = Key::Char;
        np.raw = true;
        np.ch = u'3';
        s.press(np);
        keys(s, ".");
        np.ch = u'5';
        s.press(np);
        typed("numpad digits, main period", "", u"3.5");
        // 行の先頭の番号 (2 桁まで) の . は半角のまま
        typed("mid line short number", "50.", u"50。");
        typed("mid line number kana", "1.a", u"1。あ");
        for (const char16_t* l : {u"", u"りんご\r", u"りんご\n", u"りんご\r\n  ", u"\u3000"}) {
            left = l;
            typed("list number", "1.a", u"1.あ");
            typed("list number only", "1.", u"1.");
            typed("list number two digits", "10.a", u"10.あ");
            typed("line head three digits", "100.", u"100。");
            typed("line head decimal then period", "3.14.", u"3.14。");
            typed("line head comma", "1,a", u"1、あ");
            typed("list number backspace", "1.5{bs}a", u"1.あ");
        }
        typed("list then sentence number", "1.a50.", u"1.あ50。");
        keys(s, "a{sp}0.{enter}");   // 変換中に続けて打った数字 (0 は候補の番号にならない) は行の先頭ではない
        {
            const u16 got = s.take_commit();
            expect("number after convert", got.size() >= 2 ? got.substr(got.size() - 2) : got, u"0。");
        }
    }

    // ---- ユーザー辞書の英字の語: 読みを空にして登録すると、綴りどおりに打ったとき候補の 2 番目に出る
    {
        std::string err = dict.add(u"", u"ShuntiLettuce", "noun", "");
        if (!err.empty()) { printf("FAIL latin user word add: %s\n", err.c_str()); failures++; }
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        keys(s, "shuntilettuce");
        const auto& cs = s.view().cands;
        if (cs.size() >= 2 && (cs[0] == u"ShuntiLettuce" || cs[1] == u"ShuntiLettuce")) printf("ok   latin user word top 2: %s / %s\n", u8(cs[0]).c_str(), u8(cs[1]).c_str());
        else { printf("FAIL latin user word not 2nd (%d cands)\n", int(cs.size())); failures++; }
        keys(s, "{esc}");
        dict.remove(u"shuntilettuce", u"ShuntiLettuce");
        // 大文字で打ち始めた英単語 (12/06 ユーザー「Revolution と大文字小文字を意図的に混ぜて…evolution だけが IME に渡されて」):
        // 大文字の後を英字にする設定 (caps_alpha) がオフでも、打った大文字小文字のまま候補に出る
        {
            s.options.caps_alpha = false;
            keys(s, "Revolution");
            const auto cr = s.view().cands;
            const bool comp = s.composing();
            const auto at = std::find(cr.begin(), cr.end(), u16(u"Revolution"));
            if (comp && at == cr.begin()) printf("ok   capital latin word Revolution: rank %d\n", int(at - cr.begin()) + 1);
            else {
                printf("FAIL capital latin word Revolution: composing %d reading [%s] 候補 %d 個:", comp, u8(s.view().typed).c_str(), int(cr.size()));
                for (size_t q = 0; q < cr.size() && q < 8; q++) printf(" %s", u8(cr[q]).c_str());
                printf("\n");
                failures++;
            }
            keys(s, "{esc}{esc}");
            keys(s, "reVOLution");   // 打った大文字小文字のまま
            const auto cm = s.view().cands;
            if (std::find(cm.begin(), cm.begin() + std::min<size_t>(3, cm.size()), u16(u"reVOLution")) != cm.begin() + std::min<size_t>(3, cm.size()))
                printf("ok   capital latin word keeps typed case: reVOLution\n");
            else { printf("FAIL capital latin word typed case: 1st %s\n", cm.empty() ? "" : u8(cm[0]).c_str()); failures++; }
            keys(s, "{esc}{esc}");
            // リアルタイム変換の見え方 (12/06 ユーザーの画面: Revolutいおn・airぽds。末尾が打ちかけのとき 1 打前の変換を見せていた)
            const bool ld = s.options.live_display;
            s.options.live_display = true;
            for (const auto& [k, want] : std::vector<std::pair<std::string, u16>>{{"Revolution", u"Revolution"}, {"AirPods", u"AirPods"}, {"airpods", u"AirPods"}, {"revolution", u"revolution"}}) {
                keys(s, k);
                const u16 shown = s.view().text;
                if (shown == want) printf("ok   live display latin word %s\n", k.c_str());
                else {
                    printf("FAIL live display latin word %s: shown [%s] typed [%s] 候補:", k.c_str(), u8(shown).c_str(), u8(s.view().typed).c_str());
                    for (size_t q = 0; q < s.view().cands.size() && q < 5; q++) printf(" %s", u8(s.view().cands[q]).c_str());
                    printf("\n");
                    failures++;
                }
                keys(s, "{esc}{esc}");
            }
            s.options.live_display = ld;
        }
        // 記号を含む英字の語 (12/06 ユーザー「node.jsも当てた方がいい」「アンダーバーとかも」「/*@:;,\_|!"#$%&'といったメジャーな記号も入れよう」): 綴りどおりに打つと候補に出る
        for (const auto& [w, k] : std::vector<std::pair<u16, std::string>>{{u"Node.js", "node.js"}, {u"C++", "c++"}, {u"user_name", "user_name"}, {u"C#", "c#"}, {u"Wi-Fi", "wi-fi"},
                {u"Q&A", "q&a"}, {u"Yahoo!", "yahoo!"}, {u"A/B", "a/b"}, {u"Don't", "don't"}, {u"US$", "us$"}, {u"50%OFF", "50%off"},
                {u"re:Invent", "re:invent"}, {u"STEINS;GATE", "steins;gate"}, {u"DECO*27", "deco*27"}, {u"Co.,Ltd", "co.,ltd"},
                {u"T・M・Revolution", "t/m/revolution"}, {u"AT・X", "at/x"},
                {u"L'Arc～en～Ciel", "l'arc~en~ciel"}, {u"Ayu〜Mi", "ayu~mi"}, {u"Shuntica", "shuntica"}, {u"zxqvword", "zxqvword"}}) {   // ~ は 12/06 ユーザー「~は含める」
            std::string e2 = dict.add(u"", w, "noun", "");
            if (!e2.empty()) { printf("FAIL latin symbol word add %s: %s\n", k.c_str(), e2.c_str()); failures++; continue; }
            keys(s, k.c_str());
            const auto c5 = s.view().cands;
            const auto at = std::find(c5.begin(), c5.end(), w);
            if (at != c5.end() && at - c5.begin() < 3) printf("ok   latin symbol word %s: rank %d\n", u8(w).c_str(), int(at - c5.begin()) + 1);
            else {
                printf("FAIL latin symbol word %s: 1st %s (辞書で引くと [%s]、候補 %d 個:", u8(w).c_str(), c5.empty() ? "" : u8(c5[0]).c_str(),
                       u8(dict.latin_find(latin_key(w))).c_str(), int(c5.size()));
                for (auto& x : c5) printf(" %s", u8(x).c_str());
                printf(")\n");
                failures++;
            }
            keys(s, "{esc}");
            u16 low;
            for (char16_t c : w) low.push_back(c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c);
            dict.remove(low, w);
        }
        {   // ラティスの英字 (2026-11-05): かなの途中で終わる英字の語 (minecraft|apuri)・l で打った語 (lettuce -> ぇっつせ)
            auto has = [](const std::vector<u16>& v, const u16& w) { return std::find(v.begin(), v.end(), w) != v.end(); };
            keys(s, "minecraftapuri");
            const auto c3 = s.view().cands;
            if (has(c3, u"minecraftアプリ")) printf("ok   latin mid-kana: %s (rank %d)\n", u8(c3[0]).c_str(), int(std::find(c3.begin(), c3.end(), u16(u"minecraftアプリ")) - c3.begin()) + 1);
            else { printf("FAIL latin mid-kana: %s\n", c3.empty() ? "" : u8(c3[0]).c_str()); failures++; }
            keys(s, "{esc}");
            keys(s, "lettuce");
            const auto c4 = s.view().cands;
            if (has(c4, u"lettuce")) printf("ok   latin l: %s (rank %d)\n", u8(c4[0]).c_str(), int(std::find(c4.begin(), c4.end(), u16(u"lettuce")) - c4.begin()) + 1);
            else { printf("FAIL latin l: %s\n", c4.empty() ? "" : u8(c4[0]).c_str()); failures++; }
            keys(s, "{esc}");
        }
        keys(s, "openai");   // 辞書の大文字の混ざる英字の語も 2 番目に
        const auto& c2 = s.view().cands;
        if (c2.size() >= 2 && (c2[0] == u"OpenAI" || c2[1] == u"OpenAI")) printf("ok   dict latin word top 2: %s / %s\n", u8(c2[0]).c_str(), u8(c2[1]).c_str());
        else { printf("FAIL dict latin word not 2nd (%d cands)\n", int(c2.size())); failures++; }
        const auto first = [&](const char* typed, const u16& want) {   // 変換した 1 位の文
            s.cancel();
            keys(s, typed);
            keys(s, "{sp}");
            const u16 got = s.view().text;
            if (got == want) printf("ok   latin first %s\n", typed);
            else { printf("FAIL latin first %s: got [%s]\n", typed, u8(got).c_str()); failures++; }
        };
        first("line", u"LINE");   // もう 1 位の英字の語は 2 番目に下げない (ぃね・ヨウツベ にならない)
        first("youtube", u"YouTube");
        conv.set_latin_mid2(true);   // 今のモデルでアプリが使う設定
        conv.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        first("reactnohookwokakikaeta", u"reactのhookを書き換えた");   // かなにならなかった k は「を」と別のキー (hookwo を残さない)
        s.cancel();
        conv.set_latin_mid2(false);
        conv.open(lex.data(), lex.size(), model.data(), model.size(), 1);
        keys(s, "{esc}");
        keys(s, "openainohougaii");   // 文の途中の英字の語: キーの並びを渡して網に入れる (順位はモデル次第なので表示だけ)
        {
            int at = -1;
            const auto& c3 = s.view().cands;
            for (size_t i = 0; i < c3.size(); i++) if (c3[i].find(u"OpenAI") != u16::npos) { at = int(i); break; }
            printf("     probe openai in sentence: 1st %s, OpenAI at %d\n", c3.empty() ? "" : u8(c3[0]).c_str(), at);
        }
        keys(s, "{esc}");
    }

    // ---- 打ちすぎた字を消してもキーの並びを使い続ける (英字が出なくならない) / 長く打っても前の打ち間違いの直しが消えない
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.live_display = true;
        keys(s, "minecraftt{bs}{enter}");
        {   // 英字が出ればよい (辞書の書き方 Minecraft でも、打ったまま minecraft でも)
            const u16 got = s.take_commit();
            if (got == u"Minecraft" || got == u"minecraft") printf("ok   latin after backspace: %s\n", u8(got).c_str());
            else { printf("FAIL latin after backspace: got [%s]\n", u8(got).c_str()); failures++; }
        }
        keys(s, "yorosikuonegaisimasu{enter}");
        u16 base = s.take_commit();
        keys(s, "yorisikuonegaisimasu{enter}");
        u16 short_typo = s.take_commit();
        keys(s, "yorisikuonegaisimasukyouhaiitenkidesunesanponiikimasenka{sp}");
        bool long_offered = false;   // 1 位にしなくても、直した候補が出ていればよい (どれを 1 位にするかはモデル次第。S9 は打った方を 1 位に)
        for (auto& x : s.view().cands) long_offered = long_offered || x.compare(0, 4, u"よろしく") == 0;
        keys(s, "{enter}");
        u16 long_typo = s.take_commit();
        printf("     typo short: %s / long: %s\n", u8(short_typo).c_str(), u8(long_typo).c_str());
        if (short_typo.compare(0, 4, u"よろしく") == 0 && long_typo.compare(0, 4, u"よろしく") != 0 && !long_offered) {
            printf("FAIL typo correction lost when typing longer\n");
            failures++;
        }
        (void)base;
    }

    // ---- 大文字で英字のまま (caps_alpha) を切ると、大文字も小文字と同じくローマ字になる
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.caps_alpha = true;
        keys(s, "Kyou{enter}");
        expect("caps alpha on", s.take_commit(), u"Kyou");
        s.options.caps_alpha = false;
        keys(s, "IMEwotukau{enter}");
        expect("caps alpha off", s.take_commit(), u"IMEをつかう");
        keys(s, "IMEwotukau{sp}{enter}");   // 変換しても大文字の英字は変わらない
        {
            u16 got = s.take_commit();
            if (got.compare(0, 4, u"IMEを") == 0) printf("ok   caps alpha off convert: %s\n", u8(got).c_str());
            else { printf("FAIL caps alpha off convert: %s\n", u8(got).c_str()); failures++; }
        }
    }

    // ---- #75: 英数キーで入力中に英字をそのまま混ぜ、もう一度でかなに戻す
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        s.options.caps_alpha = false;
        keys(s, "G{eisu}itHub{eisu}wo");
        expect("eisu inline view", s.view().text, u"GitHubを");
        if (s.pending_unconverted()) printf("ok   eisu pending unconverted\n");
        else { printf("FAIL eisu pending unconverted\n"); failures++; }
        keys(s, "{sp}");
        {
            const auto& cs = s.view().cands;
            if (!cs.empty() && cs[0] == u"GitHubを") printf("ok   eisu conversion top GitHubを\n");
            else {
                printf("FAIL eisu conversion top: %s\n", cs.empty() ? "" : u8(cs[0]).c_str());
                failures++;
            }
        }
        keys(s, "{enter}");
        expect("eisu commit GitHubを", s.take_commit(), u"GitHubを");
        s.options.caps_alpha = true;
        keys(s, "GitHub{eisu}wo");
        expect("eisu ends caps alpha run", s.view().text, u"GitHubを");
        keys(s, "{esc}{esc}");
    }

    // ---- #81: 未変換の打ちかけを保持する (フォーカス移動の持ち越し用)
    {
        Composer s(&conv, &learning, &dict);
        s.options.live_commit = false;
        s.options.private_mode = true;
        keys(s, "k");
        if (s.pending_unconverted() && s.view().text == u"k") printf("ok   pending unconverted k\n");
        else { printf("FAIL pending unconverted k: [%s]\n", u8(s.view().text).c_str()); failures++; }
        keys(s, "a");
        expect("pending continues", s.view().text, u"か");
        keys(s, "{esc}{esc}");
        keys(s, "ka{sp}");
        if (!s.pending_unconverted()) printf("ok   converted not pending\n");
        else { printf("FAIL converted not pending\n"); failures++; }
        keys(s, "{esc}{esc}");
    }

    {   // 書き方の癖 (style.h): 覚えた書き方に 1 位を入れ替える。記録が少ない・半々なら入れ替えない
        StyleModel sm;
        sm.set_variants("できない\t出来ない\t出来る\t1\nこと\t事\t事\t2\n");
        Conversion c;
        c.cands = {u"今日はできないこと", u"今日は出来ないこと"};
        c.words = {{u"きょう", u"今日"}, {u"は", u"は"}, {u"できない", u"できない"}, {u"こと", u"こと"}};
        Conversion c0 = c;
        expect("restyle: no record", sm.restyle(u"", c0) ? c0.cands[0] : u"(そのまま)", u"(そのまま)");
        StyleLog log(work / "style.json");
        log.clear();
        const auto w = sm.weight_of(u"");
        for (int i = 0; i < 3; i++) log.record(u"出来ない", w);
        sm.set_counts(log.counts());
        Conversion c1 = c;
        sm.restyle(u"", c1);
        expect("restyle: kanji learned", c1.cands[0], u"今日は出来ないこと");
        expect("restyle: original kept 2nd", c1.cands.size() > 1 ? c1.cands[1] : u"", u"今日はできないこと");
        expect("restyle: words follow", c1.words[2].surface, u"出来ない");
        Conversion c3;   // 網が でき|ない と 2 語に分けても、つないで表を引く (S8 の網)
        c3.cands = {u"それはできない"};
        c3.words = {{u"それ", u"それ"}, {u"は", u"は"}, {u"でき", u"でき"}, {u"ない", u"ない"}};
        sm.restyle(u"", c3);
        expect("restyle: joined words", c3.cands[0], u"それは出来ない");
        for (int i = 0; i < 3; i++) log.record(u"できない", w);
        sm.set_counts(log.counts());
        Conversion c2 = c;
        expect("restyle: split record stays", sm.restyle(u"", c2) ? c2.cands[0] : u"(そのまま)", u"(そのまま)");
        std::string bin;   // 判定器: 学習したときの確率と同じ (int8 にした分のずれは 0.03 まで)
        std::ifstream f(fs::path(argv[1]).parent_path() / "kkc_register.bin", std::ios::binary);
        bin.assign(std::istreambuf_iterator<char>(f), {});
        if (!sm.set_register(bin)) { printf("FAIL register: kkc_register.bin を読めない\n"); failures++; }
        for (auto [ctx, p1] : std::vector<std::pair<u16, float>>{{u"日本の漫画家。鹿児島県出身。", .0554f}, {u"それマジで草www", .9805f}, {u"お世話になっております。", .0113f}}) {
            const float got = sm.register_of(ctx)[1];
            if (std::abs(got - p1) <= .03f) printf("ok   register %s: %.3f\n", u8(ctx).c_str(), got);
            else { printf("FAIL register %s: %.3f (Python %.3f)\n", u8(ctx).c_str(), got, p1); failures++; }
        }
        StyleLog again(work / "style.json");
        expect("style log reload", again.counts().count(u"出来ない") && again.counts().at(u"出来ない").n == 3 ? u"3" : u"?", u"3");
    }

    {   // 更新の確認: Release の一覧から最新の版と主な変更点を読む (2026-10-28)
        std::ifstream jf(fs::path(__FILE__).parent_path() / "release_test.json", std::ios::binary);
        const std::string json((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
        auto join = [](const std::vector<std::string>& v) { std::string o; for (auto& x : v) o += "[" + x + "]"; return from_utf8(o); };
        ReleaseInfo w = latest_release(json, "windows-v", "shunti-IME-windows-", ".zip");
        expect("release: windows version", from_utf8(w.version), u"0.7.3");
        expect("release: bullets (headings only, until next section)", join(w.changes), u"[書き方][修正]");
        std::string sha;
        for (int i = 0; i < 32; i++) sha += "ab";
        expect("release: sha256 of the matching asset", from_utf8(w.asset_sha256), from_utf8(sha));
        ReleaseInfo l = latest_release(json, "linux-v", "fcitx5-shunti_", ".deb");
        expect("release: hidden list wins", join(l.changes), u"[小数]");
        expect("release: no digest", from_utf8(l.asset_sha256), u"");
        expect("release: older", version_older("0.7.2", "0.7.3") && !version_older("0.7.10", "0.7.9") ? u"ok" : u"ng", u"ok");
    }

    // ---- 未知語学習 (UnknownWordLearner): 断片の組み立てを覚えて候補に出す。削除したら二度と出さない
    {
        auto has = [](const std::vector<u16>& v, const u16& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
        auto unknown = [](const u16&, const u16&) { return false; };

        {
            UnknownWordLearner l;
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown: first assembly counted", l.count(u"あだち", u"足立") == 1 ? u"1" : u"?", u"1");
            expect("unknown: not offered after one assembly", has(l.candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"no");
            expect("unknown: quasi offered after one assembly", has(l.quasi_candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"yes");
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown: offered after two assemblies", has(l.candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"yes");
            expect("unknown: count reaches threshold", l.count(u"あだち", u"足立") == 2 ? u"2" : u"?", u"2");
        }

        {
            UnknownWordLearner l;
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            l.confirm_quasi(u"あだち", u"足立");
            expect("unknown: quasi pick promotes", l.count(u"あだち", u"足立") == 2 && has(l.candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"yes");
        }

        {
            UnknownWordLearner l;
            l.observe(u"かける", u"翔ける", unknown);
            expect("unknown: truncate removes one char", l.truncate() ? u"yes" : u"no", u"yes");
            expect("unknown: truncate removes second char", l.truncate() ? u"yes" : u"no", u"yes");
            l.end_run(unknown);
            expect("unknown: truncated assembly counted", l.count(u"かける", u"翔") == 1 ? u"1" : u"?", u"1");
            l.observe(u"かける", u"翔ける", unknown);
            l.truncate();
            l.truncate();
            l.end_run(unknown);
            expect("unknown: truncated word offered", has(l.candidates(u"かける"), u"翔") ? u"yes" : u"no", u"yes");
        }

        {
            UnknownWordLearner l;
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だ", u"立", unknown);
            l.observe(u"ち", u"翔", unknown);
            expect("unknown: truncate single char returns false", l.truncate() ? u"yes" : u"no", u"no");
            l.end_run(unknown);
            expect("unknown: truncate single char clears whole run", l.count(u"あだ", u"足立") == 0 ? u"0" : u"?", u"0");
        }

        {
            UnknownWordLearner l;
            int known_calls = 0;
            int assembly_calls = 0;
            auto known = [&](const u16& r, const u16& s) {
                known_calls++;
                return r == u"あだち" && s == u"足立";
            };
            l.on_known_assembly = [&](const u16& r, const u16& s) {
                if (r == u"あだち" && s == u"足立") assembly_calls++;
            };
            l.observe(u"あ", u"足", known);
            l.observe(u"だち", u"立", known);
            l.end_run(known);
            expect("unknown: known word not learned", l.count(u"あだち", u"足立") == 0 ? u"0" : u"?", u"0");
            expect("unknown: known assembly notified", assembly_calls == 1 ? u"1" : u"?", u"1");
            expect("unknown: known check called", known_calls == 1 ? u"1" : u"?", u"1");
        }

        {
            UnknownWordLearner l;
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown: learned before delete", has(l.candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"yes");
            expect("unknown: forget removes candidate", l.forget(u"あだち", u"足立") ? u"yes" : u"no", u"yes");
            expect("unknown: deleted candidate not offered", has(l.candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"no");
            expect("unknown: forget missing returns false", l.forget(u"あだち", u"足立") ? u"yes" : u"no", u"no");
        }

        {
            const fs::path f = work / "unknown_words_test.json";
            fs::remove(f);
            UnknownWordLearner a(f);
            a.observe(u"あ", u"足", unknown);
            a.observe(u"だち", u"立", unknown);
            a.end_run(unknown);
            a.observe(u"あ", u"足", unknown);
            a.observe(u"だち", u"立", unknown);
            a.end_run(unknown);
            expect("unknown: save writes file", a.save() ? u"yes" : u"no", u"yes");
            UnknownWordLearner b(f);
            b.refresh();
            expect("unknown: persisted candidate", has(b.candidates(u"あだち"), u"足立") ? u"yes" : u"no", u"yes");
            expect("unknown: persisted count", b.count(u"あだち", u"足立") == 2 ? u"2" : u"?", u"2");
            fs::remove(f);
        }

        {
            UnknownWordLearner l;
            std::vector<bool> confirms;
            l.on_learn = [&](const u16&, const u16&, bool c) { confirms.push_back(c); };
            l.note_abandoned_reading(u"あだち");
            l.observe(u"かける", u"翔ける", unknown);
            l.truncate();
            l.truncate();
            l.end_run(unknown);
            expect("unknown: abandoned cleared after other flush", l.abandoned_reading().empty() ? u"yes" : u"no", u"yes");
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown: abandoned is one-shot after other flush", confirms.size() == 2 && !confirms[0] && !confirms[1] ? u"yes" : u"no", u"yes");
            l.note_abandoned_reading(u"あだち");
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown: abandoned match confirmed", confirms.size() == 3 && confirms[2] ? u"yes" : u"no", u"yes");
            expect("unknown: abandoned cleared after match", l.abandoned_reading().empty() ? u"yes" : u"no", u"yes");
        }

        {
            // 読みを推し量って覚える (A): 消した読みと組み立てた読みが同じ
            UnknownWordLearner l;
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうな");
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: A exact pending",
                   l.has_pending_inferred() && l.pending_inferred().reading == u"おとまちうな" &&
                       l.pending_inferred().surface == u"音街ウナ" && l.pending_inferred().level == Confidence::High ? u"yes" : u"no",
                   u"yes");
            expect("inferred: A exact not learned before confirm",
                   l.count(u"おとまちうな", u"音街ウナ") == 1 && !l.is_inferred(u"おとまちうな", u"音街ウナ") &&
                       l.level(u"おとまちうな", u"音街ウナ") == Confidence::None ? u"yes" : u"no",
                   u"yes");
            expect("inferred: A exact notified", inferred.size() == 1 && inferred[0] == u"おとまちうな|音街ウナ" ? u"yes" : u"no", u"yes");
            expect("inferred: notice text", inferred_notice(u"音街ウナ", u"おとまちうな"), u"「音街ウナ」を「おとまちうな」で覚えますか");
            expect("inferred: A exact confirm", l.confirm_inferred() && !l.has_pending_inferred() ? u"yes" : u"no", u"yes");
            expect("inferred: A exact learned after confirm",
                   l.count(u"おとまちうな", u"音街ウナ") == 2 && l.is_inferred(u"おとまちうな", u"音街ウナ") &&
                       l.level(u"おとまちうな", u"音街ウナ") == Confidence::High && inferred.size() == 1 ? u"yes" : u"no",
                   u"yes");
        }

        {
            // A: 組み立てた断片の読みが違う (打ち直し・切り詰め) でも、表記の辞書の読みで区切れるなら MID
            UnknownWordLearner l;
            l.has_word = [&](const u16& r, const u16& s) { return conv.has_word(r, s); };
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうな");
            l.observe(u"ね", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: A different joined count", l.count(u"ねまちうな", u"音街ウナ") == 1 ? u"1" : u"?", u"1");
            expect("inferred: A different pending",
                   l.has_pending_inferred() && l.pending_inferred().reading == u"おとまちうな" &&
                       l.pending_inferred().surface == u"音街ウナ" && l.pending_inferred().level == Confidence::Mid ? u"yes" : u"no",
                   u"yes");
            expect("inferred: A different not learned before confirm",
                   l.count(u"おとまちうな", u"音街ウナ") == 0 && !l.is_inferred(u"おとまちうな", u"音街ウナ") ? u"yes" : u"no", u"yes");
            expect("inferred: A different notified", inferred.size() == 1 && inferred[0] == u"おとまちうな|音街ウナ" ? u"yes" : u"no", u"yes");
            expect("inferred: A different confirm", l.confirm_inferred() ? u"yes" : u"no", u"yes");
            expect("inferred: A different abandoned learned",
                   l.count(u"おとまちうな", u"音街ウナ") == 1 && l.is_inferred(u"おとまちうな", u"音街ウナ") &&
                       !l.is_inferred(u"ねまちうな", u"音街ウナ") && l.level(u"おとまちうな", u"音街ウナ") == Confidence::Mid ? u"yes" : u"no",
                   u"yes");
        }

        {
            // MID: 合わない字が全体で 1 字までなら推し量って覚える (2 字なら LOW)
            UnknownWordLearner l;
            l.has_word = [&](const u16& r, const u16& s) { return conv.has_word(r, s); };
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうなあ");
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: MID one unmatched pending",
                   l.has_pending_inferred() && l.pending_inferred().reading == u"おとまちうなあ" &&
                       l.pending_inferred().level == Confidence::Mid && l.count(u"おとまちうなあ", u"音街ウナ") == 0 &&
                       !l.is_inferred(u"おとまちうなあ", u"音街ウナ") ? u"yes" : u"no",
                   u"yes");
            expect("inferred: MID one unmatched notified", inferred.size() == 1 && inferred[0] == u"おとまちうなあ|音街ウナ" ? u"yes" : u"no", u"yes");
            expect("inferred: MID one unmatched confirm", l.confirm_inferred() ? u"yes" : u"no", u"yes");
            expect("inferred: MID one unmatched learned",
                   l.level(u"おとまちうなあ", u"音街ウナ") == Confidence::Mid && l.is_inferred(u"おとまちうなあ", u"音街ウナ") &&
                       l.count(u"おとまちうなあ", u"音街ウナ") == 1 ? u"yes" : u"no",
                   u"yes");

            UnknownWordLearner m;
            m.has_word = [&](const u16& r, const u16& s) { return conv.has_word(r, s); };
            std::vector<u16> m_inferred;
            m.on_inferred = [&](const u16& r, const u16& s) { m_inferred.push_back(r + u"|" + s); };
            m.note_abandoned_reading(u"おとまちうなあい");
            m.observe(u"おと", u"音", unknown);
            m.observe(u"まち", u"街", unknown);
            m.observe(u"うな", u"ウナ", unknown);
            m.end_run(unknown);
            expect("inferred: MID two unmatched becomes LOW quasi only", m.level(u"おとまちうなあい", u"音街ウナ") == Confidence::Low &&
                       !has(m.candidates(u"おとまちうなあい"), u"音街ウナ") && has(m.quasi_candidates(u"おとまちうなあい"), u"音街ウナ") ? u"yes" : u"no", u"yes");
            expect("inferred: MID two unmatched not learned", m.count(u"おとまちうなあい", u"音街ウナ") == 1 && !m.is_inferred(u"おとまちうなあい", u"音街ウナ") && m_inferred.empty() ? u"yes" : u"no", u"yes");
        }

        {
            // LOW: 長さと時間の手がかりだけなら学習せず準候補にだけ出し、選んだら学習して知らせる
            UnknownWordLearner l;
            l.has_word = [&](const u16& r, const u16& s) { return conv.has_word(r, s); };
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうな");
            l.observe(u"か", u"火", unknown);
            l.observe(u"みず", u"水", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: LOW quasi only", l.level(u"おとまちうな", u"火水ウナ") == Confidence::Low &&
                       !has(l.candidates(u"おとまちうな"), u"火水ウナ") && has(l.quasi_candidates(u"おとまちうな"), u"火水ウナ") ? u"yes" : u"no", u"yes");
            expect("inferred: LOW not learned", l.count(u"おとまちうな", u"火水ウナ") == 1 && !l.is_inferred(u"おとまちうな", u"火水ウナ") && inferred.empty() ? u"yes" : u"no", u"yes");
            expect("inferred: LOW joined still counted", l.count(u"かみずうな", u"火水ウナ") == 1 ? u"1" : u"?", u"1");
            // もう一度 LOW に当てても準候補のまま (選ばない限り学習しない)
            l.note_abandoned_reading(u"おとまちうな");
            l.observe(u"か", u"火", unknown);
            l.observe(u"みず", u"水", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: LOW repeat stays quasi", l.count(u"おとまちうな", u"火水ウナ") == 1 &&
                       !has(l.candidates(u"おとまちうな"), u"火水ウナ") && has(l.quasi_candidates(u"おとまちうな"), u"火水ウナ") && inferred.empty() ? u"yes" : u"no", u"yes");
            // 準候補を選んだら学習して知らせる
            l.confirm_quasi(u"おとまちうな", u"火水ウナ");
            expect("inferred: LOW picked learned", l.count(u"おとまちうな", u"火水ウナ") == 2 && has(l.candidates(u"おとまちうな"), u"火水ウナ") ? u"yes" : u"no", u"yes");
            expect("inferred: LOW picked flagged", l.is_inferred(u"おとまちうな", u"火水ウナ") && l.level(u"おとまちうな", u"火水ウナ") == Confidence::Low ? u"yes" : u"no", u"yes");
            expect("inferred: LOW picked notified", inferred.size() == 1 && inferred[0] == u"おとまちうな|火水ウナ" ? u"yes" : u"no", u"yes");
        }

        {
            // A: 60 秒を過ぎたら推し量らない
            UnknownWordLearner l;
            std::chrono::steady_clock::time_point t{};
            l.now = [&] { return t; };
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうな");
            t += std::chrono::seconds(61);
            l.observe(u"ね", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: A old abandoned not learned", l.count(u"おとまちうな", u"音街ウナ") == 0 ? u"0" : u"?", u"0");
            expect("inferred: A old abandoned not flagged", l.is_inferred(u"おとまちうな", u"音街ウナ") || !inferred.empty() ? u"yes" : u"no", u"no");
        }

        {
            // A: 間に別の確定があったら推し量らない
            UnknownWordLearner l;
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうな");
            l.note_commit();
            l.observe(u"ね", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: A after other commit not learned", l.count(u"おとまちうな", u"音街ウナ") == 0 ? u"0" : u"?", u"0");
            expect("inferred: A after other commit not flagged", l.is_inferred(u"おとまちうな", u"音街ウナ") || !inferred.empty() ? u"yes" : u"no", u"no");
        }

        {
            // B: 文の途中で消した残りの読み。厳密に先頭が合うときだけ推し量る
            UnknownWordLearner l;
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_deleted_tail(u"おとまちうなのこり");
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: B strict prefix pending",
                   l.has_pending_inferred() && l.pending_inferred().reading == u"おとまちうな" &&
                       l.pending_inferred().surface == u"音街ウナ" && l.pending_inferred().level == Confidence::High ? u"yes" : u"no",
                   u"yes");
            expect("inferred: B strict prefix not learned before confirm",
                   l.count(u"おとまちうな", u"音街ウナ") == 1 && !l.is_inferred(u"おとまちうな", u"音街ウナ") ? u"yes" : u"no", u"yes");
            expect("inferred: B strict prefix notified", inferred.size() == 1 && inferred[0] == u"おとまちうな|音街ウナ" ? u"yes" : u"no", u"yes");
            expect("inferred: B strict prefix confirm", l.confirm_inferred() ? u"yes" : u"no", u"yes");
            expect("inferred: B strict prefix learned",
                   l.count(u"おとまちうな", u"音街ウナ") == 2 && l.is_inferred(u"おとまちうな", u"音街ウナ") &&
                       l.level(u"おとまちうな", u"音街ウナ") == Confidence::High ? u"yes" : u"no",
                   u"yes");
            UnknownWordLearner n;
            n.note_deleted_tail(u"おとまちうなのこり");
            n.observe(u"ね", u"音", unknown);
            n.observe(u"まち", u"街", unknown);
            n.observe(u"うな", u"ウナ", unknown);
            n.end_run(unknown);
            expect("inferred: B not matching tail not learned", n.count(u"ねまちうな", u"音街ウナ") == 1 && !n.is_inferred(u"ねまちうな", u"音街ウナ") ? u"yes" : u"no", u"yes");

            UnknownWordLearner d;
            d.has_word = [&](const u16& r, const u16& s) { return conv.has_word(r, s); };
            std::vector<u16> d_inferred;
            d.on_inferred = [&](const u16& r, const u16& s) { d_inferred.push_back(r + u"|" + s); };
            d.note_deleted_tail(u"おとまちうなのこり");
            d.observe(u"ね", u"音", unknown);
            d.observe(u"まち", u"街", unknown);
            d.observe(u"うな", u"ウナ", unknown);
            d.end_run(unknown);
            expect("inferred: B dictionary tail pending",
                   d.has_pending_inferred() && d.pending_inferred().reading == u"おとまちうな" &&
                       d.pending_inferred().surface == u"音街ウナ" && d.pending_inferred().level == Confidence::Mid &&
                       d.count(u"おとまちうな", u"音街ウナ") == 0 && !d.is_inferred(u"おとまちうな", u"音街ウナ") ? u"yes" : u"no",
                   u"yes");
            expect("inferred: B dictionary tail notified", d_inferred.size() == 1 && d_inferred[0] == u"おとまちうな|音街ウナ" ? u"yes" : u"no", u"yes");
            expect("inferred: B dictionary tail confirm", d.confirm_inferred() ? u"yes" : u"no", u"yes");
            expect("inferred: B dictionary tail learned",
                   d.count(u"おとまちうな", u"音街ウナ") == 1 && d.is_inferred(u"おとまちうな", u"音街ウナ") &&
                       d.level(u"おとまちうな", u"音街ウナ") == Confidence::Mid ? u"yes" : u"no",
                   u"yes");
            // キャンセル: 推し量った読みでは覚えない (組み立てた方の回数は残る)
            UnknownWordLearner e;
            e.has_word = [&](const u16& r, const u16& s) { return conv.has_word(r, s); };
            e.note_deleted_tail(u"おとまちうなのこり");
            e.observe(u"ね", u"音", unknown);
            e.observe(u"まち", u"街", unknown);
            e.observe(u"うな", u"ウナ", unknown);
            e.end_run(unknown);
            expect("inferred: cancel pending exists", e.has_pending_inferred() ? u"yes" : u"no", u"yes");
            e.cancel_inferred();
            expect("inferred: cancel drops proposal", !e.has_pending_inferred() && e.count(u"おとまちうな", u"音街ウナ") == 0 &&
                       !e.is_inferred(u"おとまちうな", u"音街ウナ") ? u"yes" : u"no",
                   u"yes");
            // 編集: 直した (読み, 表記) を覚える (元の提案は覚えない)
            UnknownWordLearner f;
            f.note_abandoned_reading(u"おとまちうな");
            f.observe(u"おと", u"音", unknown);
            f.observe(u"まち", u"街", unknown);
            f.observe(u"うな", u"ウナ", unknown);
            f.end_run(unknown);
            expect("inferred: edit pending exists", f.has_pending_inferred() ? u"yes" : u"no", u"yes");
            expect("inferred: edit confirm", f.confirm_inferred(u"おとまち", u"音街") ? u"yes" : u"no", u"yes");
            expect("inferred: edit learned edited pair",
                   f.count(u"おとまち", u"音街") == 1 && f.is_inferred(u"おとまち", u"音街") &&
                       f.level(u"おとまち", u"音街") == Confidence::High && !f.is_inferred(u"おとまちうな", u"音街ウナ") &&
                       !f.has_pending_inferred() ? u"yes" : u"no",
                   u"yes");
        }

        {
            // 未知語を覚える (設定) がオフなら、組み立ての観察・学習・提案・候補出しをしない。保存した語はオンに戻すと復活する
            UnknownWordLearner l;
            l.learn = false;
            std::vector<u16> inferred;
            int learned = 0;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.on_learn = [&](const u16&, const u16&, bool) { learned++; };
            l.note_abandoned_reading(u"おとまちうな");
            l.note_deleted_tail(u"おとまちうなのこり");
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("unknown: setting off no proposal or learn callback",
                   inferred.empty() && learned == 0 && !l.has_pending_inferred() ? u"yes" : u"no", u"yes");
            l.learn = true;
            l.refresh();
            expect("unknown: setting off does not learn run",
                   l.count(u"おとまちうな", u"音街ウナ") == 0 && l.quasi_candidates(u"おとまちうな").empty() &&
                       l.candidates(u"おとまちうな").empty() && !l.has_pending_inferred() ? u"yes" : u"no",
                   u"yes");
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("unknown: setting on learns as before", has(l.candidates(u"おとまちうな"), u"音街ウナ") ? u"yes" : u"no", u"yes");
            l.learn = false;
            expect("unknown: setting off hides learned candidates",
                   l.candidates(u"おとまちうな").empty() && l.quasi_candidates(u"おとまちうな").empty() &&
                       l.count(u"おとまちうな", u"音街ウナ") == 0 && l.level(u"おとまちうな", u"音街ウナ") == Confidence::None ? u"yes" : u"no",
                   u"yes");
            l.learn = true;
            l.refresh();
            expect("unknown: setting back on restores learned candidates",
                   has(l.candidates(u"おとまちうな"), u"音街ウナ") ? u"yes" : u"no", u"yes");
        }

        {
            // 設定がオフなら A・B の推し量りをしない
            UnknownWordLearner l;
            l.infer = false;
            std::vector<u16> inferred;
            l.on_inferred = [&](const u16& r, const u16& s) { inferred.push_back(r + u"|" + s); };
            l.note_abandoned_reading(u"おとまちうな");
            l.note_deleted_tail(u"おとまちうなのこり");
            l.observe(u"おと", u"音", unknown);
            l.observe(u"まち", u"街", unknown);
            l.observe(u"うな", u"ウナ", unknown);
            l.end_run(unknown);
            expect("inferred: setting off counts only joined", l.count(u"おとまちうな", u"音街ウナ") == 1 ? u"1" : u"?", u"1");
            expect("inferred: setting off no flag or notice", l.is_inferred(u"おとまちうな", u"音街ウナ") || !inferred.empty() ? u"yes" : u"no", u"no");
            Settings s;
            expect("inferred: setting default on", s.infer_readings ? u"yes" : u"no", u"yes");
            s.infer_readings = false;
            save_settings(work / "infer_settings.json", s);
            Settings r;
            load_settings(work / "infer_settings.json", r);
            expect("inferred: setting saved off", !r.infer_readings ? u"yes" : u"no", u"yes");
            Settings u;
            expect("unknown: learn setting default on", u.learn_unknown_words ? u"yes" : u"no", u"yes");
            u.learn_unknown_words = false;
            save_settings(work / "learn_unknown_settings.json", u);
            Settings ur;
            load_settings(work / "learn_unknown_settings.json", ur);
            expect("unknown: learn setting saved off", !ur.learn_unknown_words ? u"yes" : u"no", u"yes");
        }

        {
            // 推し量った印を保存して読み直す
            const fs::path f = work / "unknown_words_inferred_test.json";
            fs::remove(f);
            UnknownWordLearner a(f);
            a.note_abandoned_reading(u"おとまちうな");
            a.observe(u"おと", u"音", unknown);
            a.observe(u"まち", u"街", unknown);
            a.observe(u"うな", u"ウナ", unknown);
            a.end_run(unknown);
            expect("inferred: pending before save", a.has_pending_inferred() && !a.is_inferred(u"おとまちうな", u"音街ウナ") ? u"yes" : u"no", u"yes");
            a.confirm_inferred();
            expect("inferred: saved inferred flag", a.save() ? u"yes" : u"no", u"yes");
            UnknownWordLearner b(f);
            b.refresh();
            expect("inferred: persisted flag", b.is_inferred(u"おとまちうな", u"音街ウナ") && b.count(u"おとまちうな", u"音街ウナ") == 2 ? u"yes" : u"no", u"yes");
            expect("inferred: persisted level", b.level(u"おとまちうな", u"音街ウナ") == Confidence::High ? u"high" : u"?", u"high");
            fs::remove(f);
        }

        {
            // 未知語学習で覚えた語は、ユーザー辞書の「未知語」パックに入れる。
            const fs::path udf = work / "unknown_pack_dict.json";
            const fs::path uf = work / "unknown_pack_words.json";
            std::error_code ec;
            fs::remove(udf, ec);
            fs::remove(uf, ec);
            UserDict ud(udf);
            const int added = ud.add_missing({{u"あだち", u"足立"}, {u"あだち", u"足立"}}, UNKNOWN_WORD_PACK);
            expect("unknown pack: add missing once", added == 1 ? u"1" : u"?", u"1");
            expect("unknown pack: pack name and noun",
                   ud.entries().size() == 1 && ud.entries()[0].pack == "未知語" && ud.entries()[0].pos == "noun" ? u"yes" : u"no", u"yes");
            expect("unknown pack: existing manual entry skipped",
                   ud.add(u"みしゅう", u"未収", "noun", "", "ゲーム").empty() &&
                           ud.add_missing({{u"みしゅう", u"未収"}}, UNKNOWN_WORD_PACK) == 0 ? u"yes" : u"no",
                   u"yes");
            expect("unknown pack: remove only from 未知語",
                   !ud.remove_from_pack(u"あだち", u"足立", "ゲーム") && ud.remove_from_pack(u"あだち", u"足立", UNKNOWN_WORD_PACK) ? u"yes" : u"no", u"yes");
            UserDict again(udf);
            again.refresh();
            expect("unknown pack: other pack stays and entry persisted",
                   again.entries().size() == 1 && again.entries()[0].pack == "ゲーム" ? u"yes" : u"no", u"yes");
            fs::remove(udf, ec);

            // しきい値に届いたとき・新語追加を確認したときに登録へ渡す (設定オフなら渡さない)
            std::vector<u16> regs;
            auto reg = [&](const std::vector<std::pair<u16, u16>>& items) {
                for (auto& it : items) regs.push_back(it.first + u"|" + it.second);
            };
            UnknownWordLearner l(uf);
            l.on_register = reg;
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown pack: not registered after one assembly", regs.empty() ? u"yes" : u"no", u"yes");
            l.observe(u"あ", u"足", unknown);
            l.observe(u"だち", u"立", unknown);
            l.end_run(unknown);
            expect("unknown pack: registered at threshold", regs.size() == 1 && regs[0] == u"あだち|足立" ? u"yes" : u"no", u"yes");

            regs.clear();
            UnknownWordLearner l2;
            l2.on_register = reg;
            l2.note_abandoned_reading(u"おとまちうな");
            l2.observe(u"おと", u"音", unknown);
            l2.observe(u"まち", u"街", unknown);
            l2.observe(u"うな", u"ウナ", unknown);
            l2.end_run(unknown);
            l2.confirm_inferred();
            expect("unknown pack: confirmed proposal registered", regs.size() == 1 && regs[0] == u"おとまちうな|音街ウナ" ? u"yes" : u"no", u"yes");

            regs.clear();
            UnknownWordLearner l3;
            l3.on_register = reg;
            l3.note_abandoned_reading(u"おとまちうな");
            l3.observe(u"おと", u"音", unknown);
            l3.observe(u"まち", u"街", unknown);
            l3.observe(u"うな", u"ウナ", unknown);
            l3.end_run(unknown);
            l3.confirm_inferred(u"おとまち", u"音街");
            expect("unknown pack: edited confirmation registered", regs.size() == 1 && regs[0] == u"おとまち|音街" ? u"yes" : u"no", u"yes");

            regs.clear();
            UnknownWordLearner l4;
            l4.on_register = reg;
            l4.observe(u"あ", u"足", unknown);
            l4.observe(u"だち", u"立", unknown);
            l4.end_run(unknown);
            l4.confirm_quasi(u"あだち", u"足立");
            expect("unknown pack: quasi pick registered", regs.size() == 1 && regs[0] == u"あだち|足立" ? u"yes" : u"no", u"yes");

            regs.clear();
            UnknownWordLearner off;
            off.on_register = reg;
            off.learn = false;
            off.observe(u"あ", u"足", unknown);
            off.observe(u"だち", u"立", unknown);
            off.end_run(unknown);
            off.observe(u"あ", u"足", unknown);
            off.observe(u"だち", u"立", unknown);
            off.end_run(unknown);
            expect("unknown pack: setting off stops registration", regs.empty() ? u"yes" : u"no", u"yes");
            fs::remove(uf, ec);
        }

        {
            // 読み込み時の移行: すでに学習済み (しきい値以上・確認済み) の語だけを一度だけ登録する
            const fs::path uf = work / "unknown_migrate_words.json";
            const fs::path udf = work / "unknown_migrate_dict.json";
            std::error_code ec;
            fs::remove(uf, ec);
            fs::remove(udf, ec);
            const std::string json =
                "{"
                "\"あだち\":{\"足立\":2},"
                "\"おとまちうな\":{\"音街ウナ\":{\"count\":1,\"inferred\":true,\"level\":\"high\"}},"
                "\"かける\":{\"翔\":1}"
                "}";
            write_file_atomic(uf, json);
            UserDict ud(udf);
            UnknownWordLearner l(uf);
            l.on_register = [&](const std::vector<std::pair<u16, u16>>& items) { ud.add_missing(items, UNKNOWN_WORD_PACK); };
            l.learn = false;
            l.refresh();
            expect("unknown migrate: setting off does not add", ud.entries().empty() ? u"yes" : u"no", u"yes");
            l.learn = true;
            l.refresh();
            auto has_pack = [&](const u16& r, const u16& s) {
                for (auto& e : ud.entries())
                    if (e.reading == r && e.word == s && e.pack == "未知語") return true;
                return false;
            };
            expect("unknown migrate: threshold and confirmed only",
                   ud.entries().size() == 2 && has_pack(u"あだち", u"足立") && has_pack(u"おとまちうな", u"音街ウナ") &&
                           !has_pack(u"かける", u"翔") ? u"yes" : u"no",
                   u"yes");
            l.refresh();
            UnknownWordLearner l2(uf);
            l2.on_register = [&](const std::vector<std::pair<u16, u16>>& items) { ud.add_missing(items, UNKNOWN_WORD_PACK); };
            l2.refresh();
            expect("unknown migrate: added once", ud.entries().size() == 2 ? u"yes" : u"no", u"yes");
            fs::remove(uf, ec);
            fs::remove(udf, ec);
        }

        {
            // 候補から消す: 学習を忘れて、未知語パックの登録も外す
            const fs::path udf = work / "unknown_delete_dict.json";
            const fs::path uf = work / "unknown_delete_words.json";
            const fs::path lf = work / "unknown_delete_learned.json";
            std::error_code ec;
            fs::remove(udf, ec);
            fs::remove(uf, ec);
            fs::remove(lf, ec);
            UserDict ud(udf);
            expect("unknown delete: seed 未知語 entry",
                   ud.add(u"かわ", u"河", "noun", "", UNKNOWN_WORD_PACK).empty() &&
                       ud.entries().size() == 1 && ud.entries()[0].pack == "未知語" ? u"yes" : u"no",
                   u"yes");
            write_file_atomic(uf, "{\"かわ\":{\"河\":2}}");
            Learning ul(lf);
            Composer uc(&conv, &ul, &ud, uf);
            uc.options.live_commit = false;
            keys(uc, "kawa{sp}");
            int at = -1;
            const auto& cs = uc.view().cands;
            for (size_t i = 0; i < cs.size(); i++) if (cs[i] == u"河") at = int(i);
            expect("unknown delete: candidate present", at >= 0 ? u"yes" : u"no", u"yes");
            if (at >= 0) uc.select_candidate(at);
            KeyEvent del;
            del.key = Key::Delete;
            del.ctrl = true;
            uc.press(del);
            ud.refresh();
            bool still = false;
            for (auto& w : ud.lookup(u"かわ")) still |= w == u"河";
            expect("unknown delete: 未知語 pack entry removed", !still ? u"yes" : u"no", u"yes");
            UnknownWordLearner chk(uf);
            chk.refresh();
            bool offered = false;
            for (auto& w : chk.candidates(u"かわ")) offered |= w == u"河";
            expect("unknown delete: learner forgotten", !offered && chk.count(u"かわ", u"河") == 0 ? u"yes" : u"no", u"yes");
            keys(uc, "{esc}{esc}{esc}");
            fs::remove(udf, ec);
            fs::remove(uf, ec);
            fs::remove(lf, ec);
        }

        {
            // 実際の打鍵: しゅんち を Esc で捨ててから しゅん→俊・ち→値 と組み立て、次の ね を始めると知らせが出る。
            // 検証をモデルの候補順に左右されないよう、ユーザー辞書で 俊・値 を先頭にし、しゅんち の結合候補 (俊値) を
            // 上位 30 個の外に置く (標準モデルでは 俊値 がちょうど 30 位に入り、既知の語と見なされるため)。
            const fs::path udf = work / "unknown_notice_dict.json";
            const fs::path lf = work / "unknown_notice_learned.json";
            const fs::path uf = work / "unknown_notice_words.json";
            std::error_code ec;
            fs::remove(udf, ec);
            fs::remove(lf, ec);
            fs::remove(uf, ec);
            u16 tsv;
            auto line = [&](const u16& r, const u16& w) { tsv += r; tsv += u'\t'; tsv += w; tsv += u'\n'; };
            line(u"しゅん", u"俊");
            line(u"ち", u"値");
            for (int i = 0; i < 40; i++) {
                u16 w = u"亜";
                w.push_back(char16_t(0x4E00 + i));
                line(u"しゅんち", w);
            }
            UserDict udict(udf);
            const auto imported = udict.import_text(tsv);
            expect("unknown notice: user dict seeded", imported.first == 42 ? u"42" : u"?", u"42");
            Converter uconv;
            if (!uconv.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL unknown notice open\n"); failures++; }
            else {
                Learning ulearn(lf);
                auto play = [&](Composer& c) {
                    keys(c, "shunchi{esc}");
                    keys(c, "shun{sp}{enter}");
                    expect("unknown notice: first piece committed", c.take_commit(), u"俊");
                    keys(c, "chi{sp}{enter}");
                    expect("unknown notice: second piece committed", c.take_commit(), u"値");
                };
                {
                    Composer uc(&uconv, &ulearn, &udict, uf);
                    play(uc);
                    expect("unknown notice: body right after the last piece", uc.view().notice,
                           u"「俊値」を「しゅんち」で覚えますか");
                    expect("unknown notice: pending reading and surface",
                           uc.view().notice_reading == u"しゅんち" && uc.view().notice_surface == u"俊値" ? u"yes" : u"no", u"yes");
                    UnknownWordLearner chk(uf);
                    chk.refresh();
                    expect("unknown notice: pending not learned yet",
                           chk.count(u"しゅんち", u"俊値") == 1 && !chk.is_inferred(u"しゅんち", u"俊値") &&
                               !chk.has_pending_inferred() ? u"yes" : u"no",
                           u"yes");
                    expect("unknown notice: confirm", uc.confirm_inferred() ? u"yes" : u"no", u"yes");
                    expect("unknown notice: notice cleared after confirm",
                           uc.view().notice.empty() && uc.view().notice_reading.empty() && uc.view().notice_surface.empty() ? u"yes" : u"no",
                           u"yes");
                    UnknownWordLearner learned(uf);
                    learned.refresh();
                    expect("unknown notice: learned after confirm",
                           learned.count(u"しゅんち", u"俊値") == 2 && learned.is_inferred(u"しゅんち", u"俊値") &&
                               learned.level(u"しゅんち", u"俊値") == Confidence::High ? u"yes" : u"no",
                           u"yes");
                    udict.refresh();
                    bool registered = false;
                    for (auto& e : udict.entries())
                        registered |= e.reading == u"しゅんち" && e.word == u"俊値" && e.pack == UNKNOWN_WORD_PACK && e.pos == "noun";
                    expect("unknown notice: registered in 未知語 pack", registered ? u"yes" : u"no", u"yes");
                    expect("unknown notice: remove 未知語 pack entry", udict.remove_from_pack(u"しゅんち", u"俊値", UNKNOWN_WORD_PACK) ? u"yes" : u"no", u"yes");
                }
                {
                    fs::remove(uf, ec);
                    Composer uc(&uconv, &ulearn, &udict, uf);
                    play(uc);
                    expect("unknown notice: cancel pending exists", !uc.view().notice.empty() ? u"yes" : u"no", u"yes");
                    uc.cancel_inferred();
                    expect("unknown notice: cancel clears view", uc.view().notice.empty() ? u"yes" : u"no", u"yes");
                    UnknownWordLearner chk(uf);
                    chk.refresh();
                    expect("unknown notice: cancel not learned",
                           chk.count(u"しゅんち", u"俊値") == 1 && !chk.is_inferred(u"しゅんち", u"俊値") &&
                               !chk.has_pending_inferred() ? u"yes" : u"no",
                           u"yes");
                }
                {
                    fs::remove(uf, ec);
                    Composer uc(&uconv, &ulearn, &udict, uf);
                    play(uc);
                    expect("unknown notice: edit pending exists", !uc.view().notice.empty() ? u"yes" : u"no", u"yes");
                    expect("unknown notice: edit confirm", uc.edit_inferred(u"しゅん", u"俊値") ? u"yes" : u"no", u"yes");
                    UnknownWordLearner chk(uf);
                    chk.refresh();
                    expect("unknown notice: edit learned edited pair",
                           chk.count(u"しゅん", u"俊値") == 1 && chk.is_inferred(u"しゅん", u"俊値") &&
                               chk.level(u"しゅん", u"俊値") == Confidence::High &&
                               chk.count(u"しゅんち", u"俊値") == 1 && !chk.is_inferred(u"しゅんち", u"俊値") ? u"yes" : u"no",
                           u"yes");
                    udict.refresh();
                    bool edited_registered = false;
                    for (auto& e : udict.entries())
                        edited_registered |= e.reading == u"しゅん" && e.word == u"俊値" && e.pack == UNKNOWN_WORD_PACK && e.pos == "noun";
                    expect("unknown notice: edited pair registered", edited_registered ? u"yes" : u"no", u"yes");
                    udict.remove_from_pack(u"しゅん", u"俊値", UNKNOWN_WORD_PACK);
                }
                {
                    fs::remove(uf, ec);
                    Composer uc(&uconv, &ulearn, &udict, uf);
                    uc.options.learn_unknown_words = false;
                    play(uc);
                    expect("unknown notice: off shows no notice",
                           uc.view().notice.empty() && uc.view().notice_reading.empty() &&
                               uc.view().notice_surface.empty() ? u"yes" : u"no",
                           u"yes");
                    UnknownWordLearner chk(uf);
                    chk.refresh();
                    expect("unknown notice: off does not learn assembled run",
                           chk.count(u"しゅんち", u"俊値") == 0 && !chk.has_pending_inferred() ? u"yes" : u"no", u"yes");
                }
                fs::remove(udf, ec);
                fs::remove(lf, ec);
                fs::remove(uf, ec);
            }
        }
    }

    {
        Converter pv;
        if (!pv.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL cand order open\n"); failures++; }
        else {
            std::error_code ec;
            const fs::path vp = fs::path(argv[1]).parent_path() / "kkc_variants.tsv";
            if (fs::exists(vp, ec)) {
                const auto vb = slurp(vp.string().c_str());
                pv.set_variants(std::string(vb.begin(), vb.end()));
            }
            auto is_extra = [](const u16& s) {
                bool word = false, extra = false;
                for (char16_t c : s) {
                    const uint32_t x = uint32_t(c);
                    if ((c >= 0x3041 && c <= 0x3096) || (c >= 0x30A1 && c <= 0x30FA) || c == 0x30FC ||
                        (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || c == 0x3005)
                        word = true;
                    if ((x >= 0xD800 && x <= 0xDFFF) || (x >= 0x2600 && x <= 0x27BF) || (x >= 0x2B00 && x <= 0x2BFF) ||
                        (c >= u'A' && c <= u'Z') || (c >= u'a' && c <= u'z') || (x >= 0xFF21 && x <= 0xFF5A) ||
                        c == u'(' || c == u')')
                        extra = true;
                }
                return !word && extra;
            };
            auto check_order = [&](const std::string& name, const std::vector<u16>& cands, const std::vector<u16>& vars) {
                if (cands.empty()) { printf("FAIL %s: no candidates\n", name.c_str()); failures++; return; }
                int first_extra = -1;
                for (size_t i = 0; i < cands.size(); i++)
                    if (is_extra(cands[i])) { first_extra = int(i); break; }
                if (first_extra < 0) { printf("FAIL %s: no emoji/Latin candidate\n", name.c_str()); failures++; return; }
                bool ok = true;
                for (auto& v : vars) {
                    auto it = std::find(cands.begin(), cands.end(), v);
                    if (it == cands.end()) { printf("FAIL %s: variant missing [%s]\n", name.c_str(), u8(v).c_str()); failures++; ok = false; continue; }
                    const int at = int(it - cands.begin());
                    if (at >= first_extra) {
                        printf("FAIL %s: [%s] at %d after extra at %d\n", name.c_str(), u8(v).c_str(), at, first_extra);
                        failures++;
                        ok = false;
                    }
                }
                if (ok) printf("ok   %s: variants before extra at %d\n", name.c_str(), first_extra);
            };
            struct OrderCase {
                const char* name;
                const char16_t* reading;
                const char16_t* top;
                const char* keys;
                std::vector<const char16_t*> variants;
            };
            const std::vector<OrderCase> cases = {
                {"ありがとう", u"ありがとう", u"ありがとう", "arigatou", {u"ありがとう", u"有難う", u"有り難う", u"アリガトウ", u"有りがとう"}},
                {"きれい", u"きれい", u"綺麗", "kirei", {u"綺麗", u"きれい", u"キレイ", u"奇麗"}},
                {"ねこ", u"ねこ", u"猫", "neko", {u"猫", u"ネコ", u"ねこ"}},
            };
            pv.set_suggest(false);
            for (auto& c : cases) {
                const auto cands = pv.convert(u"", c.reading, 30).cands;
                if (cands.empty() || cands[0] != u16(c.top)) {
                    printf("FAIL cand order %s engine top: [%s]\n", c.name, cands.empty() ? "" : u8(cands[0]).c_str());
                    failures++;
                }
                std::vector<u16> vars;
                for (auto* v : c.variants) vars.push_back(v);
                check_order(std::string("cand order ") + c.name + " engine", cands, vars);
            }
            pv.set_suggest(true);
            const fs::path learn_file = work / "cand_order_learned.json";
            const fs::path dict_file = work / "cand_order_userdict.json";
            fs::remove(learn_file, ec);
            fs::remove(dict_file, ec);
            Learning ol(learn_file);
            UserDict od(dict_file);
            Composer pc(&pv, &ol, &od);
            pc.options.live_commit = false;
            pc.options.private_mode = true;
            for (auto& c : cases) {
                keys(pc, c.keys);
                const auto cands = pc.view().cands;
                if (cands.empty() || cands[0] != u16(c.top)) {
                    printf("FAIL cand order %s live top: [%s]\n", c.name, cands.empty() ? "" : u8(cands[0]).c_str());
                    failures++;
                }
                std::vector<u16> vars;
                for (auto* v : c.variants) vars.push_back(v);
                check_order(std::string("cand order ") + c.name + " live", cands, vars);
                keys(pc, "{esc}{esc}");
                pc.take_commit();
            }
            keys(pc, "Revolution");
            {
                const auto cands = pc.view().cands;
                if (!cands.empty() && cands[0] == u"Revolution") printf("ok   cand order latin typed stays first\n");
                else { printf("FAIL cand order latin typed: [%s]\n", cands.empty() ? "" : u8(cands[0]).c_str()); failures++; }
            }
            keys(pc, "{esc}{esc}");
            pc.take_commit();
            keys(pc, "openai");
            {
                const auto cands = pc.view().cands;
                if (cands.size() >= 2 && (cands[0] == u"OpenAI" || cands[1] == u"OpenAI")) printf("ok   cand order latin word stays top 2\n");
                else { printf("FAIL cand order latin word: [%s]\n", cands.empty() ? "" : u8(cands[0]).c_str()); failures++; }
            }
            keys(pc, "{esc}{esc}");
            pc.take_commit();
            // 丸数字 (2026-12-24): まるいち → ① は絵文字の後ろに回さず 3 番目あたり、いち → ① は 6 番目あたり。1 位は変えない
            {
                struct Circled { const char* keys; const char16_t* reading; const char16_t* mark; size_t lo, hi; };
                const Circled marks[] = {
                    {"maruichi", u"まるいち", u"①", 2, 4}, {"maruni", u"まるに", u"②", 2, 4}, {"marujuu", u"まるじゅう", u"⑩", 2, 4},
                    {"marunijuuichi", u"まるにじゅういち", u"㉑", 2, 4}, {"marugojuu", u"まるごじゅう", u"㊿", 2, 4},
                    {"ichi", u"いち", u"①", 5, 8}, {"juuichi", u"じゅういち", u"⑪", 5, 8},
                };
                for (auto& m : marks) {
                    for (bool sugg : {false, true}) {
                        pv.set_suggest(sugg);
                        const auto v = pv.convert(u"", m.reading, 30);
                        const auto n = std::count(v.cands.begin(), v.cands.end(), u16(m.mark)) + std::count(v.sugg.begin(), v.sugg.end(), u16(m.mark));
                        if (n != 1) { printf("FAIL circled %s: %d times (suggest %d)\n", m.keys, int(n), int(sugg)); failures++; }
                    }
                    keys(pc, m.keys);
                    for (const char* stage : {"live", "space"}) {
                        if (stage[0] == 's') keys(pc, "{sp}");
                        const auto cands = pc.view().cands;
                        const size_t at = size_t(std::find(cands.begin(), cands.end(), u16(m.mark)) - cands.begin());
                        if (at >= m.lo && at <= m.hi) printf("ok   circled %s %s: rank %zu\n", m.keys, stage, at + 1);
                        else { printf("FAIL circled %s %s: rank %zu of %zu\n", m.keys, stage, at + 1, cands.size()); failures++; }
                    }
                    keys(pc, "{esc}{esc}{esc}");
                    pc.take_commit();
                }
                const auto one = pv.convert(u"", u"まるいち", 1).cands;
                if (one.size() != 1 || one[0] == u"①") { printf("FAIL circled max 1\n"); failures++; }
                for (const char16_t* r : {u"まるごじゅういち", u"いっ"})
                    for (auto& c : pv.convert(u"", r, 30).cands)
                        if (c.size() == 1 && ((c[0] >= 0x2460 && c[0] <= 0x2473) || (c[0] >= 0x3251 && c[0] <= 0x32BF))) { printf("FAIL circled out of range\n"); failures++; }
            }
            fs::remove(learn_file, ec);
            fs::remove(dict_file, ec);
        }
    }

    // ---- 「削除した候補」を戻す: 学習が空になった読みを残すと壊れた JSON を書き、次に開いたとき学習が全部消えた
    {
        const auto f = work / "learned_unhide.json";
        for (const bool all : {false, true}) {
            fs::remove(f);
            {
                Learning l(f);
                l.record(u"かわ", u"川");
                l.record(u"きしゃ", u"記者");   // 選んで覚えた語を消すと、日付だけが残る
                l.hide(u"きしゃ", u"記者", false);
                if (all) l.unhide_all();
                else l.unhide(u"きしゃ", u"記者");
                l.record(u"やま", u"山");       // 項目を消した後も索引が合っている
            }
            Learning l(f);
            const std::string name = all ? "unhide_all" : "unhide";
            expect((name + ": other words kept").c_str(), l.top(u"かわ"), u"川");
            expect((name + ": later word kept").c_str(), l.top(u"やま"), u"山");
            if (!l.counts(u"きしゃ").empty() || !l.hidden_list().empty()) { printf("FAIL %s: entry left\n", name.c_str()); failures++; }
        }
        fs::remove(f);
    }

    // ---- スペース変換の決まり文句と、候補の木での Ctrl+Delete (どちらも、打っていない字や二重の字が入った)
    {
        Converter fc;
        if (!fc.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL space/fork open\n"); failures++; }
        const auto lf = work / "learned_fork.json", df = work / "userdict_fork.json";
        fs::remove(lf);
        fs::remove(df);
        {
            Learning fl(lf);
            UserDict fd(df);
            // 打った読みより長い決まり文句は、スペースでは入らない (打っている間の候補には出す)
            const struct { const char* keys; const char16_t* phrase; } cases[] = {
                {"otukaresama", u"お疲れ様でした"}, {"akemasite", u"あけましておめでとうございます"}, {"douzoyorosiku", u"どうぞよろしくお願いします"},
                {"situreisi", u"失礼します"}, {"yorosikuonegai", u"よろしくお願いします"},
            };
            for (auto& t : cases) {
                Composer pc(&fc, &fl, &fd);
                keys(pc, t.keys);
                const auto live = pc.view().cands;
                if (live.empty() || live[0] != t.phrase) { printf("FAIL phrase %s: not offered while typing\n", t.keys); failures++; }
                keys(pc, "{sp}");
                const u16 got = pc.view().text;
                const auto cands = pc.view().cands;
                if (got != t.phrase && std::find(cands.begin(), cands.end(), t.phrase) == cands.end()) printf("ok   phrase %s: space -> %s\n", t.keys, u8(got).c_str());
                else { printf("FAIL phrase %s: space -> %s\n", t.keys, u8(got).c_str()); failures++; }
            }
            {   // 同じ文を短い読みで自分で登録したときは、スペースでも入る
                const auto rf = work / "userdict_phrase.json";
                fs::remove(rf);
                UserDict rd(rf);
                const std::string e = rd.add(u"おつかれさま", u"お疲れ様でした", "noun", "");
                if (!e.empty()) { printf("FAIL phrase userdict add: %s\n", e.c_str()); failures++; }
                Composer pc(&fc, &fl, &rd);
                keys(pc, "otukaresama{sp}{enter}");
                expect("phrase registered by the user", pc.take_commit(), u"お疲れ様でした");
                fs::remove(rf);
            }

            KeyEvent del;
            del.key = Key::Delete;
            del.ctrl = true;
            const char* typed = "kyouhaisyaniiku{sp}";   // 今日は|医者に|行く。別の区切り: 今日歯医者に|行く
            const u16 fork = u"今日歯医者に";
            // 別の区切りの候補を選ぶ (無ければ false)
            auto to_fork = [&](Composer& pc) {
                for (int i = 0; i < 8 && pc.view().text.compare(0, fork.size(), fork) != 0; i++) keys(pc, "{sp}");
                return pc.view().text == fork + u"行く";
            };
            {   // 別の区切りを消す: まとめた文節が戻り、後ろの「医者に」が残る
                fl.clear();
                Composer pc(&fc, &fl, &fd);
                pc.options.cand_tree = true;
                keys(pc, typed);
                if (!to_fork(pc)) { printf("FAIL fork delete: no fork [%s]\n", u8(segs_of(pc.view())).c_str()); failures++; }
                pc.press(del);
                const u16 text = pc.view().text;
                const u16 tail = u"医者に行く";
                if (text.size() > tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0 && pc.view().spans.size() == 3)
                    printf("ok   fork delete: %s\n", u8(segs_of(pc.view())).c_str());
                else { printf("FAIL fork delete: %s\n", u8(segs_of(pc.view())).c_str()); failures++; }
            }
            {   // 手前の候補を消して別の区切りに移る: 後ろの文節をまとめるので二重にならない
                fl.clear();
                Composer pc(&fc, &fl, &fd);
                pc.options.cand_tree = true;
                keys(pc, typed);
                for (int i = 0; i < 8 && pc.view().text.compare(0, fork.size(), fork) != 0; i++) pc.press(del);
                expect("delete moves onto the fork", pc.view().text, fork + u"行く");
                keys(pc, "{sp}");   // 離れると元の文節に戻る
                if (pc.view().spans.size() == 3) printf("ok   leave the fork after delete: %s\n", u8(segs_of(pc.view())).c_str());
                else { printf("FAIL leave the fork after delete: %s\n", u8(segs_of(pc.view())).c_str()); failures++; }
            }
            {   // 前に消した候補を外して変換した後も、別の区切りの位置が合っている
                fl.clear();
                fl.hide(u"きょうは", u"今日は", false);
                Composer pc(&fc, &fl, &fd);
                pc.options.cand_tree = true;
                keys(pc, typed);
                if (pc.view().spans.size() != 3) { printf("FAIL hidden top: %s\n", u8(segs_of(pc.view())).c_str()); failures++; }
                if (to_fork(pc)) printf("ok   fork after a hidden top: %s\n", u8(segs_of(pc.view())).c_str());
                else { printf("FAIL fork after a hidden top: %s\n", u8(segs_of(pc.view())).c_str()); failures++; }
            }
        }
        fs::remove(lf);
        fs::remove(df);
    }

    // ---- 消した候補は、2 文節以上の文を変換し直しても戻らない (候補の木・候補の続き・別の区切り・後ろの文節の変換し直し)
    {
        Converter hc;
        if (!hc.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL hidden/tree open\n"); failures++; }
        const auto lf = work / "learned_hidden_tree.json", df = work / "userdict_hidden_tree.json";
        fs::remove(lf);
        fs::remove(df);
        {
            Learning hl(lf);
            UserDict hd(df);
            KeyEvent del;
            del.key = Key::Delete;
            del.ctrl = true;
            auto has = [](const std::vector<u16>& v, const u16& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
            for (const char* typed : {"hasiwowataru", "kisyagakaetta", "kikaigakowareta"}) {
                hl.clear();
                Composer pc(&hc, &hl, &hd), again(&hc, &hl, &hd);
                pc.options.cand_tree = again.options.cand_tree = true;
                keys(pc, std::string(typed) + "{sp}");
                const View before = pc.view();
                const u16 gone = before.text.substr(size_t(before.spans[0].start), size_t(before.spans[0].len));
                pc.press(del);
                bool strip = false;   // 候補の木の帯にも残さない
                for (auto& n : pc.view().tree) for (auto& w : n.main) for (auto& a : w.alts) strip |= a.first == gone;
                keys(again, std::string(typed) + "{sp}");
                const bool top = again.view().text.compare(0, gone.size(), gone) == 0;
                keys(again, "{down}{up}");
                bool listed = has(again.view().cands, gone);
                for (int i = 0; i < 12; i++) keys(again, "{pgdn}");   // 候補の続きにも出ない
                listed |= has(again.view().cands, gone);
                if (before.spans.size() >= 2 && !strip && !top && !listed) printf("ok   hidden stays hidden %s: %s\n", typed, u8(gone).c_str());
                else { printf("FAIL hidden %s: %s phrases %zu strip %d top %d listed %d\n", typed, u8(gone).c_str(), before.spans.size(), int(strip), int(top), int(listed)); failures++; }
            }
            {   // 別の区切りの候補を消したら、次の変換でも出ない
                hl.clear();
                Composer pc(&hc, &hl, &hd), again(&hc, &hl, &hd);
                pc.options.cand_tree = again.options.cand_tree = true;
                const u16 fork = u"今日歯医者に";
                keys(pc, "kyouhaisyaniiku{sp}");
                for (int i = 0; i < 8 && pc.view().text != fork + u"行く"; i++) keys(pc, "{sp}");
                expect("hidden fork: picked", pc.view().text, fork + u"行く");
                pc.press(del);
                keys(again, "kyouhaisyaniiku{sp}{down}");
                if (again.view().cand_open && !has(again.view().cands, fork)) printf("ok   hidden fork stays hidden\n");
                else { printf("FAIL hidden fork is back\n"); failures++; }
            }
            {   // 文節の候補に足す日付も、消したら次の変換で出ない
                hl.clear();
                Composer pc(&hc, &hl, &hd), again(&hc, &hl, &hd);
                keys(pc, "kyouno{sp}{S-left}{sp}");
                const View v = pc.view();
                const size_t at = size_t(std::find(v.cand_notes.begin(), v.cand_notes.end(), u16(u"日付")) - v.cand_notes.begin());
                if (at >= v.cands.size()) { printf("FAIL hidden date: no date\n"); failures++; }
                else {
                    pc.select_candidate(int(at));
                    pc.press(del);
                    keys(again, "kyouno{sp}{S-left}{sp}");
                    if (again.view().cand_open && !has(again.view().cands, v.cands[at])) printf("ok   hidden date stays hidden: %s\n", u8(v.cands[at]).c_str());
                    else { printf("FAIL hidden date is back: %s\n", u8(v.cands[at]).c_str()); failures++; }
                }
            }
            {   // 文節を伸び縮みさせて変換し直しても戻らない
                hl.clear();
                hl.hide(u"わたる", u"渡る", false);
                Composer pc(&hc, &hl, &hd);
                pc.options.cand_tree = true;
                keys(pc, "hasiwowataru{sp}{S-left}{S-right}");
                if (pc.view().text.find(u"渡る") == u16::npos) printf("ok   hidden after resize: %s\n", u8(segs_of(pc.view())).c_str());
                else { printf("FAIL hidden after resize: %s\n", u8(segs_of(pc.view())).c_str()); failures++; }
            }
        }
        fs::remove(lf);
        fs::remove(df);
    }

    // ---- 別の区切りの候補から離れるとき、まとめた文節を戻すと segs_ の場所が移る (古い参照を読んでいた。メモリ検査で見つかる)
    {
        Converter rc;
        if (!rc.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL fork ref open\n"); failures++; }
        for (const bool mouse : {false, true}) {
            Composer pc(&rc, nullptr, nullptr);
            pc.options.cand_tree = true;
            keys(pc, "kokodehakimonowonugu{sp}");
            const u16 fork = u"履物を";
            for (int i = 0; i < 8 && pc.view().text.find(fork) == u16::npos; i++) keys(pc, "{sp}");
            if (pc.view().text.find(fork) == u16::npos) { printf("FAIL fork ref: no fork [%s]\n", u8(segs_of(pc.view())).c_str()); failures++; }
            keys(pc, "{right}{S-left}{left}");   // 後ろを縮めて文節を増やす: 戻すときに segs_ の場所が足りなくなる
            const size_t n = pc.view().spans.size();
            if (mouse) pc.select_candidate(0);
            else keys(pc, "{up}");
            if (pc.view().spans.size() == n + 1 && pc.view().text.find(fork) == u16::npos) printf("ok   leave the fork (%s): %s\n", mouse ? "mouse" : "key", u8(segs_of(pc.view())).c_str());
            else { printf("FAIL leave the fork (%s): %s\n", mouse ? "mouse" : "key", u8(segs_of(pc.view())).c_str()); failures++; }
        }
    }

    {   // 用言を受ける の・ん は前の文節に付ける (走る|のが・思う|んだ)
        for (const auto& t : {std::pair<const char16_t*, const char16_t*>{u"はしるのがすき", u"走るのが|好き|"}, {u"もうねるんだけど", u"もう|寝るんだけど|"}}) {
            u16 got;
            for (auto& p : group_phrases(conv.convert(u"", t.first, 3).words)) got += p.surface + u"|";
            expect("nominalizer joins the verb", got, t.second);
        }
    }

    {   // 辞書の長い複合語は、空白の変換で辞書の語ごとの文節に分ける (表記は変えない。ユーザー 2026-12-25)
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "sizengengosyori{sp}");
        expect("compound split keeps text", c.view().text, u"自然言語処理");
        keys(c, "{right}");
        expect("compound split second segment", [&] { const View& v = c.view(); for (auto& sp : v.spans) if (sp.kind == SpanKind::Focused) return v.text.substr(size_t(sp.start), size_t(sp.len)); return u16(); }(), u"言語");
        keys(c, "{esc}{esc}");
        c.take_commit();
        keys(c, "sinkansen{sp}");
        expect("short compound not split", [&] { const View& v = c.view(); for (auto& sp : v.spans) if (sp.kind == SpanKind::Focused) return v.text.substr(size_t(sp.start), size_t(sp.len)); return u16(); }(), u"新幹線");
        keys(c, "{esc}{esc}");
        c.take_commit();
    }
    {   // 打ち間違いの直し: 直した区間に重なる読みがユーザー辞書の語なら直さない (システム辞書の語は AI に任せる)
        Converter tc;
        if (!tc.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL typo keeps dictionary word open\n"); failures++; }
        else {
            UserDict::Form uf;
            uf.reading = u"もと";
            uf.surface = u"モト";
            uf.tmpl_reading = u"ねこ";
            uf.tmpl_surface = u"猫";
            tc.set_user_words({uf});
            tc.set_suggest(true);
            tc.set_typo(true, -10.f);
            const Conversion fixed = tc.convert(u"", u"もと", 10);
            const auto spans = tc.typo_spans();
            tc.set_typo(false);
            const Conversion typed = tc.convert(u"", u"もと", 10);
            bool typo_sugg = false;
            for (int k : fixed.sugg_kinds) typo_sugg = typo_sugg || k == 1 || k == 8;
            if (!typo_sugg && spans.empty() && fixed.cands == typed.cands)
                printf("ok   typo keeps user word: %s\n", u8(fixed.cands.empty() ? u16() : fixed.cands[0]).c_str());
            else {
                printf("FAIL typo keeps dictionary word: sugg %d spans %zu cands %zu/%zu\n",
                       typo_sugg ? 1 : 0, spans.size(), fixed.cands.size(), typed.cands.size());
                failures++;
            }
        }
    }

    {   // 変換の控えの上限: 違う語をたくさん変換しても、結果は同じでメモリは増え続けない
        Converter mc;
        mc.set_latin_mid2(true);
#ifdef HEAP_USED
        const double h0 = HEAP_USED();
#endif
        if (!mc.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("FAIL cache limit open\n"); failures++; }
        else {
            const u16 r = u"きょうはあさからあめがふっているのでかいぎはちゅうしです";
            const std::vector<u16> first = mc.convert(u"会社", r, 32).cands;
            const char16_t* M[] = {u"かん", u"せい", u"こう", u"しょう", u"き", u"とう", u"か", u"し", u"そう", u"ちょう", u"けい", u"ほう", u"じ", u"きょう", u"たい", u"ぶん", u"けん",
                                   u"しん", u"ご", u"はん", u"さい", u"りょう", u"ゆう", u"かく", u"せん", u"い", u"どう", u"めい", u"ひ"};
            for (int i = 0; i < 400; i++) mc.convert(u"会社", u16(M[i % 29]) + M[(i * 7 + i / 29) % 29] + M[(i * 3 + 5) % 29] + M[(i * 11 + i / 13) % 29], 32);
            if (mc.convert(u"会社", r, 32).cands == first && !first.empty()) printf("ok   same candidates after 400 conversions\n");
            else { printf("FAIL candidates changed after 400 conversions\n"); failures++; }
#ifdef HEAP_USED
            const double mb = HEAP_USED() - h0;
            printf("%s engine memory after 400 conversions: %.1f MB (up to 58)\n", mb <= 58 ? "ok  " : "FAIL", mb);
            if (mb > 58) failures++;
#endif
        }
    }

    printf(failures ? "\n%d FAILED\n" : "\nall ok\n", failures);
    return failures ? 1 : 0;
}
