// 設定・辞書・学習の書き出しと読み込み (説明は backup.h)。#105 (AndroPlus-org さん) の作りを下敷きに、JSON と分類の選択にした
#include "backup.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "flow.h"
#include "json.h"
#include "store.h"

namespace shunti {
namespace fs = std::filesystem;
namespace {

using Files = std::vector<std::pair<std::string, std::string>>;   // 名前・中身

struct Fixed { const char* name; unsigned part; };
const Fixed FIXED[] = {
    {"settings.json", BACKUP_SETTINGS}, {"romaji.tsv", BACKUP_SETTINGS}, {"clip_rules.json", BACKUP_SETTINGS},
    {"userdict.json", BACKUP_DICT},
    {"learned.json", BACKUP_LEARN}, {"style.json", BACKUP_LEARN}, {"flow.tsv", BACKUP_LEARN}, {"unknown_words.json", BACKUP_LEARN},
    {"voice_learn.tsv", BACKUP_LEARN},
    {"ai_learn.bin", BACKUP_AI}, {"ai_words.bin", BACKUP_AI},
    {"app_open.tsv", BACKUP_APPS},
};
const unsigned PARTS[] = {BACKUP_SETTINGS, BACKUP_DICT, BACKUP_LEARN, BACKUP_AI, BACKUP_APPS};

bool wrapped(const std::string& s, const std::string& head, const std::string& tail) {
    return s.size() > head.size() + tail.size() && s.compare(0, head.size(), head) == 0 && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// 名前の分類 (0 = 入れてはいけない名前)。読み込むときもここに無い名前は受け付けない (設定のフォルダの外に書かせない)
unsigned part_of(const std::string& name) {
    for (const Fixed& f : FIXED) if (name == f.name) return f.part;
    const bool extra = wrapped(name, "userdict.d/", ".json");
    const std::string base = extra ? name.substr(11) : name;
    for (unsigned char c : base) if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
    if (extra) return BACKUP_DICT;
    if (wrapped(name, "layout_", ".tsv") || wrapped(name, "layout_", ".bnz") || wrapped(name, "layout_", ".txt")) return BACKUP_SETTINGS;
    if (wrapped(name, "ai_learn_", ".bin")) return BACKUP_AI;
    return 0;
}

bool binary(const std::string& name) { return name.size() > 4 && name.compare(name.size() - 4, 4, ".bin") == 0; }

const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64(const std::string& s) {
    std::string o;
    o.reserve((s.size() + 2) / 3 * 4);
    for (size_t i = 0; i < s.size(); i += 3) {
        uint32_t v = uint32_t(uint8_t(s[i])) << 16;
        if (i + 1 < s.size()) v |= uint32_t(uint8_t(s[i + 1])) << 8;
        if (i + 2 < s.size()) v |= uint8_t(s[i + 2]);
        o += B64[v >> 18 & 63];
        o += B64[v >> 12 & 63];
        o += i + 1 < s.size() ? B64[v >> 6 & 63] : '=';
        o += i + 2 < s.size() ? B64[v & 63] : '=';
    }
    return o;
}
bool unb64(const std::string& s, std::string& out) {
    out.clear();
    uint32_t v = 0;
    int bits = 0;
    for (char c : s) {
        if (c == '=') break;
        const char* p = std::find(B64, B64 + 64, c);
        if (p == B64 + 64) return false;
        v = v << 6 | uint32_t(p - B64);
        bits += 6;
        if (bits >= 8) { bits -= 8; out += char(v >> bits & 0xFF); }
    }
    return true;
}

bool parse(const std::string& s, Files& files, unsigned& parts) {
    json::Value v;
    if (!json::Parser(s).parse(v) || v.type != json::Value::Object) return false;
    const json::Value* tag = v.get("shunti_backup");
    if (!tag || tag->type != json::Value::Number) return false;
    parts = 0;
    if (const json::Value* p = v.get("parts"); p && p->type == json::Value::Array)
        for (auto& x : p->arr)
            for (unsigned k : PARTS)
                if (x.type == json::Value::String && x.str == backup_part_name(k)) parts |= k;
    const json::Value* f = v.get("files");
    if (!f || f->type != json::Value::Object) return false;
    for (auto& [name, val] : f->obj) {
        const unsigned k = part_of(name);
        if (!k || !(parts & k)) continue;   // 知らない名前 (新しい版の物)・parts に無い分類の物は飛ばす
        std::string data;
        if (val.type == json::Value::String) data = val.str;
        else if (val.type == json::Value::Object && val.get("b64")) { if (!unb64(val.get_str("b64"), data)) return false; }
        else return false;
        files.push_back({name, data});
    }
    return parts != 0;
}

bool has(const Files& f, const std::string& name) { return std::any_of(f.begin(), f.end(), [&](auto& x) { return x.first == name; }); }

// parts の分類を files の状態にする (ほかの分類には触らない)
bool replace_state(const fs::path& dir, unsigned parts, const Files& files) {
    std::error_code ec;
    if (parts & BACKUP_LEARN) {
        // IME が持っている中身はファイルの更新を見て読み直すので、ファイルを消すだけでは残る物がある。先に空にする。
        // 学習の控えのうち、AI学習のために保存した文 (C) はこのパソコンの物なので残す
        std::string recent, kept;
        if (read_file(dir / RECENT_FILE, recent))
            for (size_t i = 0; i < recent.size();) {
                size_t e = recent.find('\n', i);
                if (e == std::string::npos) e = recent.size();
                const size_t t = recent.find('\t', i);
                if (t < e && recent.compare(t + 1, 2, "C\t") == 0) kept += recent.substr(i, e - i) + "\n";
                i = e + 1;
            }
        forget_all(dir);
        if (!kept.empty() && !write_file_atomic(dir / RECENT_FILE, kept)) return false;
    }
    if ((parts & BACKUP_DICT) && !has(files, "userdict.json")) {
        UserDict d(dir / L"userdict.json");
        d.refresh();
        std::vector<std::pair<u16, u16>> all;
        for (auto& e : d.entries()) all.push_back({e.reading, e.word});
        if (!all.empty()) d.remove_many(all);
    }
    for (const std::string& name : backup_files(dir, parts)) {
        if (has(files, name) || name == "userdict.json" || name == "learned.json" || name == "style.json" || name == "flow.tsv") continue;
        if (name == "settings.json") continue;   // 設定のファイルは消さない (無ければ初めの値で動く。書き出しには必ず入る)
        fs::remove(dir / fs::u8path(name), ec);
    }
    bool ok = true;
    for (auto& [name, data] : files) {
        const fs::path p = dir / fs::u8path(name);
        fs::create_directories(p.parent_path(), ec);
        ok = write_file_atomic(p, data) && ok;
    }
    return ok;
}

}  // namespace

const char* backup_part_name(unsigned part) {
    switch (part) {
        case BACKUP_SETTINGS: return "settings";
        case BACKUP_DICT: return "dict";
        case BACKUP_LEARN: return "learn";
        case BACKUP_AI: return "ai";
        case BACKUP_APPS: return "apps";
    }
    return "";
}

std::vector<std::string> backup_files(const fs::path& dir, unsigned parts) {
    std::vector<std::string> out;
    auto scan = [&](const fs::path& d, const std::string& head) {
        std::error_code ec;
        for (auto it = fs::directory_iterator(d, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code fc;
            if (!it->is_regular_file(fc)) continue;
            const std::string name = head + it->path().filename().u8string();
            if (part_of(name) & parts) out.push_back(name);
        }
    };
    scan(dir, "");
    scan(dir / "userdict.d", "userdict.d/");
    std::sort(out.begin(), out.end());
    return out;
}

std::string make_backup(const fs::path& dir, unsigned parts, int* n) {
    std::string o = "{\n  \"shunti_backup\": 1,\n  \"parts\": [";
    bool first = true;
    for (unsigned k : PARTS)
        if (parts & k) { o += std::string(first ? "" : ", ") + json::quote(backup_part_name(k)); first = false; }
    o += "],\n  \"files\": {";
    int count = 0;
    for (const std::string& name : backup_files(dir, parts)) {
        std::string data;
        if (!read_file(dir / fs::u8path(name), data)) return std::string();   // 欠けた書き出しを作らない
        o += std::string(count ? "," : "") + "\n    " + json::quote(name) + ": ";
        o += binary(name) ? "{\"b64\": " + json::quote(b64(data)) + "}" : json::quote(data);
        count++;
    }
    o += "\n  }\n}\n";
    if (n) *n = count;
    return o;
}

RestoreError restore_backup(const fs::path& dir, const std::string& data, unsigned* parts_out) {
    if (data.find("\"shunti_backup\"") == std::string::npos) return RestoreError::NotBackup;
    Files files, old;
    unsigned parts = 0, old_parts = 0;
    if (!parse(data, files, parts)) return RestoreError::Broken;
    const std::string before = make_backup(dir, parts);
    if (before.empty() || !parse(before, old, old_parts) || !write_file_atomic(dir / BACKUP_BEFORE, before)) return RestoreError::WriteFailed;
    if (!replace_state(dir, parts, files)) {
        replace_state(dir, parts, old);
        return RestoreError::WriteFailed;
    }
    if (parts_out) *parts_out = parts;
    return RestoreError::None;
}

}  // namespace shunti
