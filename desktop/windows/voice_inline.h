// ショートカットキーで始めた声の入力 (shunti_voice.exe) と IME (shunti_ime.dll) の間で
// WM_COPYDATA に載せる中身。Windows に依存しないので試験 (core_test.cpp) からも使える。
// 結果 (voice -> IME): 文節の並び。各文節は候補の並び (UTF-16、先頭 = いま選ばれているもの)
// 知らせ (IME -> voice): 確定 (文節ごとに選んだ候補の番号と確定した文) か、取り消し
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace shunti {
namespace voice_inline {

constexpr uint32_t kMagicResult = 0x4E495653u;    // "SVIN" (little endian)
constexpr uint32_t kMagicFeedback = 0x42564653u;  // "SFVB" (little endian)
constexpr uint16_t kVersion = 1;

constexpr uintptr_t kCopyDataResult = 0x56494E31u;    // "VIN1"
constexpr uintptr_t kCopyDataFeedback = 0x56464231u;  // "VFB1"

// 際限のない数を通さない
constexpr uint32_t kMaxSegments = 512;
constexpr uint32_t kMaxCandidates = 64;
constexpr uint32_t kMaxTextUnits = 4096;

struct Segment {
    std::vector<std::u16string> cands;   // 先頭 = いま選ばれている候補
};

struct Result {
    uint32_t request_id = 0;
    std::vector<Segment> segments;
};

enum class FeedbackKind : uint16_t { Commit = 1, Cancel = 2 };

struct Feedback {
    uint32_t request_id = 0;
    FeedbackKind kind = FeedbackKind::Commit;
    std::vector<uint32_t> chosen;   // 文節ごとの、送った候補の並びの番号
    std::u16string text;            // 確定した文
};

namespace detail {

inline void put_u16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v & 0xFF));
    b.push_back(uint8_t((v >> 8) & 0xFF));
}
inline void put_u32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(uint8_t(v & 0xFF));
    b.push_back(uint8_t((v >> 8) & 0xFF));
    b.push_back(uint8_t((v >> 16) & 0xFF));
    b.push_back(uint8_t((v >> 24) & 0xFF));
}
inline void put_u16s(std::vector<uint8_t>& b, const std::u16string& s) {
    put_u32(b, uint32_t(s.size()));
    for (char16_t c : s) put_u16(b, uint16_t(c));
}

struct Reader {
    const uint8_t* p = nullptr;
    size_t n = 0, at = 0;
    bool ok = true;
    bool need(size_t k) {
        if (!ok || k > n - at) { ok = false; return false; }
        return true;
    }
    uint16_t u16() {
        if (!need(2)) return 0;
        const uint16_t v = uint16_t(p[at]) | uint16_t(uint16_t(p[at + 1]) << 8);
        at += 2;
        return v;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint32_t v = uint32_t(p[at]) | (uint32_t(p[at + 1]) << 8) | (uint32_t(p[at + 2]) << 16) | (uint32_t(p[at + 3]) << 24);
        at += 4;
        return v;
    }
    std::u16string u16s() {
        const uint32_t len = u32();
        if (!ok || len > kMaxTextUnits || !need(size_t(len) * 2)) { ok = false; return {}; }
        std::u16string s;
        s.reserve(len);
        for (uint32_t i = 0; i < len; i++) s.push_back(char16_t(u16()));
        return s;
    }
};

}  // namespace detail

inline std::vector<uint8_t> encode_result(const Result& r) {
    std::vector<uint8_t> b;
    detail::put_u32(b, kMagicResult);
    detail::put_u16(b, kVersion);
    detail::put_u16(b, 0);
    detail::put_u32(b, r.request_id);
    detail::put_u32(b, uint32_t(r.segments.size()));
    for (const auto& sg : r.segments) {
        detail::put_u32(b, uint32_t(sg.cands.size()));
        for (const auto& c : sg.cands) detail::put_u16s(b, c);
    }
    return b;
}

inline bool decode_result(const uint8_t* data, size_t size, Result& out) {
    out = Result();
    if (!data || size < 16) return false;
    detail::Reader rd{data, size, 0, true};
    if (rd.u32() != kMagicResult) return false;
    if (rd.u16() != kVersion) return false;
    if (rd.u16() != 0) return false;
    out.request_id = rd.u32();
    const uint32_t ns = rd.u32();
    if (!rd.ok || ns > kMaxSegments) return false;
    out.segments.resize(ns);
    for (uint32_t i = 0; i < ns; i++) {
        const uint32_t nc = rd.u32();
        if (!rd.ok || nc > kMaxCandidates) return false;
        out.segments[i].cands.reserve(nc);
        for (uint32_t k = 0; k < nc; k++) out.segments[i].cands.push_back(rd.u16s());
        if (!rd.ok) return false;
    }
    if (!rd.ok || rd.at != rd.n) { out = Result(); return false; }
    return true;
}

inline std::vector<uint8_t> encode_feedback(const Feedback& f) {
    std::vector<uint8_t> b;
    detail::put_u32(b, kMagicFeedback);
    detail::put_u16(b, kVersion);
    detail::put_u16(b, uint16_t(f.kind));
    detail::put_u32(b, f.request_id);
    detail::put_u32(b, uint32_t(f.chosen.size()));
    for (uint32_t c : f.chosen) detail::put_u32(b, c);
    detail::put_u16s(b, f.text);
    return b;
}

inline bool decode_feedback(const uint8_t* data, size_t size, Feedback& out) {
    out = Feedback();
    if (!data || size < 16) return false;
    detail::Reader rd{data, size, 0, true};
    if (rd.u32() != kMagicFeedback) return false;
    if (rd.u16() != kVersion) return false;
    const uint16_t kind = rd.u16();
    if (kind != uint16_t(FeedbackKind::Commit) && kind != uint16_t(FeedbackKind::Cancel)) return false;
    out.kind = FeedbackKind(kind);
    out.request_id = rd.u32();
    const uint32_t ns = rd.u32();
    if (!rd.ok || ns > kMaxSegments) return false;
    out.chosen.resize(ns);
    for (uint32_t i = 0; i < ns; i++) out.chosen[i] = rd.u32();
    out.text = rd.u16s();
    if (!rd.ok || rd.at != rd.n) { out = Feedback(); return false; }
    return true;
}

}  // namespace voice_inline
}  // namespace shunti
