// ユーザー辞書の同期。利用者が選んだ 1 つのファイル (Google ドライブなどの同期フォルダの中) を、各端末がマージする。
// このアプリは通信も認証もしない。ファイルを運ぶのは、利用者が入れている Drive などのアプリ。
//
// 辞書の本体は今までどおり userdict.json。そのほかに 2 つのファイルを使う。
//   同期ファイル   … 端末どうしの受け渡し。語ごとの「変更の番号」と「消した」という記録を持つ
//   dict_sync_state.json … 前回の同期の結果 (この端末だけの控え)。今の辞書と比べて、追加・変更・削除を見つける
//
// マージの決まり: 同じ語 (読みと単語) は、番号の大きい方を採る。同じ番号なら、消した記録より残す方、次に品詞などの字の順。
// どの端末も全部の語の控えを持つので、古い写しを読んだり、ほかの端末の分を上書きしたりしても、次の同期で元に戻る。
// 時計は使わない (端末の時計がずれていても同じ結果になる)。
// バックアップから辞書を戻したときは、無くなった語を「消した」と見なさない (戻した後に登録した語が、全部の端末から消えるため)。
//
// 同期ファイルの形 (UTF-8 の JSON、1 語 1 行)。sum は中身の確かめ (書きかけや壊れたファイルをマージしない):
//   {"shunti_dict_sync":1, "note":"…", "words":[
//     {"r":"読み","w":"単語","p":"noun","g":"","k":"パック","n":1},     n = 変更の番号
//     {"r":"読み","w":"単語","n":2,"x":1}                              x = 消した
//   ],"sum":"16 進 16 桁"}
//   sum = 全部の語を並び順に「r TAB w TAB p TAB g TAB k TAB n TAB x LF」とつないだ UTF-8 の FNV-1a 64 ビット (x は 0 か 1)
//
// ヘッダーだけにしてあるのは、ビルドのファイルの一覧を変えずに済むように。
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "json.h"
#include "store.h"
#include "text.h"

namespace shunti {
namespace dict_sync {

namespace fs = std::filesystem;

constexpr int FORMAT = 1;
constexpr int MAX_N = 1000000000;
constexpr uintmax_t MAX_BYTES = 64u << 20;
constexpr const char* AUTO_PACK = "未知語";   // 自動で覚えた語のパック (unknown_words.h の UNKNOWN_WORD_PACK と同じ)
// 一度にこの数以上、しかも同期している語の半分より多くが消えていたら、ほかの端末に伝える前に確かめる
constexpr size_t HOLD_MIN = 20;
constexpr size_t KEEP_BACKUPS = 7;

using Key = std::pair<std::string, std::string>;   // 読み, 単語 (UTF-8)

struct Rec {
    int n = 0;
    bool alive = false;
    std::string pos, group, pack;
    bool here = false;   // 控えだけが持つ: 前回の同期の後、この端末の辞書にあった
    bool same(const Rec& o) const { return n == o.n && alive == o.alive && pos == o.pos && group == o.group && pack == o.pack; }
    bool newer_than(const Rec& o) const {
        return std::tie(n, alive, pos, group, pack) > std::tie(o.n, o.alive, o.pos, o.group, o.pack);
    }
};
using Table = std::map<Key, Rec>;

inline bool same_table(const Table& a, const Table& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](auto& x, auto& y) { return x.first == y.first && x.second.same(y.second); });
}

enum class Code {
    Ok,
    NotSetUp,        // 同期ファイルを選んでいない
    FileMissing,     // 同期ファイルが無い (Drive が動いていない・消した・移した)
    FileUnreadable,  // 読めない
    FileBroken,      // 書きかけか、壊れている
    NotSyncFile,     // 同期ファイルではない (中身には触らない)
    NewerFormat,     // 新しい版の shunti IME が作った形
    DictUnreadable,  // この端末の辞書を読めない
    DictWriteFailed,
    FileWriteFailed,
    Busy,            // ほかで書き換え中。後でやり直す
};

