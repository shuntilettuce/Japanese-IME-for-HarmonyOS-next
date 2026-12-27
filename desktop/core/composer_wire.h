// 組み立て (Composer) を別のプロセスに置くときの、キー・見せ方 (View)・設定 (ComposerOptions) の受け渡しの形 (12/06)。
// Windows 版は、Composer と変換エンジン・学習を常駐のプロセス (shunti_host.exe) に置き、アプリの中の DLL は
// キーを渡して見せ方を受け取るだけにする (Google 日本語入力の GoogleIMEJaConverter.exe と同じ形)。
// ストア形式のアプリ (Claude のデスクトップアプリなど) の中では AppData への書き込みが Windows にリダイレクトされ、
// 設定と学習がアプリ専用の写しに分かれてしまったため (12/06 ユーザー「MS-IMEがやっている方式でやってくれ」)。
// 形は同じ PC の中だけで使う。数はリトルエンディアンそのまま、文字列は長さ + UTF-16。
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "composer.h"

namespace shunti {
namespace wire {

class Writer {
public:
    std::string buf;
    void u8(uint8_t v) { buf.push_back(char(v)); }
    void b(bool v) { u8(v ? 1 : 0); }
    void i32(int32_t v) { raw(&v, 4); }
    void u32(uint32_t v) { raw(&v, 4); }
    void f32(float v) { raw(&v, 4); }
    void str(const u16& s) { u32(uint32_t(s.size())); raw(s.data(), s.size() * 2); }
    void bytes(const std::string& s) { u32(uint32_t(s.size())); raw(s.data(), s.size()); }
    void strs(const std::vector<u16>& v) { u32(uint32_t(v.size())); for (auto& s : v) str(s); }
    void raw(const void* p, size_t n) { buf.append(static_cast<const char*>(p), n); }
};

class Reader {
public:
    Reader(const char* p, size_t n) : p_(p), n_(n) {}
    bool ok() const { return ok_; }
    bool done() const { return at_ >= n_; }
    uint8_t u8() { uint8_t v = 0; raw(&v, 1); return v; }
    bool b() { return u8() != 0; }
    int32_t i32() { int32_t v = 0; raw(&v, 4); return v; }
    uint32_t u32() { uint32_t v = 0; raw(&v, 4); return v; }
    float f32() { float v = 0; raw(&v, 4); return v; }
    u16 str() {
        const uint32_t n = u32();
        if (!ok_ || size_t(n) * 2 > n_ - at_) { ok_ = false; return u16(); }
        u16 s(n, u'\0');
        raw(s.data(), size_t(n) * 2);
        return s;
    }
    std::string bytes() {
        const uint32_t n = u32();
        if (!ok_ || n > n_ - at_) { ok_ = false; return std::string(); }
        std::string s(p_ + at_, n);
        at_ += n;
        return s;
    }
    std::vector<u16> strs() {
        const uint32_t n = u32();
        std::vector<u16> v;
        if (!ok_ || n > n_ - at_) { ok_ = false; return v; }
        v.reserve(n);
        for (uint32_t i = 0; i < n && ok_; i++) v.push_back(str());
        return v;
    }
    void raw(void* out, size_t n) {
        if (!ok_ || n > n_ - at_) { ok_ = false; std::memset(out, 0, n); return; }
        std::memcpy(out, p_ + at_, n);
        at_ += n;
    }
    uint32_t count(size_t min_bytes_each) {   // 並びの数 (残りのバイトで足りない数なら壊れているとみなす)
        const uint32_t n = u32();
        if (!ok_ || (min_bytes_each && size_t(n) > (n_ - at_) / min_bytes_each)) { ok_ = false; return 0; }
        return n;
    }

private:
    const char* p_;
    size_t n_, at_ = 0;
    bool ok_ = true;
};

inline void put(Writer& w, const KeyEvent& e) {
    w.u8(uint8_t(e.key)); w.raw(&e.ch, 2); w.b(e.shift); w.b(e.ctrl); w.b(e.alt); w.b(e.raw);
}
inline KeyEvent get_key(Reader& r) {
    KeyEvent e;
    e.key = Key(r.u8()); r.raw(&e.ch, 2); e.shift = r.b(); e.ctrl = r.b(); e.alt = r.b(); e.raw = r.b();
    return e;
}

// proto: やりとりの版 (host_proto.h の PROTO)。既定は今の版 (5)。
// 1 (前の版) は、あとから足した infer_readings と View の cand_inferred・notice を送らない (読むときは既定のまま)
// 2 は notice までの形。3 で確認中の新語の読み・表記 (notice_reading・notice_surface) を足した
// 4 で未知語を覚える (learn_unknown_words) を足した
// 5 で候補の意味 (show_meaning と View の meaning_word・meaning) を足した
inline void put(Writer& w, const ComposerOptions& o, int proto = 5) {
    w.b(o.live); w.b(o.live_commit); w.b(o.live_display); w.b(o.live_wait); w.b(o.always_cands); w.b(o.cand_tree); w.b(o.follow);
    w.b(o.space_fullwidth); w.b(o.space_literal); w.b(o.punct_commit); w.b(o.typo_keys); w.b(o.caps_alpha); w.i32(o.punct);
    w.b(o.digits_fullwidth); w.str(o.half_symbols); w.i32(o.numpad); w.b(o.private_mode); w.b(o.learn_log); w.b(o.secure_field);
    w.u32(uint32_t(o.ctx_max)); w.b(o.rephrase); w.b(o.proofread); w.u32(uint32_t(o.rctx_max));
    if (proto >= 2) w.b(o.infer_readings);
    if (proto >= 4) w.b(o.learn_unknown_words);
    if (proto >= 5) w.b(o.show_meaning);
}
inline ComposerOptions get_options(Reader& r, int proto = 5) {
    ComposerOptions o;
    o.live = r.b(); o.live_commit = r.b(); o.live_display = r.b(); o.live_wait = r.b(); o.always_cands = r.b(); o.cand_tree = r.b(); o.follow = r.b();
    o.space_fullwidth = r.b(); o.space_literal = r.b(); o.punct_commit = r.b(); o.typo_keys = r.b(); o.caps_alpha = r.b(); o.punct = r.i32();
    o.digits_fullwidth = r.b(); o.half_symbols = r.str(); o.numpad = r.i32(); o.private_mode = r.b(); o.learn_log = r.b(); o.secure_field = r.b();
    o.ctx_max = r.u32(); o.rephrase = r.b(); o.proofread = r.b(); o.rctx_max = r.u32();
    if (proto >= 2) o.infer_readings = r.b();
    if (proto >= 4) o.learn_unknown_words = r.b();
    if (proto >= 5) o.show_meaning = r.b();
    return o;
}

inline void put(Writer& w, const std::vector<TreeWord>& v) {
    w.u32(uint32_t(v.size()));
    for (auto& t : v) {
        w.str(t.surface); w.i32(t.rs); w.i32(t.re); w.f32(t.s); w.f32(t.link);
        w.u32(uint32_t(t.alts.size()));
        for (auto& a : t.alts) { w.str(a.first); w.f32(a.second); }
    }
}
inline std::vector<TreeWord> get_words(Reader& r) {
    std::vector<TreeWord> v(r.count(20));
    for (auto& t : v) {
        t.surface = r.str(); t.rs = r.i32(); t.re = r.i32(); t.s = r.f32(); t.link = r.f32();
        t.alts.resize(r.count(8));
        for (auto& a : t.alts) { a.first = r.str(); a.second = r.f32(); }
    }
    return v;
}

inline void put(Writer& w, const View& v, int proto = 5) {
    w.str(v.text);
    w.u32(uint32_t(v.spans.size()));
    for (auto& s : v.spans) { w.i32(s.start); w.i32(s.len); w.u8(uint8_t(s.kind)); }
    w.str(v.typed); w.b(v.typed_fixed);
    w.u32(uint32_t(v.typed_mark.size()));
    for (bool m : v.typed_mark) w.b(m);
    w.i32(v.caret); w.i32(v.anchor); w.b(v.cand_open);
    w.strs(v.cands); w.strs(v.cand_notes); w.i32(v.cand_sel);
    if (proto >= 2) {
        w.u32(uint32_t(v.cand_inferred.size()));
        for (bool f : v.cand_inferred) w.b(f);
        w.str(v.notice); w.u32(v.notice_id);
        if (proto >= 3) {
            w.str(v.notice_reading);
            w.str(v.notice_surface);
        }
    }
    w.strs(v.sugg); w.strs(v.sugg_text);
    w.u32(uint32_t(v.sugg_kinds.size()));
    for (int k : v.sugg_kinds) w.i32(k);
    w.i32(v.sugg_sel);
    w.strs(v.post);
    w.u32(uint32_t(v.tree.size()));
    for (auto& n : v.tree) { put(w, n.main); put(w, n.fork); w.f32(n.p); }
    w.i32(v.tree_rs); w.i32(v.tree_re); w.i32(v.cand_short);
    w.u32(uint32_t(v.cand_scores.size()));
    for (float f : v.cand_scores) w.f32(f);
    w.i32(v.cand_fork);
    w.u32(uint32_t(v.typed_heat.size()));   // ふりがなの熱 (12/15)
    for (float f : v.typed_heat) w.f32(f);
    if (proto >= 5) { w.str(v.meaning_word); w.str(v.meaning); }
}
inline View get_view(Reader& r, int proto = 5) {
    View v;
    v.text = r.str();
    v.spans.resize(r.count(9));
    for (auto& s : v.spans) { s.start = r.i32(); s.len = r.i32(); s.kind = SpanKind(r.u8()); }
    v.typed = r.str(); v.typed_fixed = r.b();
    v.typed_mark.resize(r.count(1));
    for (size_t i = 0; i < v.typed_mark.size(); i++) v.typed_mark[i] = r.b();
    v.caret = r.i32(); v.anchor = r.i32(); v.cand_open = r.b();
    v.cands = r.strs(); v.cand_notes = r.strs(); v.cand_sel = r.i32();
    if (proto >= 2) {
        v.cand_inferred.resize(r.count(1));
        for (size_t i = 0; i < v.cand_inferred.size(); i++) v.cand_inferred[i] = r.b();
        v.notice = r.str(); v.notice_id = r.u32();
        if (proto >= 3) {
            v.notice_reading = r.str();
            v.notice_surface = r.str();
        }
    }
    v.sugg = r.strs(); v.sugg_text = r.strs();
    v.sugg_kinds.resize(r.count(4));
    for (auto& k : v.sugg_kinds) k = r.i32();
    v.sugg_sel = r.i32();
    v.post = r.strs();
    v.tree.resize(r.count(12));
    for (auto& n : v.tree) { n.main = get_words(r); n.fork = get_words(r); n.p = r.f32(); }
    v.tree_rs = r.i32(); v.tree_re = r.i32(); v.cand_short = r.i32();
    v.cand_scores.resize(r.count(4));
    for (auto& f : v.cand_scores) f = r.f32();
    v.cand_fork = r.i32();
    v.typed_heat.resize(r.count(4));
    for (auto& f : v.typed_heat) f = r.f32();
    if (proto >= 5) { v.meaning_word = r.str(); v.meaning = r.str(); }
    return v;
}

}  // namespace wire
}  // namespace shunti
