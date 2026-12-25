// ショートカットの押し方 (1回・2回・3回・長押し) と、キーの押下・解放の列から押し方を決める判定。
// Windows (text_service.cpp) と設定 (settings_app.cpp) と core の試験で使う。

#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace shunti {

enum class PressKind { Single = 0, Double = 1, Triple = 2, Long = 3 };

// 2 回・3 回押しを続けて押したとみなす間 (ms)
inline constexpr uint64_t PRESS_MULTI_WINDOW_MS = 300;
// 長押しとみなす押し続ける時間 (ms)
inline constexpr uint64_t PRESS_LONG_HOLD_MS = 400;

inline const char* press_kind_suffix(PressKind k) {
    switch (k) {
        case PressKind::Double: return "@2";
        case PressKind::Triple: return "@3";
        case PressKind::Long: return "@long";
        default: return "";
    }
}

inline std::string press_kind_key(const std::string& base_key, PressKind kind) {
    return base_key + press_kind_suffix(kind);
}

// 保存されたキー文字列の後ろの @2 / @3 / @long を分ける。無ければ Single
inline void split_press_kind(const std::string& stored_key, std::string& base_key, PressKind& kind) {
    kind = PressKind::Single;
    for (PressKind k : {PressKind::Double, PressKind::Triple, PressKind::Long}) {
        const std::string suf = press_kind_suffix(k);
        if (stored_key.size() > suf.size() && stored_key.compare(stored_key.size() - suf.size(), suf.size(), suf) == 0) {
            base_key = stored_key.substr(0, stored_key.size() - suf.size());
            kind = k;
            return;
        }
    }
    base_key = stored_key;
}

struct ShortcutBinding {
    std::string key;   // 押し方の印を含まないキー ("Ctrl+Shift+K"・"Ctrl")
    PressKind press = PressKind::Single;
    std::string func;
    std::string stored_key() const { return press_kind_key(key, press); }
    std::string item() const { return stored_key() + "=" + func; }
};

inline std::string format_shortcut_binding(const ShortcutBinding& b) { return b.item(); }

// settings.json の 1 項目 "キー=機能" を分ける。読めなければ false
inline bool parse_shortcut_binding(const std::string& item, ShortcutBinding& out) {
    const size_t eq = item.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= item.size()) return false;
    out = ShortcutBinding();
    split_press_kind(item.substr(0, eq), out.key, out.press);
    out.func = item.substr(eq + 1);
    return !out.key.empty() && !out.func.empty();
}

// ---- キーの判定 (VK の値は Windows と同じ。core から windows.h を読まないので数字で持つ)
inline constexpr uint32_t SC_VK_SHIFT = 0x10;
inline constexpr uint32_t SC_VK_CONTROL = 0x11;
inline constexpr uint32_t SC_VK_MENU = 0x12;

inline uint32_t normalize_shortcut_vk(uint32_t vk) {
    switch (vk) {
        case 0xA0: case 0xA1: case SC_VK_SHIFT: return SC_VK_SHIFT;
        case 0xA2: case 0xA3: case SC_VK_CONTROL: return SC_VK_CONTROL;
        case 0xA4: case 0xA5: case SC_VK_MENU: return SC_VK_MENU;
        default: return vk;
    }
}

inline bool is_modifier_vk(uint32_t vk) {
    const uint32_t n = normalize_shortcut_vk(vk);
    return n == SC_VK_SHIFT || n == SC_VK_CONTROL || n == SC_VK_MENU;
}

struct PressKey {
    uint32_t vk = 0;
    bool ctrl = false, shift = false, alt = false;
    bool operator==(const PressKey& o) const {
        return vk == o.vk && ctrl == o.ctrl && shift == o.shift && alt == o.alt;
    }
    bool operator!=(const PressKey& o) const { return !(*this == o); }
    bool operator<(const PressKey& o) const {
        return std::tie(vk, ctrl, shift, alt) < std::tie(o.vk, o.ctrl, o.shift, o.alt);
    }
};

