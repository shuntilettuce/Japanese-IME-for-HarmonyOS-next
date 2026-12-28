#include "settings.h"

#include <algorithm>
#include <cstdio>
#include <system_error>
#include <utility>

#include "json.h"
#include "store.h"

namespace fs = std::filesystem;

namespace shunti {

float typo_bias_of(int level) { return level <= 0 ? 1.f : level >= 2 ? -1.f : 0.f; }

bool theme_parse_color(const std::string& s, int& r, int& g, int& b) {
    if (s.size() != 7 || s[0] != '#') return false;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int v[6];
    for (int i = 0; i < 6; i++) {
        v[i] = hex(s[size_t(i + 1)]);
        if (v[i] < 0) return false;
    }
    r = v[0] * 16 + v[1];
    g = v[2] * 16 + v[3];
    b = v[4] * 16 + v[5];
    return true;
}

std::string theme_color_hex(int r, int g, int b) {
    char buf[8];
    snprintf(buf, sizeof buf, "#%02X%02X%02X", std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
    return buf;
}

bool theme_is_dark(const std::string& theme, bool system_dark) {
    return theme == "dark" || (theme != "light" && system_dark);
}

const ThemeSet& default_theme_set(bool dark) {
    static const ThemeSet light = theme_default_light();
    static const ThemeSet d = theme_default_dark();
    return dark ? d : light;
}

const ThemeSet& active_theme_set(const std::string& theme, const ThemeCustom& custom, bool system_dark) {
    const bool dark = theme_is_dark(theme, system_dark);
    if (theme == "custom") return dark ? custom.dark : custom.light;
    return default_theme_set(dark);
}

namespace {
void read_theme_color(const json::Value* x, std::string& out) {
    if (!x || x->type != json::Value::String) return;
    int r = 0, g = 0, b = 0;
    if (theme_parse_color(x->str, r, g, b)) out = theme_color_hex(r, g, b);
}
void read_theme_int(const json::Value* x, int& out, int lo, int hi) {
    if (x && x->type == json::Value::Number) out = std::clamp(int(x->num), lo, hi);
}
void read_theme_set(const json::Value* v, ThemeSet& t) {
    if (!v || v->type != json::Value::Object) return;
    read_theme_color(v->get("bg"), t.bg);
    read_theme_color(v->get("chip"), t.chip);
    read_theme_color(v->get("strip_bg"), t.strip_bg);
    read_theme_color(v->get("card"), t.card);
    read_theme_color(v->get("accent"), t.accent);
    read_theme_color(v->get("accent_soft"), t.accent_soft);
    read_theme_color(v->get("accent_strong"), t.accent_strong);
    read_theme_color(v->get("text"), t.text);
    read_theme_color(v->get("sub"), t.sub);
    read_theme_color(v->get("sel_bg"), t.sel_bg);
    read_theme_color(v->get("sel_text"), t.sel_text);
    read_theme_color(v->get("border"), t.border);
    read_theme_color(v->get("tip_bg"), t.tip_bg);
    read_theme_color(v->get("tip_border"), t.tip_border);
    read_theme_color(v->get("tip_text"), t.tip_text);
    for (auto kv : {std::make_pair("win_bg", &t.win_bg), std::make_pair("win_ctrl", &t.win_ctrl),
                    std::make_pair("win_text", &t.win_text), std::make_pair("win_sel", &t.win_sel)}) {
        const json::Value* x = v->get(kv.first);
        if (x && x->type == json::Value::String && x->str.empty()) *kv.second = "";
        else read_theme_color(x, *kv.second);
    }
    if (const json::Value* x = v->get("font"); x && x->type == json::Value::String) {
        std::string f = x->str;
        while (!f.empty() && (f.back() == ' ' || f.back() == '\t' || f.back() == '\r' || f.back() == '\n')) f.pop_back();
        size_t i = 0;
        while (i < f.size() && (f[i] == ' ' || f[i] == '\t' || f[i] == '\r' || f[i] == '\n')) i++;
        f.erase(0, i);
        if (f.size() > 128) f.resize(128);
        t.font = f;
    }
    read_theme_int(v->get("radius"), t.radius, 0, 32);
    read_theme_int(v->get("font_scale"), t.font_scale, 50, 200);
    read_theme_int(v->get("opacity"), t.opacity, 20, 100);
    read_theme_int(v->get("row_spacing"), t.row_spacing, 0, 24);
}
void read_theme_custom(const json::Value* v, ThemeCustom& c) {
    if (!v || v->type != json::Value::Object) return;
    read_theme_set(v->get("light"), c.light);
    read_theme_set(v->get("dark"), c.dark);
}
std::string theme_set_json(const ThemeSet& t, const std::string& pad) {
    const std::string close_pad = pad.size() >= 2 ? pad.substr(0, pad.size() - 2) : pad;
    auto line = [&](const char* k, const std::string& v, bool last = false) {
        return pad + "\"" + k + "\": " + v + (last ? "\n" : ",\n");
    };
    std::string o = "{\n";
    o += line("bg", json::quote(t.bg));
    o += line("chip", json::quote(t.chip));
    o += line("strip_bg", json::quote(t.strip_bg));
    o += line("card", json::quote(t.card));
    o += line("accent", json::quote(t.accent));
    o += line("accent_soft", json::quote(t.accent_soft));
    o += line("accent_strong", json::quote(t.accent_strong));
    o += line("text", json::quote(t.text));
    o += line("sub", json::quote(t.sub));
    o += line("sel_bg", json::quote(t.sel_bg));
    o += line("sel_text", json::quote(t.sel_text));
    o += line("border", json::quote(t.border));
    o += line("tip_bg", json::quote(t.tip_bg));
    o += line("tip_border", json::quote(t.tip_border));
    o += line("tip_text", json::quote(t.tip_text));
    o += line("win_bg", json::quote(t.win_bg));
    o += line("win_ctrl", json::quote(t.win_ctrl));
    o += line("win_text", json::quote(t.win_text));
    o += line("win_sel", json::quote(t.win_sel));
    o += line("font", json::quote(t.font));
    o += line("radius", std::to_string(t.radius));
    o += line("font_scale", std::to_string(t.font_scale));
    o += line("opacity", std::to_string(t.opacity));
    o += line("row_spacing", std::to_string(t.row_spacing), true);
    o += close_pad + "}";
    return o;
}
}  // namespace

std::string theme_custom_json(const ThemeCustom& c) {
    std::string o = "{\n  \"theme_custom\": {\n";
    o += "    \"light\": " + theme_set_json(c.light, "      ") + ",\n";
    o += "    \"dark\": " + theme_set_json(c.dark, "      ") + "\n";
    o += "  }\n}\n";
    return o;
}

bool parse_theme_custom(const std::string& text, ThemeCustom& out) {
    json::Value v;
    if (!json::Parser(text).parse(v) || v.type != json::Value::Object) return false;
    const json::Value* tc = v.get("theme_custom");
    if (tc) {
        if (tc->type != json::Value::Object) return false;
        if (!tc->get("light") && !tc->get("dark")) return false;
        ThemeCustom c;
        read_theme_custom(tc, c);
        out = c;
        return true;
    }
    if (v.get("light") || v.get("dark")) {
        ThemeCustom c;
        read_theme_custom(&v, c);
        out = c;
        return true;
    }
    return false;
}

bool load_settings(const fs::path& p, Settings& s) {
    s = Settings();
    std::string text;
    if (!read_file(p, text)) return false;
    json::Value v;
    if (!json::Parser(text).parse(v) || v.type != json::Value::Object) { keep_broken(p); return false; }
    auto str = [&](const char* k, std::string& out) {
        const json::Value* x = v.get(k);
        if (x && x->type == json::Value::String) out = x->str;
    };
    auto boolean = [&](const char* k, bool& out) {
        const json::Value* x = v.get(k);
        if (x && x->type == json::Value::Bool) out = x->b;
    };
    str("theme", s.theme);
    if (s.theme != "auto" && s.theme != "light" && s.theme != "dark" && s.theme != "custom") s.theme = "auto";
    if (const json::Value* tc = v.get("theme_custom")) read_theme_custom(tc, s.theme_custom);
    boolean("space_fullwidth", s.space_fullwidth);
    boolean("digits_fullwidth", s.digits_fullwidth);
    boolean("live", s.live);
    boolean("live_commit", s.live_commit);
    boolean("live_display", s.live_display);
    boolean("live_wait", s.live_wait);
    boolean("cand_tree", s.cand_tree);
    boolean("learn_unknown_words", s.learn_unknown_words);
    boolean("infer_readings", s.infer_readings);
    // 12/10: ツリー状の候補バーを既定オンに。tree_v の無い古い設定は一度だけオンに書き換える (後でオフにした人はそのまま)
    if (const json::Value* x = v.get("tree_v"); !x || x->type != json::Value::Number || int(x->num) < 1) s.cand_tree = true;
    boolean("rephrase", s.rephrase);
    boolean("proofread", s.proofread);
    boolean("space_literal", s.space_literal);
    boolean("punct_commit", s.punct_commit);
    boolean("clip_history", s.clip_history);
    boolean("voice_enabled", s.voice_enabled);
    boolean("voice_auto_commit", s.voice_auto_commit);
    str("voice_hold_mode", s.voice_hold_mode);
    if (s.voice_hold_mode != "hold" && s.voice_hold_mode != "toggle") s.voice_hold_mode = "hold";
    boolean("mode_tip", s.mode_tip);
    boolean("voice_learn", s.voice_learn);
    boolean("ai_learn", s.ai_learn);
    boolean("latin_auto", s.latin_auto);
    boolean("typo_fix", s.typo_fix);
    boolean("learn_log", s.learn_log);
    boolean("consent_asked", s.consent_asked);
    boolean("typed_strip", s.typed_strip);
    boolean("caps_alpha", s.caps_alpha);
    boolean("ctrl_space", s.ctrl_space);
    str("model", s.model);
    str("dict", s.dict);
    if (const json::Value* x = v.get("punct"); x && x->type == json::Value::Number) s.punct = int(x->num) & 3;
    str("half_symbols", s.half_symbols);
    if (const json::Value* x = v.get("typo_level"); x && x->type == json::Value::Number) s.typo_level = std::clamp(int(x->num), 0, 2);
    if (const json::Value* x = v.get("ctx_left"); x && x->type == json::Value::Number) s.ctx_left = std::clamp(int(x->num), 0, CTX_LIMIT);
    if (const json::Value* x = v.get("ctx_right"); x && x->type == json::Value::Number) s.ctx_right = std::clamp(int(x->num), 0, CTX_LIMIT);
    if (const json::Value* x = v.get("numpad"); x && x->type == json::Value::Number) s.numpad = std::clamp(int(x->num), 0, 3);
    if (const json::Value* x = v.get("page_size"); x && x->type == json::Value::Number) s.page_size = std::clamp(int(x->num), 5, 9);
    boolean("date_full_paren", s.date_full_paren);
    if (const json::Value* x = v.get("date_top"); x && x->type == json::Value::Number) s.date_top = std::clamp(int(x->num), -1, 12);
    boolean("muhenkan_off", s.muhenkan_off);
    boolean("reconvert", s.reconvert);
    boolean("private_mode", s.private_mode);
    boolean("app_default_open", s.app_default_open);
    str("keymap", s.keymap);
    if (const json::Value* x = v.get("ctrl_keys"); x && x->type == json::Value::String)
        s.ctrl_keys = x->str;
    else
        s.ctrl_keys = keymap_ctrl_chars(s.keymap);
    if (s.ctrl_keys.size() != 5) s.ctrl_keys = keymap_ctrl_chars(s.keymap);
    for (auto& ch : s.ctrl_keys) if (ch >= 'a' && ch <= 'z') ch = char(ch - 32);
    for (auto& ch : s.ctrl_keys) if (!((ch >= 'A' && ch <= 'Z') || ch == '@' || ch == ';' || ch == ':' || ch == '-')) ch = '-';
    str("layout", s.layout);
    if (const json::Value* x = v.get("layout_window"); x && x->type == json::Value::Number) s.layout_window = std::clamp(int(x->num), 20, 400);
    if (const json::Value* x = v.get("layout_overlap"); x && x->type == json::Value::Number) s.layout_overlap = std::clamp(int(x->num), 10, 95);
    if (const json::Value* x = v.get("layout_thumbs"); x && x->type == json::Value::Number) s.layout_thumbs = std::clamp(int(x->num), 0, 2);
    boolean("layout_continuous", s.layout_continuous);
    boolean("layout_thumb_tap", s.layout_thumb_tap);
    boolean("layout_repeat", s.layout_repeat);
    // キー割り当ての一覧。shortcuts_v が 2 ならそのまま、それ以外 (古い設定) は既定を今の設定に合わせて作り、
    // その後ろに自分で足したものを付ける (移し替え)
    std::vector<std::pair<std::string, std::string>> listed;
    if (const json::Value* x = v.get("shortcuts")) {
        if (x->type == json::Value::Array) {
            for (const auto& e : x->arr) {
                if (e.type != json::Value::String) continue;   // 読めない項目は飛ばす
                const size_t eq = e.str.find('=');
                if (eq == std::string::npos || eq == 0 || eq + 1 == e.str.size()) continue;
                listed.emplace_back(e.str.substr(0, eq), e.str.substr(eq + 1));
            }
        }
    }
    if (s.keymap != "atok" && s.keymap != "kotoeri") s.keymap = "msime";
    int shortcuts_v = 0;
    if (const json::Value* x = v.get("shortcuts_v"); x && x->type == json::Value::Number) shortcuts_v = int(x->num);
    if (shortcuts_v >= 2) {
        s.shortcuts = std::move(listed);
        if (shortcuts_v == 2) {   // 12/09 版 3: 声の入力 (Ctrl+Shift+Space) を足す。そのキーか機能を使っていれば足さない
            bool used = false;
            for (auto& p : s.shortcuts) used |= p.first == "Ctrl+Shift+Space" || p.second == "voice_input";
            if (!used) s.shortcuts.push_back({"Ctrl+Shift+Space", "voice_input"});
        }
        if (shortcuts_v <= 3) {   // 版 4: Ctrl 長押しで声の入力 (押している間だけ) を足す。同じキーが既にあれば足さない
            const std::string long_ctrl = press_kind_key("Ctrl", PressKind::Long);
            bool used = false;
            for (auto& p : s.shortcuts) used |= p.first == long_ctrl;
            if (!used) s.shortcuts.push_back({long_ctrl, "voice_input"});
        }
        if (shortcuts_v <= 4)   // 版 5: 部分確定と単語登録。同じキーを使っていれば足さない
            for (auto& d : shortcuts_added_v5(s.keymap)) {
                bool used = false;
                for (auto& p : s.shortcuts) used |= p.first == d.first;
                if (!used) s.shortcuts.push_back(d);
            }
    } else {
        auto defs = build_default_shortcuts(s.keymap, s.ctrl_keys, s.ctrl_space, s.muhenkan_off, s.reconvert);
        defs.insert(defs.end(), listed.begin(), listed.end());
        s.shortcuts = std::move(defs);
    }
    return true;
}

std::string settings_json(const Settings& s) {
    auto b = [](bool x) { return x ? "true" : "false"; };
    std::string o = "{\n";
    o += "  \"theme\": " + json::quote(s.theme) + ",\n";
    o += "  \"theme_custom\": {\n";
    o += "    \"light\": " + theme_set_json(s.theme_custom.light, "      ") + ",\n";
    o += "    \"dark\": " + theme_set_json(s.theme_custom.dark, "      ") + "\n";
    o += "  },\n";
    o += std::string("  \"space_fullwidth\": ") + b(s.space_fullwidth) + ",\n";
    o += "  \"punct\": " + std::to_string(s.punct) + ",\n";
    o += std::string("  \"digits_fullwidth\": ") + b(s.digits_fullwidth) + ",\n";
    o += std::string("  \"live\": ") + b(s.live) + ",\n";
    o += std::string("  \"live_commit\": ") + b(s.live_commit) + ",\n";
    o += std::string("  \"live_display\": ") + b(s.live_display) + ",\n";
    o += std::string("  \"live_wait\": ") + b(s.live_wait) + ",\n";
    o += std::string("  \"cand_tree\": ") + b(s.cand_tree) + ",\n";
    o += std::string("  \"learn_unknown_words\": ") + b(s.learn_unknown_words) + ",\n";
    o += std::string("  \"infer_readings\": ") + b(s.infer_readings) + ",\n";
    o += std::string("  \"rephrase\": ") + b(s.rephrase) + ",\n";
    o += std::string("  \"proofread\": ") + b(s.proofread) + ",\n";
    o += std::string("  \"space_literal\": ") + b(s.space_literal) + ",\n";
    o += std::string("  \"punct_commit\": ") + b(s.punct_commit) + ",\n";
    o += std::string("  \"clip_history\": ") + b(s.clip_history) + ",\n";
    o += std::string("  \"voice_enabled\": ") + b(s.voice_enabled) + ",\n";
    o += std::string("  \"voice_auto_commit\": ") + b(s.voice_auto_commit) + ",\n";
    o += "  \"voice_hold_mode\": " + json::quote(s.voice_hold_mode) + ",\n";
    o += std::string("  \"mode_tip\": ") + b(s.mode_tip) + ",\n";
    o += std::string("  \"voice_learn\": ") + b(s.voice_learn) + ",\n";
    o += std::string("  \"ai_learn\": ") + b(s.ai_learn) + ",\n";
    o += std::string("  \"latin_auto\": ") + b(s.latin_auto) + ",\n";
    o += std::string("  \"typo_fix\": ") + b(s.typo_fix) + ",\n";
    o += std::string("  \"learn_log\": ") + b(s.learn_log) + ",\n";
    o += std::string("  \"consent_asked\": ") + b(s.consent_asked) + ",\n";
    o += std::string("  \"typed_strip\": ") + b(s.typed_strip) + ",\n";
    o += std::string("  \"caps_alpha\": ") + b(s.caps_alpha) + ",\n";
    o += "  \"model\": " + json::quote(s.model) + ",\n";
    o += "  \"dict\": " + json::quote(s.dict) + ",\n";
    o += "  \"half_symbols\": " + json::quote(s.half_symbols) + ",\n";
    o += "  \"numpad\": " + std::to_string(s.numpad) + ",\n";
    o += "  \"typo_level\": " + std::to_string(s.typo_level) + ",\n";
    o += "  \"ctx_left\": " + std::to_string(s.ctx_left) + ",\n";
    o += "  \"ctx_right\": " + std::to_string(s.ctx_right) + ",\n";
    o += "  \"page_size\": " + std::to_string(s.page_size) + ",\n";
    o += std::string("  \"date_full_paren\": ") + b(s.date_full_paren) + ",\n";
    o += "  \"date_top\": " + std::to_string(s.date_top) + ",\n";
    o += std::string("  \"private_mode\": ") + b(s.private_mode) + ",\n";
    o += std::string("  \"app_default_open\": ") + b(s.app_default_open) + ",\n";
    o += "  \"keymap\": " + json::quote(s.keymap) + ",\n";
    o += "  \"layout\": " + json::quote(s.layout) + ",\n";
    o += "  \"layout_window\": " + std::to_string(s.layout_window) + ",\n";
    o += "  \"layout_overlap\": " + std::to_string(s.layout_overlap) + ",\n";
    o += "  \"layout_thumbs\": " + std::to_string(s.layout_thumbs) + ",\n";
    o += std::string("  \"layout_continuous\": ") + b(s.layout_continuous) + ",\n";
    o += std::string("  \"layout_thumb_tap\": ") + b(s.layout_thumb_tap) + ",\n";
    o += std::string("  \"layout_repeat\": ") + b(s.layout_repeat) + ",\n";
    o += "  \"shortcuts_v\": 5,\n";
    o += "  \"tree_v\": 1,\n";
    o += "  \"shortcuts\": [";
    for (size_t i = 0; i < s.shortcuts.size(); i++) {
        if (i) o += ", ";
        o += json::quote(s.shortcuts[i].first + "=" + s.shortcuts[i].second);
    }
    o += "]\n";
    o += "}\n";
    return o;
}

bool save_settings(const fs::path& p, const Settings& s) { return write_file_atomic(p, settings_json(s)); }

const char* model_file_name(const std::string& model) {
    if (model == "light") return "kkc_model_light.bin";
    if (model == "s2") return "kkc_model_s2.bin";   // 比較用の昔のモデル
    if (model == "m5") return "kkc_model_m5.bin";   // 正確 (M5、2026-11-11。英字の辺は mid2)
    if (model == "pure") return "kkc_model_pure.bin";   // クリーン (PureXS + クリーン辞書、2026-11-12。英字の辺は mid2)
    // 高精度 (M4) は廃止: S7 (標準) の方が精度が上で、誤字も直せる (2026-10-14)。前に high を選んでいた人も標準を読む
    return "kkc_model.bin";
}

const char* lex_file_name(const std::string& model, const std::string& dict) {
    return model == "pure" || dict == "clean" ? "kkc_lex_clean.bin" : "kkc_lex.bin";   // クリーン辞書 = Mozc + 教材の語・Wikidata (CC0) の固有名詞
}

const char* variants_file_name(const std::string& model, const std::string& dict) {
    return model == "pure" || dict == "clean" ? "kkc_variants_clean.tsv" : "kkc_variants.tsv";
}

bool SettingsFile::refresh() {
    std::error_code ec;
    fs::file_time_type t = fs::last_write_time(path_, ec);
    bool exists = !ec;
    if (loaded_ && (!exists || t == stamp_)) return false;
    std::string probe;
    if (exists && !read_file(path_, probe)) return false;   // 読めないだけ: 前の設定のまま、次にまた読む
    loaded_ = true;
    stamp_ = t;
    load_settings(path_, s_);
    return true;
}

}  // namespace shunti