struct Result {
    Code code = Code::Ok;
    int added = 0, changed = 0, removed = 0;   // この端末の辞書に入れた変更
    int sent = 0;                              // 同期ファイルに入れた変更
    int held = 0;                              // 確かめを待っている削除の数
};

struct Options {
    fs::path dict;    // userdict.json
    fs::path state;   // dict_sync_state.json
    fs::path file;    // 同期ファイル
    fs::path backup;  // 辞書を書き換える前の控えを置くフォルダ (空なら残さない)
    fs::path restored;   // バックアップから戻す直前に書かれるファイル。これが新しくなっていたら、辞書は戻された物 (無くてもよい)
    bool auto_words = false;   // 自動で覚えた語 (未知語パック) も同期する
    bool create = false;       // 同期ファイルが無ければ作る
    bool repair = false;       // 壊れていたら、この端末の控えから作り直す
    enum class Deletes { Hold, Send, Restore } deletes = Deletes::Hold;   // 大量の削除: 待つ・伝える・消さずに戻す
    std::function<void(const std::function<void()>&)> locked;   // 辞書を書き換える間だけ、ほかの処理を待たせる (無ければそのまま)
};

// ---------------------------------------------------------------- 同期ファイルと控えの読み書き

inline std::string checksum(const Table& t) {
    uint64_t h = 14695981039346656037ull;
    auto put = [&](const std::string& s, char end) {
        for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
        h ^= uint8_t(end); h *= 1099511628211ull;
    };
    for (auto& [k, r] : t) {
        put(k.first, '\t'); put(k.second, '\t'); put(r.pos, '\t'); put(r.group, '\t'); put(r.pack, '\t');
        put(std::to_string(r.n), '\t'); put(r.alive ? "0" : "1", '\n');
    }
    char b[20];
    snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

// 控えのファイルだけが持つもの
struct Local {
    bool held = false;      // 確かめを待っている削除がある
    std::string restored;   // 前回の同期までに見た、バックアップから戻した印の時刻
};

// local があれば控えのファイル (この端末の辞書にあるかの印も書く)
inline std::string to_json(const Table& t, const Local* local = nullptr) {
    std::string o = "{\"shunti_dict_sync\":" + std::to_string(FORMAT) + ",\n";
    if (local) o += (local->held ? "\"held\":true,\n" : "") + (local->restored.empty() ? "" : "\"restored\":" + json::quote(local->restored) + ",\n");
    else o += "\"note\":" + json::quote("shunti IME の辞書の同期ファイルです。手で書き換えないでください") + ",\n";
    o += "\"words\":[";
    o.reserve(o.size() + t.size() * 110 + 64);
    bool first = true;
    for (auto& [k, r] : t) {
        o += first ? "\n" : ",\n";
        first = false;
        o += "{\"r\":" + json::quote(k.first) + ",\"w\":" + json::quote(k.second);
        if (r.alive) {
            o += ",\"p\":" + json::quote(r.pos);
            if (!r.group.empty()) o += ",\"g\":" + json::quote(r.group);
            if (!r.pack.empty()) o += ",\"k\":" + json::quote(r.pack);
        }
        o += ",\"n\":" + std::to_string(r.n);
        if (!r.alive) o += ",\"x\":1";
        if (local && r.here) o += ",\"h\":1";
        o += "}";
    }
    return o + "\n],\"sum\":\"" + checksum(t) + "\"}\n";
}

inline Code from_json(const std::string& s0, Table& out, Local* local = nullptr) {
    out.clear();
    const std::string s = s0.compare(0, 3, "\xEF\xBB\xBF") == 0 ? s0.substr(3) : s0;
    // 0 バイトは、作られたばかりのファイル (スマホのファイル選択で作ったときなど)
    if (s.find_first_not_of(" \t\r\n") == std::string::npos) return Code::Ok;
    if (s.find_first_not_of('\0') == std::string::npos) return Code::FileBroken;   // 書いている途中で電源が落ちた
    if (s.substr(0, 256).find("\"shunti_dict_sync\"") == std::string::npos) return Code::NotSyncFile;
    json::Value v;
    if (!json::Parser(s).parse(v) || v.type != json::Value::Object) return Code::FileBroken;
    const json::Value* ver = v.get("shunti_dict_sync");
    if (!ver || ver->type != json::Value::Number) return Code::NotSyncFile;
    if (ver->num > FORMAT) return Code::NewerFormat;
    const json::Value* ws = v.get("words");
    if (!ws || ws->type != json::Value::Array) return Code::FileBroken;
    for (auto& o : ws->arr) {
        const json::Value* n = o.type == json::Value::Object ? o.get("n") : nullptr;
        if (!n || n->type != json::Value::Number || !(n->num >= 1 && n->num <= MAX_N)) { out.clear(); return Code::FileBroken; }
        Key k{o.get_str("r"), o.get_str("w")};
        if (k.first.empty() || k.second.empty()) { out.clear(); return Code::FileBroken; }
        Rec r;
        r.n = int(n->num);
        r.alive = o.get("x") == nullptr;
        if (r.alive) { r.pos = o.get_str("p", "noun"); r.group = o.get_str("g"); r.pack = o.get_str("k"); }
        r.here = o.get("h") != nullptr;
        out[std::move(k)] = std::move(r);
    }
    if (v.get_str("sum") != checksum(out)) { out.clear(); return Code::FileBroken; }
    if (local) { local->held = v.get("held") != nullptr; local->restored = v.get_str("restored"); }
    return Code::Ok;
}

inline Code read_shared(const fs::path& p, std::string& bytes) {
    bytes.clear();
    std::error_code ec;
    const auto st = fs::status(p, ec);   // リンクなら先を見る
    if (st.type() == fs::file_type::not_found) return Code::FileMissing;
    if (ec || !fs::is_regular_file(st)) return Code::FileUnreadable;
    const auto n = fs::file_size(p, ec);
    if (ec) return Code::FileUnreadable;
    if (n > MAX_BYTES) return Code::NotSyncFile;
    return read_file(p, bytes) ? Code::Ok : Code::FileUnreadable;
}

// 同期ファイルは、別名に書いて置き換えるのではなく、そのまま上書きする。置き換えると、リンクが普通のファイルに変わったり、
// Drive で別のファイルとして扱われて、ほかの端末で選んだファイルとのつながりが切れたりするため。
// 書いている途中を読まれても、sum が合わないのでマージされない
inline bool write_shared(const fs::path& p, const std::string& data) {
#ifdef _WIN32
    FILE* f = _wfopen(p.c_str(), L"wb");
#else
    FILE* f = fopen(p.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fflush(f) == 0 && ok;
    return fclose(f) == 0 && ok;
}

// 辞書を書き換える前の控え。1 日 1 つ (その日の最初の変更の前)、新しい方から 7 つ残す
inline void backup_dict(const fs::path& dict, const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::exists(dict, ec)) return;
    fs::create_directories(dir, ec);
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char name[40];
    std::strftime(name, sizeof name, "userdict-%Y%m%d.json", &tm);
    if (fs::exists(dir / name, ec)) return;
    fs::copy_file(dict, dir / name, ec);
    std::vector<fs::path> all;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = to_utf8(it->path().filename().u16string());
        if (n.size() == 22 && n.compare(0, 9, "userdict-") == 0) all.push_back(it->path());
    }
    std::sort(all.begin(), all.end());
    for (size_t i = 0; i + KEEP_BACKUPS < all.size(); i++) fs::remove(all[i], ec);
}