// キーの押下・解放の列 (vk は Windows の VK、t は ms) から、1回・2回・3回・長押しを決める。
// 登録したキー (押し方付き) だけを見る。Ctrl・Shift・Alt 自身の割り当ては、ほかのキーを挟まずに押して離した時だけ数える。
class PressDetector {
public:
    struct Input {
        uint32_t vk = 0;
        bool down = false;
        uint64_t t = 0;
    };
    struct Trigger {
        PressKey key;
        PressKind kind = PressKind::Single;
        bool release = false;   // 長押しを離した (kind == Long の時だけ true)
    };

    void clear() {
        keys_.clear();
        down_.clear();
    }

    // キーに押し方の割り当てを足す。1回押しでも、2回・3回・長押しと同じキーにあれば登録する
    void add_binding(const PressKey& key, PressKind kind) {
        KeyState& st = keys_[key];
        switch (kind) {
            case PressKind::Double: st.double_ = true; break;
            case PressKind::Triple: st.triple = true; break;
            case PressKind::Long: st.long_ = true; break;
            default: st.single = true; break;
        }
    }
    bool manages(const PressKey& key) const { return keys_.find(key) != keys_.end(); }
    bool has_multi(const PressKey& key) const {
        auto it = keys_.find(key);
        return it != keys_.end() && (it->second.double_ || it->second.triple);
    }

    std::vector<Trigger> feed(const Input& in) {
        const uint32_t raw = normalize_shortcut_vk(in.vk);
        std::vector<Trigger> out;
        if (in.down) {
            out = finalize_taps(in.t);
            if (down_.count(raw)) return out;   // 押しっぱなしの繰り返し
            const bool ctrl = down_.count(SC_VK_CONTROL) > 0;
            const bool shift = down_.count(SC_VK_SHIFT) > 0;
            const bool alt = down_.count(SC_VK_MENU) > 0;
            for (auto& kv : keys_) {
                const PressKey& bk = kv.first;
                KeyState& st = kv.second;
                if (st.active) {
                    if (bk.vk != raw) {   // 押している間に別のキーが来た: 長押しをやめ、回数も数えない
                        st.dirty = true;
                        st.taps = 0;
                        st.tap_deadline = 0;
                    }
                } else if (st.taps > 0 && !allows_modifier(bk, raw)) {
                    st.taps = 0;
                    st.tap_deadline = 0;
                }
            }
            down_.insert(raw);
            PressKey pk{raw, ctrl, shift, alt};
            if (is_modifier_vk(raw)) {   // 修飾キー自身は、ほかの修飾キーだけを印にする
                if (raw == SC_VK_CONTROL) pk.ctrl = false;
                else if (raw == SC_VK_SHIFT) pk.shift = false;
                else if (raw == SC_VK_MENU) pk.alt = false;
            }
            auto it = keys_.find(pk);
            if (it != keys_.end()) {
                KeyState& st = it->second;
                st.active = true;
                st.down_t = in.t;
                st.dirty = false;
                st.long_fired = false;
                if (st.taps > 0 && in.t > st.tap_deadline) {   // 前の回から間が空いていた
                    st.taps = 0;
                    st.tap_deadline = 0;
                }
            }
            return out;
        }
        if (!down_.count(raw)) return out;
        out = tick(in.t);
        down_.erase(raw);
        for (auto& kv : keys_) {
            const PressKey& bk = kv.first;
            KeyState& st = kv.second;
            if (!st.active || bk.vk != raw) continue;
            st.active = false;
            const bool clean = !st.dirty;
            if (st.long_fired) {
                out.push_back({bk, PressKind::Long, true});
                st.taps = 0;
                st.tap_deadline = 0;
            } else if (clean) {
                if (st.double_ || st.triple) {
                    st.taps += 1;
                    if (st.taps >= 3 && st.triple) {
                        out.push_back({bk, PressKind::Triple, false});
                        st.taps = 0;
                        st.tap_deadline = 0;
                    } else if (st.taps == 2 && st.double_ && !st.triple) {
                        out.push_back({bk, PressKind::Double, false});
                        st.taps = 0;
                        st.tap_deadline = 0;
                    } else if (st.taps == 1 || (st.taps == 2 && st.triple)) {
                        st.tap_deadline = in.t + PRESS_MULTI_WINDOW_MS;
                    } else {
                        st.tap_deadline = in.t + PRESS_MULTI_WINDOW_MS;
                    }
                } else if (st.single) {   // 1回だけ (長押しと両方でも、長押しの時間より前に離せば 1回)
                    out.push_back({bk, PressKind::Single, false});
                    st.taps = 0;
                    st.tap_deadline = 0;
                }
            } else {
                st.taps = 0;
                st.tap_deadline = 0;
            }
            st.dirty = false;
            st.long_fired = false;
        }
        return out;
    }

