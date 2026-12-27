// 学習・辞書・設定のバックアップ (説明は backup.h)。
// 形: "SHUNTI-BACKUP-1\n"、[u32 名前の長さ][名前 (UTF-8)][u64 大きさ][中身] の並び、最後に全体の FNV-1a (u64)。数はリトルエンディアン
#include "backup.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>

#include "flow.h"
#include "store.h"

namespace shunti {
namespace fs = std::filesystem;
namespace {

const std::string MAGIC = "SHUNTI-BACKUP-1\n";
using Files = std::vector<std::pair<std::string, std::string>>;   // 名前・中身

const char* const FIXED[] = {"settings.json", "userdict.json", "learned.json", "style.json", "flow.tsv", "unknown_words.json", "romaji.tsv",
                             "app_open.tsv", "clip_rules.json", "voice_learn.tsv", "ai_learn.bin", "ai_words.bin"};

bool wrapped(const std::string& s, const std::string& head, const std::string& tail) {
    return s.size() > head.size() + tail.size() && s.compare(0, head.size(), head) == 0 && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// バックアップに入れてよい名前か。戻すときもここに無い名前は受け付けない (設定のフォルダの外に書かせない)
bool allowed(const std::string& name) {
    for (const char* f : FIXED) if (name == f) return true;
    std::string base = name;
    const bool extra = wrapped(name, "userdict.d/", ".json");
    if (extra) base = name.substr(11);
    for (unsigned char c : base) if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
    return extra || wrapped(name, "layout_", ".tsv") || wrapped(name, "ai_learn_", ".bin");
}

void put(std::string& o, uint64_t v, int bytes) { for (int i = 0; i < bytes; i++) o.push_back(char(v >> (8 * i) & 0xFF)); }
bool get(const std::string& s, size_t end, size_t& at, uint64_t& v, int bytes) {
    if (end - at < size_t(bytes)) return false;
    v = 0;
    for (int i = 0; i < bytes; i++) v |= uint64_t(uint8_t(s[at + size_t(i)])) << (8 * i);
    at += size_t(bytes);
    return true;
}
uint64_t fnv(const std::string& s, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= uint8_t(s[i]); h *= 1099511628211ULL; }
    return h;
}

bool parse(const std::string& s, Files& out) {
    if (s.size() < MAGIC.size() + 8) return false;
    const size_t end = s.size() - 8;
    size_t at = end;
    uint64_t sum = 0;
    if (!get(s, s.size(), at, sum, 8) || sum != fnv(s, end)) return false;
    at = MAGIC.size();
    while (at < end) {
        uint64_t nl = 0, sz = 0;
        if (!get(s, end, at, nl, 4) || nl == 0 || nl > end - at) return false;
        std::string name = s.substr(at, size_t(nl));
        at += size_t(nl);
        if (!get(s, end, at, sz, 8) || sz > end - at) return false;
        if (allowed(name)) out.push_back({name, s.substr(at, size_t(sz))});   // 知らない名前 (新しい版の物) は飛ばす
        at += size_t(sz);
    }
    return true;
}

bool has(const Files& f, const std::string& name) { return std::any_of(f.begin(), f.end(), [&](auto& x) { return x.first == name; }); }

// 設定のフォルダを files の状態にする
bool replace_state(const fs::path& dir, const Files& files) {
    // 消す学習の控えのうち、AI学習のために保存した文 (C) はこのパソコンの物なので残す。ほかの種類は、戻した後の学習と
    // 合わなくなる (期間を選んで消すと、違う値に戻してしまう) ので捨てる
    std::string recent, kept;
    if (read_file(dir / RECENT_FILE, recent))
        for (size_t i = 0; i < recent.size();) {
            size_t e = recent.find('\n', i);
            if (e == std::string::npos) e = recent.size();
            const size_t t = recent.find('\t', i);
            if (t < e && recent.compare(t + 1, 2, "C\t") == 0) kept += recent.substr(i, e - i) + "\n";
            i = e + 1;
        }
    // 先に空にする。IME が持っている中身はファイルの更新を見て読み直すので、ファイルを消すだけでは残る物がある
    forget_all(dir);
    if (!has(files, "userdict.json")) {
        UserDict d(dir / L"userdict.json");
        d.refresh();
        std::vector<std::pair<u16, u16>> all;
        for (auto& e : d.entries()) all.push_back({e.reading, e.word});
        if (!all.empty()) d.remove_many(all);
    }
    std::error_code ec;
    for (const std::string& name : backup_files(dir)) {
        if (has(files, name) || name == "settings.json" || name == "userdict.json" || name == "learned.json" || name == "style.json" || name == "flow.tsv") continue;
        fs::remove(dir / fs::u8path(name), ec);
    }
    bool ok = kept.empty() || write_file_atomic(dir / RECENT_FILE, kept);
    for (auto& [name, data] : files) {
        const fs::path p = dir / fs::u8path(name);
        fs::create_directories(p.parent_path(), ec);
        ok = write_file_atomic(p, data) && ok;
    }
    return ok;
}

}  // namespace

std::vector<std::string> backup_files(const fs::path& dir) {
    std::vector<std::string> out;
    auto scan = [&](const fs::path& d, const std::string& head) {
        std::error_code ec;
        for (auto it = fs::directory_iterator(d, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code fc;
            if (!it->is_regular_file(fc)) continue;
            const std::string name = head + it->path().filename().u8string();
            if (allowed(name)) out.push_back(name);
        }
    };
    scan(dir, "");
    scan(dir / "userdict.d", "userdict.d/");
    std::sort(out.begin(), out.end());
    return out;
}

std::string make_backup(const fs::path& dir, int* n) {
    std::string o = MAGIC;
    int count = 0;
    for (const std::string& name : backup_files(dir)) {
        std::string data;
        if (!read_file(dir / fs::u8path(name), data)) return std::string();   // 欠けたバックアップを作らない
        put(o, name.size(), 4);
        o += name;
        put(o, data.size(), 8);
        o += data;
        count++;
    }
    put(o, fnv(o, o.size()), 8);
    if (n) *n = count;
    return o;
}

RestoreError restore_backup(const fs::path& dir, const std::string& data, int* n) {
    if (data.compare(0, MAGIC.size(), MAGIC) != 0) return RestoreError::NotBackup;
    Files files, old;
    if (!parse(data, files) || files.empty()) return RestoreError::Broken;
    const std::string before = make_backup(dir);
    if (before.empty() || !parse(before, old) || !write_file_atomic(dir / BACKUP_BEFORE, before)) return RestoreError::WriteFailed;
    if (!replace_state(dir, files)) {
        replace_state(dir, old);
        return RestoreError::WriteFailed;
    }
    if (n) *n = int(files.size());
    return RestoreError::None;
}

}  // namespace shunti