// ---------------------------------------------------------------- 同期

struct Restore { std::string stamp; bool now = false, writing = false; };   // 印の時刻・前回の同期の後に戻した・戻している途中

inline Restore restored_since(const Options& op, const std::string& seen) {
    Restore r;
    std::error_code ec;
    if (op.restored.empty()) return r;
    const auto mark = fs::last_write_time(op.restored, ec);
    if (ec) { r.stamp = seen; return r; }
    r.stamp = std::to_string(mark.time_since_epoch().count());
    if (r.stamp == seen) return r;
    // 印の時刻を控えていない: 同期を始めたときか、この仕組みの無い版の控え。控えより新しい印だけを見る
    if (seen.empty()) {
        const auto st = fs::last_write_time(op.state, ec);
        if (ec || mark <= st) return r;
    }
    // 印を書いてから辞書を書くまでの間は待つ。1 分たっても辞書が古いままなら、途中で止まったと見て進める
    const auto dict = fs::last_write_time(op.dict, ec);
    if ((ec || dict < mark) && fs::file_time_type::clock::now() - mark < std::chrono::minutes(1)) r.writing = true;
    r.now = true;
    return r;
}

inline Result sync(const Options& op) {
    Result res;
    auto fail = [&](Code c) { res.code = c; return res; };
    if (op.file.empty()) return fail(Code::NotSetUp);
    std::error_code ec;
    for (int attempt = 0; attempt < 5; attempt++) {
        // 1. 同期ファイル
        std::string bytes;
        Table remote;
        bool missing = false;
        Code c = read_shared(op.file, bytes);
        if (c == Code::FileMissing && op.create) { missing = true; c = Code::Ok; }
        if (c == Code::Ok) c = from_json(bytes, remote);
        if (c == Code::FileBroken && op.repair) c = Code::Ok;
        if (c != Code::Ok) return fail(c);

        // 2. この端末の辞書と、前回の控え
        // ファイルが無い・壊れていた (退避した) なら、語が減ったのは利用者が消したからではない
        const bool existed = fs::exists(op.dict, ec);
        UserDict d(op.dict);
        d.refresh();
        if (!d.loaded()) return fail(Code::DictUnreadable);
        const bool dict_exists = existed && fs::exists(op.dict, ec);
        if (dict_exists && d.entries().empty() && fs::file_size(op.dict, ec) > 8) return fail(Code::DictUnreadable);   // 空の辞書は [ ] だけ
        const uint32_t ver = d.version();
        Table state;
        Local was;
        {
            std::string s;
            const Code sc = read_shared(op.state, s);
            if (sc == Code::FileUnreadable) return fail(Code::Busy);   // 控えなしで進めると、消した語が戻る
            if (sc == Code::Ok && from_json(s, state, &was) != Code::Ok) { state.clear(); was = Local(); keep_broken(op.state); }
        }
        const Table before = state;
        const Restore back = restored_since(op, was.restored);
        if (back.writing) return fail(Code::Busy);
        // バックアップから戻した辞書: 初めて同期する端末と同じに扱う。戻した語も、同期ファイルにある語も残す
        if (back.now) for (auto& [k, r] : state) r.here = false;

        // 3. 前回から変わった所を控えに入れる
        std::map<Key, const UserDict::Entry*> local;
        for (auto& e : d.entries()) local.emplace(Key{to_utf8(e.reading), to_utf8(e.word)}, &e);
        std::set<Key> keep_local;   // 同期しない語 (自動で覚えた語)
        for (auto& [k, e] : local) {
            auto it = state.find(k);
            const bool skip = !op.auto_words && e->pack == AUTO_PACK;
            auto set = [&](int n) {
                Rec r;
                r.n = std::min(n, MAX_N); r.alive = true; r.pos = e->pos; r.group = e->group; r.pack = e->pack;
                state[k] = std::move(r);
            };
            if (it == state.end()) {
                const auto rm = remote.find(k);
                if (rm != remote.end() && rm->second.alive) continue;   // もう同期されている語: 同期の側の品詞などに合わせる
                if (skip) { keep_local.insert(k); continue; }
                // ほかの端末で消された語でも、この端末がその知らせを受けていなければ残す (初めて同期する端末の語を黙って消さない)
                set(rm == remote.end() ? 1 : rm->second.n + 1);
            } else if (!it->second.alive) {
                if (skip) { keep_local.insert(k); continue; }
                set(it->second.n + 1);   // 消した後に登録し直した
            } else {
                const Rec& r = it->second;
                if (back.now) continue;   // 同期の側の品詞などに合わせる
                if (r.pos == e->pos && r.group == e->group && r.pack == e->pack) continue;
                if (!r.here && skip) continue;
                set(r.n + 1);
            }
        }
        std::vector<Key> gone;
        size_t here = 0;
        for (auto& [k, r] : state) {
            if (!r.alive || !r.here) continue;
            here++;
            if (!local.count(k)) gone.push_back(k);
        }
        std::set<Key> held;
        const bool many = was.held || (gone.size() >= HOLD_MIN && gone.size() * 2 > here);
        if (!dict_exists || op.deletes == Options::Deletes::Restore) {
            for (auto& k : gone) state[k].here = false;   // 下で辞書に戻る
        } else if (many && op.deletes == Options::Deletes::Hold) {
            held.insert(gone.begin(), gone.end());
        } else {
            for (auto& k : gone) { Rec r; r.n = std::min(state[k].n + 1, MAX_N); state[k] = r; }
        }

        // 4. マージ
        for (auto& [k, r] : remote) {
            auto it = state.find(k);
            if (it == state.end()) state.emplace(k, r).first->second.here = false;
            else if (r.newer_than(it->second)) { const bool h = it->second.here; it->second = r; it->second.here = h; }
        }

        // 5. 辞書に入れる (今の並びのまま。新しい語は後ろへ)
        Result now;
        std::vector<UserDict::Entry> next;
        next.reserve(state.size());
        std::set<Key> seen;
        for (auto& e : d.entries()) {
            const Key k{to_utf8(e.reading), to_utf8(e.word)};
            const auto it = state.find(k);
            const bool first = seen.insert(k).second;
            if (it == state.end() || keep_local.count(k)) { next.push_back(e); continue; }
            const Rec& r = it->second;
            if (!r.alive) { if (first) now.removed++; continue; }
            next.push_back(e);
            if (first && (e.pos != r.pos || e.group != r.group || e.pack != r.pack)) {   // 同じ語が 2 行あれば、先の行だけを見る
                next.back().pos = r.pos; next.back().group = r.group; next.back().pack = r.pack;
                now.changed++;
            }
        }
        for (auto& [k, r] : state) {
            const bool in = seen.count(k) > 0;
            if (!r.alive) { r.here = false; continue; }
            if (held.count(k)) { r.here = true; continue; }
            if (!in) {
                if (!op.auto_words && r.pack == AUTO_PACK) { r.here = false; continue; }   // ほかの端末が自動で覚えた語は受け取らない
                next.push_back({from_utf8(k.first), from_utf8(k.second), r.pos, r.group, r.pack});
                now.added++;
            }
            r.here = true;
        }
        now.held = int(held.size());

        // 6. 書く順は 辞書 → 控え → 同期ファイル。途中で止まっても、入れていない語を「消した」と取り違えない
        if (now.added || now.changed || now.removed) {
            backup_dict(op.dict, op.backup);
            UserDict::Replace rep = UserDict::Replace::Failed;
            auto write = [&] { rep = d.replace_all(next, ver); };
            if (op.locked) op.locked(write); else write();
            if (rep == UserDict::Replace::Changed) continue;   // その間に登録・削除があった: 読み直してやり直す
            if (rep != UserDict::Replace::Ok) return fail(Code::DictWriteFailed);
            res.added += now.added; res.changed += now.changed; res.removed += now.removed;
        }
        res.held = now.held;
        const bool here_same = std::equal(before.begin(), before.end(), state.begin(), state.end(), [](auto& a, auto& b) { return a.second.here == b.second.here; });
        const Local is{!held.empty(), back.stamp};
        if (!same_table(before, state) || !here_same || was.held != is.held || was.restored != is.restored)
            if (!write_file_atomic(op.state, to_json(state, &is))) return fail(Code::DictWriteFailed);
        if (same_table(remote, state) && !missing && !bytes.empty() && c == Code::Ok && !op.repair) return res;
        std::string again;
        const Code rc = read_shared(op.file, again);
        if (missing ? rc != Code::FileMissing : (rc != Code::Ok || again != bytes)) continue;   // その間に Drive などが書き換えた
        int sent = 0;
        for (auto& [k, r] : state) { const auto it = remote.find(k); if (it == remote.end() || !it->second.same(r)) sent++; }
        if (missing) fs::create_directories(op.file.parent_path(), ec);
        if (!write_shared(op.file, to_json(state))) return fail(Code::FileWriteFailed);
        res.sent = sent;
        return res;
    }
    return fail(Code::Busy);
}