    std::vector<Trigger> tick(uint64_t now) {
        std::vector<Trigger> out = finalize_taps(now);
        for (auto& kv : keys_) {
            const PressKey& bk = kv.first;
            KeyState& st = kv.second;
            if (!st.active || !st.long_ || st.dirty || st.long_fired) continue;
            if (now >= st.down_t + PRESS_LONG_HOLD_MS) {
                st.long_fired = true;
                st.taps = 0;
                st.tap_deadline = 0;
                out.push_back({bk, PressKind::Long, false});
            }
        }
        return out;
    }

    bool has_pending() const {
        for (auto& kv : keys_) {
            const KeyState& st = kv.second;
            if (st.taps > 0 && !st.active) return true;
            if (st.active && st.long_) return true;
        }
        return false;
    }

    // 押していると覚えているキー全部 (離した通知が届かずに残ったものを、実際のキーと照らして捨てるのに使う)
    std::vector<uint32_t> down_keys() const { return std::vector<uint32_t>(down_.begin(), down_.end()); }

    // いま押している (長押しの割り当てがある) キー。離した通知が届かなかった時に問い合わせるのに使う
    std::vector<PressKey> held_keys() const {
        std::vector<PressKey> out;
        for (auto& kv : keys_)
            if (kv.second.active && kv.second.long_) out.push_back(kv.first);
        return out;
    }

private:
    struct KeyState {
        bool single = false, double_ = false, triple = false, long_ = false;   // 割り当て
        bool active = false;
        uint64_t down_t = 0;
        bool dirty = false;
        bool long_fired = false;
        int taps = 0;
        uint64_t tap_deadline = 0;
    };
    std::map<PressKey, KeyState> keys_;
    std::set<uint32_t> down_;

    static bool allows_modifier(const PressKey& bk, uint32_t raw) {
        if (bk.vk == raw) return true;
        if (bk.ctrl && raw == SC_VK_CONTROL) return true;
        if (bk.shift && raw == SC_VK_SHIFT) return true;
        if (bk.alt && raw == SC_VK_MENU) return true;
        return false;
    }

    std::vector<Trigger> finalize_taps(uint64_t now) {
        std::vector<Trigger> out;
        for (auto& kv : keys_) {
            const PressKey& bk = kv.first;
            KeyState& st = kv.second;
            if (st.taps <= 0 || st.active) continue;
            if (now < st.tap_deadline) continue;
            const int n = st.taps;
            st.taps = 0;
            st.tap_deadline = 0;
            if (n >= 3 && st.triple) out.push_back({bk, PressKind::Triple, false});
            else if (n == 2 && st.double_) out.push_back({bk, PressKind::Double, false});
            else if (st.single) out.push_back({bk, PressKind::Single, false});
        }
        return out;
    }
};

}  // namespace shunti