// ---------------------------------------------------------------- 端末ごとの設定 (dict_sync.json) と、最後の同期の結果 (dict_sync_status.json)
// settings.json に入れないのは、ファイルの場所が端末ごとに違うため

struct Config { std::string file; bool auto_words = false; };   // file: 同期ファイルの場所 (UTF-8)。空 = 同期しない

inline fs::path config_path(const fs::path& dir) { return dir / "dict_sync.json"; }

inline Config load_config(const fs::path& dir) {
    Config c;
    std::string s;
    json::Value v;
    if (!read_file(config_path(dir), s) || !json::Parser(s).parse(v) || v.type != json::Value::Object) return c;
    c.file = v.get_str("file");
    if (const json::Value* a = v.get("auto_words")) c.auto_words = a->type == json::Value::Bool && a->b;
    return c;
}
inline bool save_config(const fs::path& dir, const Config& c) {
    return write_file_atomic(config_path(dir), "{\n  \"file\": " + json::quote(c.file) + ",\n  \"auto_words\": " + (c.auto_words ? "true" : "false") + "\n}\n");
}

inline Options options_for(const fs::path& dir, const Config& c) {
    Options o;
    o.dict = dir / "userdict.json";
    o.state = dir / "dict_sync_state.json";
    o.backup = dir / "userdict_backup";
    o.restored = dir / "before_restore.shuntibackup";
    if (!c.file.empty()) o.file = fs::path(from_utf8(c.file));
    o.auto_words = c.auto_words;
    return o;
}

struct Status { bool any = false; Code code = Code::Ok; int held = 0; long long at = 0, ok_at = 0; };   // 時刻は 1970 年からの秒

inline Status load_status(const fs::path& dir) {
    Status st;
    std::string s;
    json::Value v;
    if (!read_file(dir / "dict_sync_status.json", s) || !json::Parser(s).parse(v) || v.type != json::Value::Object) return st;
    auto num = [&](const char* k) { const json::Value* x = v.get(k); return x && x->type == json::Value::Number ? static_cast<long long>(x->num) : 0; };
    st.any = true;
    st.code = Code(std::clamp(num("code"), 0ll, static_cast<long long>(Code::Busy)));
    st.held = int(num("held"));
    st.at = num("at");
    st.ok_at = num("ok_at");
    return st;
}
inline void save_status(const fs::path& dir, const Result& r) {
    const long long now = static_cast<long long>(std::time(nullptr));
    const long long ok_at = r.code == Code::Ok ? now : load_status(dir).ok_at;
    write_file_atomic(dir / "dict_sync_status.json", "{\"code\":" + std::to_string(int(r.code)) + ",\"held\":" + std::to_string(r.held) +
                      ",\"at\":" + std::to_string(now) + ",\"ok_at\":" + std::to_string(ok_at) + "}\n");
}

}  // namespace dict_sync
}  // namespace shunti
