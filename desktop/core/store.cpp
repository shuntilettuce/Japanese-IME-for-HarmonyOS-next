#include "store.h"
#include "pos_classes.h"

#include <cstdio>

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_set>

#include "json.h"

#ifdef _WIN32
#include <io.h>
#include <process.h>
#define PROCESS_ID _getpid
#define SYNC_FILE(f) _commit(_fileno(f))
#else
#include <unistd.h>
#define PROCESS_ID getpid
#define SYNC_FILE(f) fsync(fileno(f))
#endif

namespace fs = std::filesystem;

namespace shunti {

bool read_file(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// 読めなかった (壊れた) ファイルを、上書きで消さないように別名で残す (learned.json.broken-<秒>)。
// 以前は空のまま動き、次の保存で中身を全部消していた (2026-10-24 の監査)
void keep_broken(const fs::path& p) {
    std::error_code ec;
    const auto t = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    fs::rename(p, fs::path(p.wstring() + L".broken-" + std::to_wstring(t)), ec);
}

// ファイルが本当に無いときだけ空として成功にする。ほかのプロセスが掴んでいて読めないだけなら false
static bool read_or_missing(const fs::path& p, std::string& s) {
    s.clear();
    std::error_code ec;
    if (!fs::exists(p, ec) && !ec) return true;
    return read_file(p, s);
}

bool write_file_atomic(const fs::path& p, const std::string& data) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp" + std::to_string(PROCESS_ID());   // 別のプロセスの保存と混ざらない
#ifdef _WIN32
    FILE* f = _wfopen(tmp.c_str(), L"wb");
#else
    FILE* f = fopen(tmp.c_str(), "wb");
#endif
    if (!f) return false;
    // 名前を替える前にディスクへ書き切る。電源が落ちたときに空のファイルへ置き換わらないように
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size() && fflush(f) == 0 && SYNC_FILE(f) == 0;
    ok = fclose(f) == 0 && ok;
    if (!ok) { fs::remove(tmp, ec); return false; }
    // 書き換えたら時刻を必ず進める。速い PC では前の保存と同じ時刻になり、ほかの所が読み直さなかった (12/23 Arm の runner)
    const fs::file_time_type before = fs::last_write_time(p, ec);
    const bool had = !ec;
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(tmp, ec); return false; }
    if (had && fs::last_write_time(p, ec) <= before && !ec) fs::last_write_time(p, before + std::chrono::milliseconds(1), ec);
    return true;
}

namespace {
bool stamp_of(const fs::path& p, fs::file_time_type& t) {
    std::error_code ec;
    t = fs::last_write_time(p, ec);
    return !ec;
}
}  // namespace

// ---------------------------------------------------------------- 最近の学習の控え

namespace {
constexpr uintmax_t RECENT_MAX_BYTES = 256 * 1024 * 1024;

long long now_sec() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// 新しい半分だけ残す
void recent_trim(const fs::path& p) {
    std::string s;
    if (!read_file(p, s) || s.size() < RECENT_MAX_BYTES / 2) return;
    const size_t e = s.find('\n', s.size() - RECENT_MAX_BYTES / 2);
    if (e != std::string::npos) write_file_atomic(p, s.substr(e + 1));
}
}  // namespace

void recent_add(const fs::path& dir, const std::vector<std::string>& fields) {
    std::string line = std::to_string(now_sec());
    for (auto& f : fields) {
        if (f.find_first_of("\t\n") != std::string::npos) return;
        line += "\t" + f;
    }
    line += "\n";
    const fs::path p = dir / RECENT_FILE;
    {
        std::ofstream f(p, std::ios::binary | std::ios::app);
        if (!f) return;
        f.write(line.data(), std::streamsize(line.size()));
    }
    std::error_code ec;
    const uintmax_t size = fs::file_size(p, ec);
    if (!ec && size >= RECENT_MAX_BYTES) recent_trim(p);
}

void recent_drop(const fs::path& dir, const std::string& kind) {
    const fs::path p = dir / RECENT_FILE;
    std::string s;
    if (!read_file(p, s)) return;
    const std::string mark = "\t" + kind + "\t";
    std::string kept;
    for (size_t st = 0; st < s.size();) {
        size_t e = s.find('\n', st);
        if (e == std::string::npos) e = s.size();
        const size_t tab = s.find('\t', st);
        if (tab == std::string::npos || s.compare(tab, mark.size(), mark) != 0) kept.append(s, st, e + 1 - st);
        st = e + 1;
    }
    write_file_atomic(p, kept);
}

int recent_cut(const fs::path& dir, long long since, const std::string& kinds) {
    const fs::path p = dir / RECENT_FILE;
    std::string s;
    if (!read_file(p, s)) return 0;
    std::string kept;
    int n = 0;
    for (size_t st = 0; st < s.size();) {
        size_t e = s.find('\n', st);
        if (e == std::string::npos) e = s.size();
        long long t = 0;
        for (size_t k = st; k < e && s[k] >= '0' && s[k] <= '9'; k++) t = t * 10 + (s[k] - '0');
        const size_t tab = s.find('\t', st);
        const bool kind = tab != std::string::npos && tab + 1 < e && kinds.find(s[tab + 1]) != std::string::npos &&
                          (tab + 2 >= e || s[tab + 2] == '\t');
        if (t >= since && kind) n++;
        else kept.append(s, st, e + 1 - st);
        st = e + 1;
    }
    if (n > 0) write_file_atomic(p, kept);
    return n;
}

// ---------------------------------------------------------------- 学習

// 確定した文は残さない (12/25 ユーザー: 打った文を PC に保存しない)。AI学習は確定したその場で 1 歩学ぶだけ。
// 前の版が残した C 行は、設定の「左の期間の AI用データを消去」で消せる
void Learning::note_commit(const u16&, const u16&, const u16&) {}

void Learning::refresh() {
    fs::file_time_type t{};
    bool exists = stamp_of(file_, t);
    if (loaded_ && (!exists || t == stamp_)) return;
    std::string s;
    if (!read_or_missing(file_, s)) return;   // 読めないだけ: 持っているものを捨てず、次にまた読む
    loaded_ = true;
    stamp_ = t;
    entries_.clear();
    idx_.clear();   // 下で読めずに戻る道でも、消した項目を指したままにしない
    version_++;
    if (!exists && s.empty()) return;
    json::Value v;
    if (!json::Parser(s).parse(v) || v.type != json::Value::Object) { keep_broken(file_); return; }
    bool weighted = false;
    for (auto& r : v.obj) {
        if (r.first == "@w") { weighted = true; continue; }
        if (r.second.type != json::Value::Object) continue;
        Entry e{from_utf8(r.first), {}};
        for (auto& c : r.second.obj) {
            if (c.first == "@c" && c.second.type == json::Value::Object) {
                for (auto& l : c.second.obj) {
                    Counts cs;
                    if (l.second.type == json::Value::Object)
                        for (auto& x : l.second.obj) if (x.second.type == json::Value::Number) cs.push_back({from_utf8(x.first), int(x.second.num)});
                    if (!cs.empty()) e.ctx.push_back({from_utf8(l.first), std::move(cs)});
                }
                continue;
            }
            if (c.first == "@p" && c.second.type == json::Value::Object) {   // 表記ごとの品詞 (2026-11-06)
                for (auto& x : c.second.obj) if (x.second.type == json::Value::Number) e.pos.push_back({from_utf8(x.first), int(x.second.num)});
                continue;
            }
            if (c.second.type != json::Value::Number) continue;
            if (c.first == "@day") e.day = int(c.second.num);   // 最後に選んだ日 (前の版のファイルには無い)
            else e.counts.push_back({from_utf8(c.first), int(c.second.num)});
        }
        if (!e.counts.empty()) entries_.push_back(std::move(e));
    }
    // 前の版の回数は手で選んだ回数そのものなので、今の数え方 (2 回分) にそろえる
    if (!weighted)
        for (auto& e : entries_)
            for (auto& c : e.counts) if (c.second > 0) c.second *= 2;
    reindex();
}

void Learning::reindex() {
    idx_.clear();
    for (size_t i = 0; i < entries_.size(); i++) idx_[entries_[i].reading] = i;
}

int Learning::today() {
    return int(std::chrono::duration_cast<std::chrono::hours>(std::chrono::system_clock::now().time_since_epoch()).count() / 24);
}

int Learning::last_day(const u16& reading) {
    refresh();
    Entry* e = find(reading);
    return e ? e->day : 0;
}

std::vector<std::pair<u16, int>> Learning::marks() {
    refresh();
    struct Acc { int n = 0, day = 0; };
    std::unordered_map<u16, Acc> by;
    for (auto& e : entries_) {
        int kana = 0;   // かなのまま確定した分は、同じ読みの漢字の印から引く (かなの方が多ければ印を付けない)
        for (auto& c : e.counts) if (c.first == e.reading) kana = std::max(c.second, 0);
        for (auto& c : e.counts) {
            const int n = c.second - kana;
            if (n <= 0) continue;
            u16 r = e.reading, s = c.first;
            while (!r.empty() && !s.empty() && r.back() == s.back() && r.back() >= 0x3041 && r.back() <= 0x3096) { r.pop_back(); s.pop_back(); }
            if (s.empty()) continue;
            Acc& a = by[s];
            a.n += (n + 1) / 2;   // 印の段階は手で選んだ回数で数える
            a.day = std::max(a.day, e.day);
        }
    }
    const int t = today();
    std::vector<std::pair<u16, int>> out;
    for (auto& [s, a] : by) {
        const int c = a.n == 1 ? 1 : a.n == 2 ? 2 : a.n <= 4 ? 3 : a.n <= 9 ? 4 : a.n <= 19 ? 5 : 6;
        const int age = a.day > 0 ? t - a.day : 9999;   // 日付の無い (前の版の) 記録は古いものとして
        const int r = age <= 7 ? 0 : age <= 30 ? 1 : age <= 183 ? 2 : 3;
        out.push_back({s, 1 + (c - 1) * 4 + r});
    }
    return out;
}

void Learning::save() {
    if (!loaded_) return;   // まだ読めていない: 書くと今の中身を上書きしてしまう
    version_++;
    // 手で選ぶと 2 回分と数えた回数。読みの形で書く (数字だと、開いたままのアプリの古い版が消して書き戻し、次に 2 倍になった)
    std::string o = "{\"@w\":{\"@w\":2}";
    for (auto& e : entries_) {
        o += ",";
        o += json::quote(to_utf8(e.reading)) + ":{";
        for (size_t i = 0; i < e.counts.size(); i++) {
            if (i) o += ",";
            o += json::quote(to_utf8(e.counts[i].first)) + ":" + std::to_string(e.counts[i].second);
        }
        if (e.day > 0) o += ",\"@day\":" + std::to_string(e.day);
        if (!e.pos.empty()) {
            o += ",\"@p\":{";
            for (size_t i = 0; i < e.pos.size(); i++) {
                if (i) o += ",";
                o += json::quote(to_utf8(e.pos[i].first)) + ":" + std::to_string(e.pos[i].second);
            }
            o += "}";
        }
        if (!e.ctx.empty()) {
            o += ",\"@c\":{";
            for (size_t i = 0; i < e.ctx.size(); i++) {
                if (i) o += ",";
                o += json::quote(to_utf8(e.ctx[i].first)) + ":{";
                for (size_t k = 0; k < e.ctx[i].second.size(); k++) {
                    if (k) o += ",";
                    o += json::quote(to_utf8(e.ctx[i].second[k].first)) + ":" + std::to_string(e.ctx[i].second[k].second);
                }
                o += "}";
            }
            o += "}";
        }
        o += "}";
    }
    o += "}";
    if (write_file_atomic(file_, o)) stamp_of(file_, stamp_);
}

Learning::Entry* Learning::find(const u16& reading) {
    auto it = idx_.find(reading);
    return it == idx_.end() ? nullptr : &entries_[it->second];
}

// 左の文脈の末尾 CTX_CHARS 字 (サロゲートの途中で切らない)
u16 Learning::left_key(const u16& left) {
    if (left.size() <= CTX_CHARS) return left;
    size_t st = left.size() - CTX_CHARS;
    if ((left[st] & 0xFC00) == 0xDC00) st--;
    return left.substr(st);
}

// 文脈の表に足す (add が負なら引く)。使った文脈を後ろへ。あふれたら先頭の古い文脈を捨てる
void Learning::note(Entry& e, const u16& key, const u16& surface, int add) {
    auto it = std::find_if(e.ctx.begin(), e.ctx.end(), [&](auto& x) { return x.first == key; });
    if (it == e.ctx.end()) {
        if (add < 0) return;
        e.ctx.push_back({key, {}});
        if (e.ctx.size() > MAX_CONTEXTS) e.ctx.erase(e.ctx.begin());
        it = e.ctx.end() - 1;
    } else if (add > 0) {
        std::rotate(it, it + 1, e.ctx.end());
        it = e.ctx.end() - 1;
    }
    Counts& cs = it->second;
    auto c = std::find_if(cs.begin(), cs.end(), [&](auto& x) { return x.first == surface; });
    if (c == cs.end()) {
        if (add > 0) cs.push_back({surface, add});
    } else {
        c->second += add;
        if (c->second <= 0) cs.erase(c);
    }
    if (cs.empty()) e.ctx.erase(it);
}

// その表記の文脈の票を消す。残すと、もう数えない表記が「別の表記の票」として top を止め続ける
void Learning::drop_ctx(Entry& e, const u16& surface) {
    for (auto& x : e.ctx) x.second.erase(std::remove_if(x.second.begin(), x.second.end(), [&](auto& c) { return c.first == surface; }), x.second.end());
    e.ctx.erase(std::remove_if(e.ctx.begin(), e.ctx.end(), [](auto& x) { return x.second.empty(); }), e.ctx.end());
}

Learning::Undo Learning::confirm(const u16& reading, const u16& surface, const u16& left, int lid) {
    refresh();
    Entry* e = find(reading);
    if (!e) return {};
    for (auto& c : e->counts) if (c.first == surface && c.second < 0) return {};   // 消した候補は選び直すまで戻さない
    return record(reading, surface, 1, left, lid);
}

// 表記の品詞の仲間 (pos_classes.h の POS_GROUPS)。分からなければ 0
static char group_of_lid(int lid) { return lid >= 0 && lid < POS_CLASS_COUNT ? POS_GROUPS[lid] : 0; }

int Learning::lid_in(const Entry& e, const u16& surface) {
    for (auto& p : e.pos) if (p.first == surface) return p.second;
    return resolver_ ? resolver_(e.reading, surface) : -1;
}

int Learning::lid_of(const u16& reading, const u16& surface) {
    refresh();
    Entry* e = find(reading);
    if (e) return lid_in(*e, surface);
    return resolver_ ? resolver_(reading, surface) : -1;
}

Learning::Undo Learning::record(const u16& reading, const u16& surface, int add, const u16& left, int lid) {
    // かなのままの表記も数える。数えないと、かなで打ち続けても 1 回選んだ漢字に勝てない (ユーザー 2026-10-31)
    if (reading.empty() || surface.empty()) return {};
    refresh();
    Undo undo{reading, surface};
    undo.left = left_key(left);
    undo.add = add;
    Entry* e = find(reading);
    undo.snap = true;   // 無かった読みは空の表が控え
    if (e) {
        undo.day = e->day;
        for (auto& c : e->counts) if (c.first == surface) undo.count = c.second;
        undo.ctx = e->ctx;
        undo.pos = e->pos;
    }
    u16 left_field = undo.left;   // 控えは 1 行 1 件。タブや改行があると行ごと捨てられる
    for (auto& ch : left_field) if (ch == u'\t' || ch == u'\n' || ch == u'\r') ch = u' ';
    recent_add(file_.parent_path(), {"L", to_utf8(reading), to_utf8(surface), std::to_string(undo.count), std::to_string(undo.day), std::to_string(add), to_utf8(left_field)});
    if (!e) {
        if (entries_.size() >= MAX_READINGS) {
            // 回数が少なく長く使っていない読みを捨てる (回数 1 は 30 日ぶん。20 回以上は同じ扱い)
            // 消した候補 (回数 -1) と、読みに関係なく隠す表記の行 (読みが空) は捨てない
            const int t = today();
            auto score = [&](const Entry& x) {
                int m = 0;
                for (auto& c : x.counts) m = std::max(m, c.second);
                return std::min(m / 2, 20) * 30 - (x.day > 0 ? t - x.day : 365);
            };
            Entry* weakest = nullptr;
            int weak_score = 0;
            for (auto& x : entries_) {
                if (x.reading.empty()) continue;
                bool has_hidden = false;
                for (auto& c : x.counts) if (c.second < 0) has_hidden = true;
                if (has_hidden) continue;
                const int sc = score(x);
                if (!weakest || sc < weak_score) { weakest = &x; weak_score = sc; }
            }
            if (weakest) {
                const size_t i = size_t(weakest - entries_.data());
                const size_t last = entries_.size() - 1;
                idx_.erase(entries_[i].reading);
                if (i != last) {
                    entries_[i] = std::move(entries_[last]);
                    idx_[entries_[i].reading] = i;
                }
                entries_.pop_back();
            }
        }
        entries_.push_back({reading, {}});
        idx_[reading] = entries_.size() - 1;
        e = &entries_.back();
    }
    e->day = today();
    note(*e, undo.left, surface, add);
    if (lid >= 0) {   // 品詞は最後に選んだときのもの
        auto p = std::find_if(e->pos.begin(), e->pos.end(), [&](auto& x) { return x.first == surface; });
        if (p != e->pos.end()) p->second = lid; else e->pos.push_back({surface, lid});
    }
    for (auto& c : e->counts) {
        if (c.first == surface) { c.second = c.second < 0 ? add : c.second + add; save(); return undo; }   // 消した表記を自分で選んだら戻す
    }
    // 表記は 5 つまで。数えるのは選んだ表記だけ (消した表記 = 回数 -1 は枠を食わない。2026-10-24 の監査)。
    // 埋まっていたら、いちばん少なく選んだ表記と入れ替える (以前は 6 つ目を黙って覚えなかった)
    size_t n = 0;
    for (auto& c : e->counts) n += c.second > 0;
    if (n >= MAX_SURFACES) {
        auto weakest = e->counts.end();
        for (auto it = e->counts.begin(); it != e->counts.end(); ++it)
            if (it->second > 0 && (weakest == e->counts.end() || it->second < weakest->second)) weakest = it;
        if (weakest != e->counts.end()) {
            undo.evicted = weakest->first;
            undo.evicted_count = weakest->second;
            drop_ctx(*e, weakest->first);
            const u16 gone = weakest->first;
            e->pos.erase(std::remove_if(e->pos.begin(), e->pos.end(), [&](auto& x) { return x.first == gone; }), e->pos.end());
            e->counts.erase(weakest);
        }
    }
    e->counts.push_back({surface, add});
    save();
    return undo;
}

void Learning::restore(const std::vector<Undo>& us) {
    refresh();
    bool changed = false;
    for (const Undo& u : us) {
        if (u.reading.empty()) continue;
        Entry* e = find(u.reading);
        if (!e) {
            if (u.count == 0) continue;
            entries_.push_back({u.reading, {}});
            idx_[u.reading] = entries_.size() - 1;
            e = &entries_.back();
        }
        auto it = std::find_if(e->counts.begin(), e->counts.end(), [&](auto& c) { return c.first == u.surface; });
        if (it != e->counts.end() && it->second < 0 && !u.hidden) continue;
        if (u.count != 0) {
            if (it != e->counts.end()) it->second = u.count;
            else e->counts.push_back({u.surface, u.count});
        } else if (it != e->counts.end()) {
            e->counts.erase(it);
        }
        if (!u.evicted.empty()) e->counts.push_back({u.evicted, u.evicted_count});
        e->day = u.day;
        if (u.snap) { e->ctx = u.ctx; e->pos = u.pos; }                // record の前の表へ (押し出した文脈・上書きした品詞も戻る)
        else if (u.add != 0) note(*e, u.left, u.surface, -u.add);   // 負 = demote で引いた分を足し戻す
        changed = true;
        if (e->counts.empty()) {
            entries_.erase(entries_.begin() + (e - entries_.data()));
            reindex();
        }
    }
    if (changed) save();
}

Learning::Undo Learning::demote(const u16& reading, const u16& surface, const u16& left, int n) {
    if (reading.empty() || surface.empty() || n <= 0) return {};
    refresh();
    Entry* e = find(reading);
    if (!e) return {};
    auto it = std::find_if(e->counts.begin(), e->counts.end(), [&](auto& c) { return c.first == surface; });
    if (it == e->counts.end() || it->second <= 0) return {};
    Undo undo{reading, surface};
    undo.count = it->second;
    undo.day = e->day;
    undo.left = left_key(left);
    // 文脈の表の票も引く (控えの add は負: restore で足し戻す)
    auto cx = std::find_if(e->ctx.begin(), e->ctx.end(), [&](auto& x) { return x.first == undo.left; });
    if (cx != e->ctx.end()) {
        auto c = std::find_if(cx->second.begin(), cx->second.end(), [&](auto& x) { return x.first == surface; });
        if (c != cx->second.end()) {
            undo.add = -std::min(n, c->second);
            note(*e, undo.left, surface, undo.add);
        }
    }
    it->second -= n;
    if (it->second <= 0) {
        e->counts.erase(it);
        if (e->counts.empty()) {
            entries_.erase(entries_.begin() + (e - entries_.data()));
            reindex();
        }
    }
    save();
    return undo;
}

void Learning::hide(const u16& reading, const u16& surface, bool keep_recent) {
    if (reading.empty() || surface.empty()) return;
    refresh();
    Entry* e = find(reading);
    int prev = 0;
    if (e) for (auto& c : e->counts) if (c.first == surface) prev = c.second;
    if (keep_recent) recent_add(file_.parent_path(), {"H", to_utf8(reading), to_utf8(surface), std::to_string(prev), std::to_string(e ? e->day : 0)});
    if (!e) {
        entries_.push_back({reading, {}});
        idx_[reading] = entries_.size() - 1;
        e = &entries_.back();
    }
    drop_ctx(*e, surface);
    for (auto& c : e->counts)
        if (c.first == surface) { c.second = -1; save(); return; }
    e->counts.push_back({surface, -1});   // 選んだ回数の上限 (MAX_SURFACES) とは別に覚える
    save();
}

bool Learning::hidden(const u16& reading, const u16& surface) {
    refresh();
    if (Entry* g = reading.empty() ? nullptr : find(u16()))   // 読みに関係なく隠す表記 (設定アプリで足したもの)
        for (auto& c : g->counts)
            if (c.second < 0 && !c.first.empty() && surface.find(c.first) != u16::npos) return true;
    if (Entry* e = find(reading))
        for (auto& c : e->counts)
            if (c.first == surface) return c.second < 0;
    // 文節に助詞や送りが付いた形も隠す: 読み あい・表記 愛 なら あいは・愛は (後ろの仮名が読みと表記で同じとき) 12/27
    for (size_t k = 1; k < reading.size(); k++) {
        const u16 tail = reading.substr(k);
        if (surface.size() <= tail.size() || surface.compare(surface.size() - tail.size(), tail.size(), tail) != 0) continue;
        Entry* e = find(reading.substr(0, k));
        if (!e) continue;
        const u16 head = surface.substr(0, surface.size() - tail.size());
        for (auto& c : e->counts)
            if (c.second < 0 && c.first == head) return true;
    }
    return false;
}

std::vector<std::pair<u16, u16>> Learning::hidden_list() {
    refresh();
    std::vector<std::pair<u16, u16>> out;
    for (auto& e : entries_)
        for (auto& c : e.counts)
            if (c.second < 0) out.push_back({e.reading, c.first});
    return out;
}

void Learning::unhide(const u16& reading, const u16& surface) {
    refresh();
    Entry* e = find(reading);
    if (!e) return;
    const size_t n = e->counts.size();
    e->counts.erase(std::remove_if(e->counts.begin(), e->counts.end(), [&](auto& c) { return c.first == surface && c.second < 0; }), e->counts.end());
    if (e->counts.size() == n) return;
    if (e->counts.empty()) {   // 空の項目を残すと save が壊れた JSON を書く
        entries_.erase(entries_.begin() + (e - entries_.data()));
        reindex();
    }
    save();
}

void Learning::unhide_all() {
    refresh();
    bool any = false;
    for (auto& e : entries_) {
        const size_t n = e.counts.size();
        e.counts.erase(std::remove_if(e.counts.begin(), e.counts.end(), [](auto& c) { return c.second < 0; }), e.counts.end());
        any |= e.counts.size() != n;
    }
    if (!any) return;
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [](auto& e) { return e.counts.empty(); }), entries_.end());
    reindex();
    save();
}

std::string Learning::hide_manual(const u16& reading, const u16& surface) {
    if (surface.empty()) return "表記を入れてください";
    if (!reading.empty() && reading == surface) return "読みと同じ表記は消せません";
    if (hidden(reading, surface) && (reading.empty() || find(reading))) {
        Entry* e = find(reading);
        if (e) for (auto& c : e->counts) if (c.first == surface && c.second < 0) return "もう入っています";
    }
    refresh();
    Entry* e = find(reading);
    if (!e) {
        entries_.push_back({reading, {}});
        idx_[reading] = entries_.size() - 1;
        e = &entries_.back();
    }
    drop_ctx(*e, surface);
    for (auto& c : e->counts)
        if (c.first == surface) { c.second = -1; save(); return ""; }
    e->counts.push_back({surface, -1});
    save();
    return "";
}

void Learning::forget(const u16& reading, const u16& surface) {
    refresh();
    for (size_t i = 0; i < entries_.size(); i++) {
        auto& cs = entries_[i].counts;
        if (entries_[i].reading != reading) continue;
        auto it = std::find_if(cs.begin(), cs.end(), [&](auto& c) { return c.first == surface; });
        if (it == cs.end()) return;
        cs.erase(it);
        drop_ctx(entries_[i], surface);
        if (cs.empty()) {
            entries_.erase(entries_.begin() + long(i));
            reindex();
        }
        save();
        return;
    }
}

std::vector<u16> Learning::apply_order(const u16& reading, const std::vector<u16>& cands) {
    refresh();
    Entry* e = find(reading);
    if (!e) {   // 学習の無い読みでも、読みに関係なく隠す表記は外す (12/09)
        std::vector<u16> out;
        for (auto& c : cands) if (!hidden(reading, c)) out.push_back(c);
        return out;
    }
    auto count = [&](const u16& s) { for (auto& c : e->counts) if (c.first == s) return c.second; return 0; };
    // TOP_MIN_COUNT 回以上の表記は先頭へ (回数の多い順)。手で選ぶと 2 回分、選び直さずに確定すると 1 回分足すので、
    // 選び直した表記が先頭に上がり、そのあとモデルの 1 位のまま確定した回数が多ければ元に戻る
    std::vector<u16> boosted, rest;
    for (auto& c : cands) {
        const int n = count(c);
        if (n < 0) continue;   // 消した表記
        if (hidden(reading, c)) continue;   // 読みに関係なく隠す表記 (12/09)
        (n >= TOP_MIN_COUNT ? boosted : rest).push_back(c);
    }
    std::stable_sort(boosted.begin(), boosted.end(), [&](const u16& a, const u16& b) { return count(a) > count(b); });
    boosted.insert(boosted.end(), rest.begin(), rest.end());
    // 英カタカナ辞書の英単語 (全部小文字: いんじぇくしょん → injection) は、学習で上がっても 2 位まで (1 位はカタカナのまま)
    auto english = [](const u16& s) {
        if (s.size() < 2) return false;
        for (char16_t c : s) if (!((c >= u'a' && c <= u'z') || c == u'-')) return false;
        return true;
    };
    bool kana = false;
    for (char16_t c : reading) kana |= c >= 0x80;
    if (kana && boosted.size() >= 2 && english(boosted[0])) std::swap(boosted[0], boosted[1]);
    return boosted;
}

std::vector<u16> Learning::completions(const u16& prefix, size_t max) {
    std::vector<u16> out;
    if (prefix.empty()) return out;
    refresh();
    std::vector<std::pair<u16, int>> all;
    for (auto& e : entries_)
        if (e.reading.size() > prefix.size() && e.reading.compare(0, prefix.size(), prefix) == 0)
            for (auto& c : e.counts) if (c.second >= 4) all.push_back(c);   // 手で 2 回分以上だけ (1 回きりの長い文が続きに出ないように。スマホ版と同じ)
    std::stable_sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.second > b.second; });
    for (auto& c : all) {
        if (out.size() >= max) break;
        if (std::find(out.begin(), out.end(), c.first) == out.end()) out.push_back(c.first);
    }
    return out;
}

std::vector<std::pair<u16, int>> Learning::counts(const u16& reading) {
    refresh();
    Entry* e = find(reading);
    return e ? e->counts : std::vector<std::pair<u16, int>>{};
}

u16 Learning::top(const u16& reading, const u16& left, int lid) {
    refresh();
    Entry* e = find(reading);
    if (!e) return u16();
    // 品詞 (2026-11-06): 置き換える所の品詞の仲間 (want) と同じ仲間の表記は、その仲間の中の票だけでも「ほとんどこれ」と
    // 言えれば置き換える (か を助詞で、化 を接尾で選んでいる読みでも、接尾の所は 化 に)。品詞の分からない表記はどの仲間にも入れる
    const char want = group_of_lid(lid);
    auto same = [&](const u16& s) { if (!want) return true; const char g = group_of_lid(lid_in(*e, s)); return !g || g == want; };
    const u16 key = left_key(left);
    const Counts* here = nullptr;
    int all = 0;
    for (auto& x : e->ctx)
        if (x.first == key) {
            here = &x.second;
            for (auto& c : x.second) all += c.second;
        }
    // 文脈を問わずに置き換えるのは、その読みでほかの表記がほとんど選ばれていないときだけ (ほかの票が 1/4 以下)。
    // 用途の違う表記を両方選ぶ短い読み (か/化・と/都) は、ほかの文脈で選んだ回数どうしで取り合い、初めての文脈で
    // 交互に入れ替わった (ユーザー 2026-11-06)。そういう読みは同じ左の文脈で選んだときだけ置き換え、ほかはモデルに任せる
    // 品詞で絞る形 (仲間の違う表記は置き換えない) は、入力ログを時刻順になぞると 直した 3・壊した 22 で悪かった
    // (モデルの経路の品詞が違うから選び直している所まで止める)。仲間の中で数えるのは、置き換えてよい条件を足す側だけ
    int total = 0, total_all = 0;
    for (auto& c : e->counts) if (c.second > 0) { total_all += c.second; if (same(c.first)) total += c.second; }
    u16 best;
    int n = TOP_MIN_COUNT - 1;
    for (auto& c : e->counts) {
        if (c.second <= n) continue;
        int mine = 0;
        if (here) for (auto& h : *here) if (h.first == c.first) mine = h.second;
        const int against = all - mine;
        const bool dominant = (total_all - c.second) * 4 <= c.second || (want && same(c.first) && (total - c.second) * 4 <= c.second);
        if (mine - against >= SAME_CTX_MIN || (c.second >= ANY_CTX_MIN && against == 0 && dominant)) { n = c.second; best = c.first; }
    }
    return best;
}

std::vector<Learning::Strong> Learning::strong(int min) {
    refresh();
    std::vector<Strong> out;
    // ほかの表記も選んでいる読み (ほかの票が 1/4 を超える: か/化・し/死) は入れない。網の中ではどの文脈でも安くなるので、
    // 用途の違う所まで引っぱった (していない -> し/ていない。ユーザー 2026-11-06)。そういう読みは top の文脈ごとの置き換えだけ
    // 品詞ごとに分ける (2026-11-06): ほかの票は同じ品詞の仲間の表記だけで数える (か の助詞と 化 の接尾は取り合わない)
    for (auto& e : entries_) {
        std::vector<int> lids;
        for (auto& c : e.counts) lids.push_back(c.second > 0 ? lid_in(e, c.first) : -1);
        for (size_t i = 0; i < e.counts.size(); i++) {
            const auto& c = e.counts[i];
            if (c.second < min) continue;
            const char g = group_of_lid(lids[i]);
            int total = 0;
            for (size_t k = 0; k < e.counts.size(); k++)
                if (e.counts[k].second > 0 && (!g || !group_of_lid(lids[k]) || group_of_lid(lids[k]) == g)) total += e.counts[k].second;
            if ((total - c.second) * 4 <= c.second) out.push_back({e.reading, c.first, c.second, lids[i]});
        }
    }
    return out;
}

void Learning::clear() {
    entries_.clear();
    idx_.clear();
    loaded_ = true;
    save();
    std::error_code ec;
    fs::path pk = file_;
    pk += ".pre-kana";
    fs::remove(pk, ec);   // release_kana の前の控えも学習なので一緒に消す
}

int Learning::release_kana(const std::function<bool(const u16&)>& kana_first) {
    refresh();
    int fixed = 0;
    for (auto& e : entries_) {
        if (e.reading.size() > 5) continue;   // 入力ログで負けた読みは 5 字まで
        int best = 0, kana = 0;
        for (auto& c : e.counts) {
            if (c.first == e.reading) kana = c.second;
            else best = std::max(best, c.second);
        }
        if (best < TOP_MIN_COUNT || kana > best || !kana_first(e.reading)) continue;
        for (auto& c : e.counts) if (c.first != e.reading && c.second > 0) { c.second = 0; drop_ctx(e, c.first); }   // 0 なら、古い版が @w を落として回数が 2 倍になっても 1 位に戻らない
        fixed++;
    }
    if (fixed) save();
    return fixed;
}

// ---------------------------------------------------------------- ユーザー辞書

namespace {
struct Tmpl { const char16_t* r; const char16_t* s; };
// 品詞を写す代表語 (どれも辞書にあることを確かめてある。Android 版と同じ)
struct Godan { char16_t last; const char16_t* r; const char16_t* s; const char16_t* sufs; };
const Godan GODAN[] = {
    {u'う', u"かう", u"買う", u"わいうえおっ"}, {u'く', u"かく", u"書く", u"かきくけこい"},
    {u'ぐ', u"およぐ", u"泳ぐ", u"がぎぐげごい"}, {u'す', u"はなす", u"話す", u"さしすせそ"},
    {u'つ', u"まつ", u"待つ", u"たちつてとっ"}, {u'ぬ', u"しぬ", u"死ぬ", u"なにぬねのん"},
    {u'ぶ', u"あそぶ", u"遊ぶ", u"ばびぶべぼん"}, {u'む', u"よむ", u"読む", u"まみむめもん"},
    {u'る', u"はしる", u"走る", u"らりるれろっ"},
};
const char16_t* ICHIDAN[] = {u"", u"る", u"れ", u"ろ", u"よ"};                          // 代表語 食べる
const char16_t* ADJ[] = {u"い", u"く", u"かっ", u"けれ", u"かろ", u"き", u"さ", u"そう"};   // 代表語 高い

const Godan* godan_of(char16_t last) {
    for (auto& g : GODAN) if (g.last == last) return &g;
    return nullptr;
}
bool ends_with(const u16& s, const u16& t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }
}  // namespace

namespace {
void parse_entries(const std::string& s, std::vector<UserDict::Entry>& out) {
    json::Value v;
    if (!json::Parser(s).parse(v) || v.type != json::Value::Array) return;
    for (auto& o : v.arr) {
        if (o.type != json::Value::Object) continue;
        UserDict::Entry e{from_utf8(o.get_str("r")), from_utf8(o.get_str("w")), o.get_str("p", "noun"), o.get_str("g"), o.get_str("k")};
        if (!e.reading.empty() && !e.word.empty()) out.push_back(std::move(e));
    }
}
}  // namespace

// 追加の辞書: userdict.d の *.json を名前の順に読む。シンボリックリンクの先も読む (Git で管理している辞書を指せるように)。
// 壊れたファイルは飛ばすだけで、書き換えも退避もしない (持ち主の物なので)
bool UserDict::refresh_extras() {
    // 打つたびに呼ばれるので、フォルダを見るのは 2 秒に 1 回まで (最初の 1 回はすぐ)
    const auto now = std::chrono::steady_clock::now();
    if (extras_checked_ && now - extras_at_ < std::chrono::seconds(2)) return false;
    extras_checked_ = true;
    extras_at_ = now;
    std::error_code ec;
    const fs::path dir = extra_dir();
    std::vector<fs::path> files;
    if (fs::is_directory(dir, ec))
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path& p = it->path();
            std::error_code e2;
            if (p.extension() == ".json" && fs::is_regular_file(p, e2)) files.push_back(p);
        }
    std::sort(files.begin(), files.end());
    std::string sig;
    for (auto& p : files) {
        std::error_code e2;
        const auto sz = fs::file_size(p, e2);
        const auto t = fs::last_write_time(p, e2);
        sig += p.filename().string() + '\t' + std::to_string(e2 ? 0 : sz) + '\t' + std::to_string(t.time_since_epoch().count()) + '\n';
    }
    if (sig == extras_sig_) return false;
    extras_sig_ = std::move(sig);
    extras_.clear();
    for (auto& p : files) {
        std::string s;
        if (read_file(p, s)) parse_entries(s, extras_);
    }
    version_++;
    return true;
}

bool UserDict::refresh() {
    const bool extra = refresh_extras();
    fs::file_time_type t{};
    bool exists = stamp_of(file_, t);
    if (loaded_ && (!exists || t == stamp_)) return extra;
    std::string s;
    if (!read_or_missing(file_, s)) return false;
    loaded_ = true;
    stamp_ = t;
    entries_.clear();
    version_++;
    if (!exists && s.empty()) return true;
    json::Value v;
    if (!json::Parser(s).parse(v) || v.type != json::Value::Array) { keep_broken(file_); return true; }
    parse_entries(s, entries_);
    return true;
}

// 読みは英数字・記号も使える (＠ほーむ・ｗｗ)。打った読みが全角でも半角でも当たるように、比べるときは半角にそろえる
static u16 reading_key(const u16& r) { return to_halfwidth_ascii(r); }

std::vector<u16> UserDict::lookup(const u16& reading) const {
    std::vector<u16> out;
    const u16 k = reading_key(reading);
    each([&](const Entry& e) { if (reading_key(e.reading) == k && std::find(out.begin(), out.end(), e.word) == out.end()) out.push_back(e.word); });
    return out;
}

// MS-IME・Google 日本語入力 (Mozc)・ATOK の品詞名 -> 内部の品詞 (pos, group)。知らない名前は名詞
std::pair<std::string, std::string> UserDict::pos_from_label(const u16& label) {
    const std::string l = to_utf8(label);
    auto has = [&](const char* s) { return l.find(s) != std::string::npos; };
    if (has("短縮")) return {"abbrev", ""};
    if (has("顔文字")) return {"kaomoji", ""};
    if (has("人名") || has("固有人") || l == "姓" || l == "名") return {"person", ""};   // ATOK: 固有人姓・固有人名・固有人他
    if (has("地名")) return {"place", ""};
    if (has("組織") || has("固有")) return {"org", ""};   // ATOK: 固有組織・固有商品・固有一般
    if (has("感動詞")) return {"interjection", ""};   // 「動詞」を含むので動詞より先に (ありがとう が五段にされていた)
    if (has("形容動詞")) return {"noun", ""};   // 有名・静か: 名詞と同じに扱う (「動詞」に当てない)
    if (has("変") && has("動詞")) return {"noun", ""};   // サ変・ザ変・カ変の動詞: 活用の形を持たない (サ変は import_text が「する」を外す)
    if (has("一段")) return {"verb", "ichidan"};
    if (has("動詞") || has("行五段")) return {"verb", "godan"};   // ATOK は「カ行五段」のように「動詞」が付かない
    if (has("形容詞")) return {"adjective", ""};
    if (has("副詞")) return {"adverb", ""};
    return {"noun", ""};
}

// ATOK の単語ファイルの動詞・形容詞を、終止形で登録できる形に直す。活用語尾の無い形 (かく / 描 の代わりに か / 描) で書かれていれば
// 語尾を足し、サ変動詞 (愛する) は「する」を外して名詞にする (名詞 + する で全部の活用が出る)
static void fix_atok_verb(const u16& label, const std::string& pos, const std::string& group, u16& reading, u16& word) {
    auto trim = [](u16& s) { while (!s.empty() && (s.back() == u' ' || s.back() == 0x3000)) s.pop_back(); };
    trim(reading);
    trim(word);
    if (reading.empty() || word.empty()) return;
    if (label.find(u"サ変動詞") != u16::npos) {
        if (reading.size() > 2 && word.size() > 2 && ends_with(reading, u"する") && ends_with(word, u"する")) {
            reading.resize(reading.size() - 2);
            word.resize(word.size() - 2);
        }
        return;
    }
    u16 end;
    if (pos == "adjective") end = u"い";
    else if (pos == "verb" && group == "ichidan") end = u"る";
    else if (pos == "verb") {
        static const char16_t* ROW[][2] = {{u"カ行", u"く"}, {u"ガ行", u"ぐ"}, {u"サ行", u"す"}, {u"タ行", u"つ"}, {u"ナ行", u"ぬ"}, {u"バ行", u"ぶ"},
                                           {u"マ行", u"む"}, {u"ラ行", u"る"}, {u"ワ行", u"う"}, {u"ア行", u"う"}, {u"ハ行", u"う"}};
        for (auto& r : ROW) if (label.find(r[0]) != u16::npos) { end = r[1]; break; }
    }
    if (end.empty() || (ends_with(to_hiragana(reading), end) && ends_with(word, end))) return;
    reading += end;
    word += end;
}

// MS-IME の品詞名 (CSV も同じ名前で書く)
static u16 ms_label(const UserDict::Entry& e) {
    if (e.pos == "person") return u"人名";
    if (e.pos == "place") return u"地名その他";
    if (e.pos == "org") return u"固有名詞";
    if (e.pos == "abbrev") return u"短縮よみ";
    if (e.pos == "kaomoji") return u"顔文字";
    if (e.pos == "verb") return e.group == "ichidan" ? u"動詞一段" : u"動詞五段";
    if (e.pos == "adjective") return u"形容詞";
    if (e.pos == "adverb") return u"副詞";
    if (e.pos == "interjection") return u"感動詞";
    return u"名詞";
}

// Google 日本語入力 / Mozc の品詞名。五段の動詞は行まで (最後のかなで決まる)
static u16 mozc_label(const UserDict::Entry& e) {
    if (e.pos == "place") return u"地名";
    if (e.pos == "org") return u"組織";
    if (e.pos == "verb") {
        if (e.group == "ichidan") return u"動詞一段";
        static const char16_t* ROW[][2] = {{u"う", u"ワ"}, {u"く", u"カ"}, {u"ぐ", u"ガ"}, {u"す", u"サ"}, {u"つ", u"タ"},
                                           {u"ぬ", u"ナ"}, {u"ぶ", u"バ"}, {u"む", u"マ"}, {u"る", u"ラ"}};
        for (auto& r : ROW)
            if (!e.reading.empty() && e.reading.back() == r[0][0]) return u"動詞" + u16(r[1]) + u"行五段";
        return u"動詞ラ行五段";
    }
    return ms_label(e);
}

u16 UserDict::export_text() const {
    u16 o = u"!Microsoft IME Dictionary Tool\r\n!shunti IME から書き出し\r\n";
    for (auto& e : entries_) o += e.reading + u"\t" + e.word + u"\t" + ms_label(e) + u"\r\n";
    return o;
}

std::string UserDict::export_bytes(Format f, const std::string* pack, int* n) const {
    int count = 0;
    auto want = [&](const Entry& e) { return !pack || e.pack == *pack; };
    if (f == Format::MsIme) {   // MS-IME と同じ UTF-16 (BOM つき)。この IME の読み込みにも使える
        u16 o = u"!Microsoft IME Dictionary Tool\r\n!shunti IME から書き出し\r\n";
        if (pack && !pack->empty()) o += u"!パック: " + from_utf8(*pack) + u"\r\n";
        for (auto& e : entries_) if (want(e)) { o += e.reading + u"\t" + e.word + u"\t" + ms_label(e) + u"\r\n"; count++; }
        std::string b = "\xFF\xFE";
        for (char16_t c : o) { b += char(c & 0xFF); b += char(c >> 8); }
        if (n) *n = count;
        return b;
    }
    // CSV: 読み,語句,品詞 (表計算ソフトで開けるよう BOM つきの UTF-8)。, や " を含む欄は "" で囲む
    // Mozc: 読み<TAB>単語<TAB>品詞<TAB>コメント (Google 日本語入力の「エクスポート」と同じ)
    auto csv = [](const u16& s) {
        std::string t = to_utf8(s);
        if (t.find_first_of(",\"\r\n") == std::string::npos) return t;
        std::string q = "\"";
        for (char c : t) { if (c == '"') q += '"'; q += c; }
        return q + "\"";
    };
    std::string o = f == Format::Csv ? "\xEF\xBB\xBF" : "";
    for (auto& e : entries_) {
        if (!want(e)) continue;
        if (f == Format::Csv) o += csv(e.reading) + "," + csv(e.word) + "," + to_utf8(ms_label(e)) + "\r\n";
        else o += to_utf8(e.reading) + "\t" + to_utf8(e.word) + "\t" + to_utf8(mozc_label(e)) + "\t\n";
        count++;
    }
    if (n) *n = count;
    return o;
}

std::vector<std::string> UserDict::packs() const {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (auto& e : entries_)
        if (!e.pack.empty() && seen.insert(e.pack).second) out.push_back(e.pack);
    return out;
}

// (読み, 表記) を 1 つの鍵に (表の検索用。読みにも表記にも 0 の字は入らない)
static u16 pair_key(const u16& r, const u16& w) { return r + u16(1, u'\0') + w; }

int UserDict::add_missing(const std::vector<std::pair<u16, u16>>& items, const std::string& pack, const std::string& pos) {
    refresh();
    std::unordered_set<u16> have;
    have.reserve(entries_.size() * 2 + items.size() + 16);
    for (auto& e : entries_) have.insert(pair_key(e.reading, e.word));
    int n = 0;
    for (auto& it : items) {
        Entry en;
        if (!make_entry(it.first, it.second, pos, "", pack, en).empty()) continue;
        if (!have.insert(pair_key(en.reading, en.word)).second) continue;
        entries_.push_back(std::move(en));
        n++;
    }
    if (n) save();
    return n;
}

bool UserDict::remove_from_pack(const u16& reading, const u16& word, const std::string& pack) {
    refresh();
    auto it = std::find_if(entries_.begin(), entries_.end(),
                           [&](const Entry& e) { return e.reading == reading && e.word == word && e.pack == pack; });
    if (it == entries_.end()) return false;
    entries_.erase(it);
    save();
    return true;
}

int UserDict::move_to_pack(const std::vector<std::pair<u16, u16>>& items, const std::string& pack) {
    refresh();
    std::unordered_set<u16> want;
    for (auto& it : items) want.insert(pair_key(it.first, it.second));
    int n = 0;
    for (auto& e : entries_)
        if (e.pack != pack && want.count(pair_key(e.reading, e.word))) { e.pack = pack; n++; }
    if (n) save();
    return n;
}

void UserDict::rename_pack(const std::string& from, const std::string& to) {
    refresh();
    if (from.empty() || to.empty() || from == to) return;
    bool any = false;
    for (auto& e : entries_) if (e.pack == from) { e.pack = to; any = true; }
    if (any) save();
}

int UserDict::remove_pack(const std::string& name, bool with_words) {
    refresh();
    if (name.empty()) return 0;
    int n = 0;
    for (auto& e : entries_) if (e.pack == name) n++;
    if (!n) return 0;
    if (with_words) entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.pack == name; }), entries_.end());
    else for (auto& e : entries_) if (e.pack == name) e.pack.clear();
    save();
    return n;
}

// まとめて登録: MS-IME の「一覧の出力」(読み<TAB>語句<TAB>品詞、! で始まる行は説明) や、読み,語句,品詞 の CSV、
// ATOK の単語ファイル (1 行目が !!ATOK_TANGO_TEXT_HEADER_1)。
// 返り値: (登録できた数, 登録できなかった行の説明)
std::pair<int, std::vector<std::string>> UserDict::import_text(const u16& text, const std::string& pack, bool trim_surface) {
    // 読み直し・重なりの確かめ・保存はまとめて 1 回 (1 語ごとにファイル全体を書き直していて、8000 語で 2 分止まった。2026-11-18)
    refresh();
    std::unordered_set<u16> have;
    have.reserve(entries_.size() * 2 + 1024);
    for (auto& e : entries_) have.insert(pair_key(e.reading, e.word));
    int ok = 0, line_no = 0;
    std::vector<std::string> bad;
    bool atok = false;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find(u'\n', i);
        if (j == u16::npos) j = text.size();
        u16 line = text.substr(i, j - i);
        i = j + 1;
        line_no++;
        if (!line.empty() && line.back() == u'\r') line.pop_back();
        if (!line.empty() && line[0] == 0xFEFF) line.erase(0, 1);
        if (line.compare(0, 6, u"!!ATOK") == 0 || line.compare(0, 6, u"!!atok") == 0) atok = true;
        if (line.empty() || line[0] == u'!' || line[0] == u'#') continue;
        const char16_t sep = line.find(u'\t') != u16::npos ? u'\t' : u',';
        std::vector<u16> f;
        if (sep == u',') {   // CSV: "" で囲んだ欄 (中の , と "" を含む) も読む (書き出しの CSV と同じ)
            u16 cur;
            bool q = false;
            for (size_t k = 0; k < line.size(); k++) {
                const char16_t c = line[k];
                if (q) {
                    if (c == u'"' && k + 1 < line.size() && line[k + 1] == u'"') { cur += c; k++; }
                    else if (c == u'"') q = false;
                    else cur += c;
                } else if (c == u'"' && cur.empty()) q = true;
                else if (c == u',') { f.push_back(cur); cur.clear(); }
                else cur += c;
            }
            f.push_back(cur);
        } else {
            size_t a = 0;
            while (true) {
                size_t b = line.find(sep, a);
                f.push_back(line.substr(a, b == u16::npos ? u16::npos : b - a));
                if (b == u16::npos) break;
                a = b + 1;
            }
        }
        if (f.size() < 2) { bad.push_back(std::to_string(line_no) + " 行目: 読みと語句がありません"); continue; }
        if (atok && f.size() >= 3)   // 自動で登録された語などに付く後ろの印
            while (!f[2].empty() && (f[2].back() == u'*' || f[2].back() == u'$' || f[2].back() == u' ')) f[2].pop_back();
        auto pg = pos_from_label(f.size() >= 3 ? f[2] : u16());
        if (atok && f.size() >= 3) fix_atok_verb(f[2], pg.first, pg.second, f[0], f[1]);
        Entry en;
        std::string err = make_entry(f[0], f[1], pg.first, pg.second, pack, en, trim_surface);
        if (err.empty()) {
            if (!have.insert(pair_key(en.reading, en.word)).second) continue;   // もう登録してある
            entries_.push_back(std::move(en));
            ok++;
        } else if (bad.size() < 1000) {   // 説明は多すぎても読めないので 1000 行まで
            bad.push_back(std::to_string(line_no) + " 行目 (" + to_utf8(f[0]) + "): " + err);
        }
    }
    if (ok) save();
    return {ok, bad};
}

// ---------------------------------------------------------------- 書き方の記録 (M5)

void StyleLog::refresh() {
    fs::file_time_type t{};
    bool exists = stamp_of(file_, t);
    if (loaded_ && (!exists || t == stamp_)) return;
    std::string s;
    if (!read_or_missing(file_, s)) return;
    loaded_ = true;
    stamp_ = t;
    m_.clear();
    version_++;
    if (!exists && s.empty()) return;
    json::Value v;
    if (!json::Parser(s).parse(v) || v.type != json::Value::Object) { keep_broken(file_); return; }
    const json::Value* sv = nullptr;
    for (auto& a : v.obj) if (a.first == "s" && a.second.type == json::Value::Object) sv = &a.second;
    if (sv) {   // 今の形: {"v":2,"s":{表記:[丁寧の重み, 崩れの重み, 回数]}}
        for (auto& c : sv->obj) {
            if (c.second.type != json::Value::Array || c.second.arr.size() != 3) continue;
            StyleModel::Count k;
            k.w[0] = float(c.second.arr[0].num);
            k.w[1] = float(c.second.arr[1].num);
            k.n = int(c.second.arr[2].num);
            if (k.n > 0) m_[from_utf8(c.first)] = k;
        }
        return;
    }
    for (auto& a : v.obj) {   // 古い形 (アプリ → 表記 → 回数): 合計を、文の種類が分からない (半々) として読む
        if (a.second.type != json::Value::Object) continue;
        for (auto& c : a.second.obj) {
            if (c.second.type != json::Value::Number || c.second.num <= 0) continue;
            auto& k = m_[from_utf8(c.first)];
            k.n += int(c.second.num);
            k.w[0] = k.w[1] = float(k.n) * 0.70710678f;
        }
    }
}

void StyleLog::save() {
    if (!loaded_) return;
    version_++;
    std::string o = "{\"v\":2,\"s\":{";
    bool f = true;
    char buf[64];
    for (auto& [s, k] : m_) {
        if (!f) o += ",";
        f = false;
        snprintf(buf, sizeof buf, ":[%.3f,%.3f,%d]", double(k.w[0]), double(k.w[1]), k.n);
        o += json::quote(to_utf8(s)) + buf;
    }
    o += "}}";
    if (write_file_atomic(file_, o)) stamp_of(file_, stamp_);
}

void StyleLog::record(const u16& surface, const std::array<float, 2>& w) {
    if (surface.empty()) return;
    refresh();
    if (!m_.count(surface) && m_.size() >= MAX_SURFACES) {   // あふれたら回数のいちばん少ない表記を捨てる
        auto low = std::min_element(m_.begin(), m_.end(), [](auto& a, auto& b) { return a.second.n < b.second.n; });
        m_.erase(low);
    }
    auto& k = m_[surface];
    if (k.n >= 1000000) return;
    k.w[0] += w[0];
    k.w[1] += w[1];
    k.n++;
    char a[32], b[32];
    snprintf(a, sizeof a, "%.3f", double(w[0]));
    snprintf(b, sizeof b, "%.3f", double(w[1]));
    recent_add(file_.parent_path(), {"S", to_utf8(surface), a, b});
    save();
}

void StyleLog::unrecord(const std::vector<std::pair<u16, std::array<float, 2>>>& items) {
    refresh();
    bool changed = false;
    for (auto& [s, w] : items) {
        auto it = m_.find(s);
        if (it == m_.end()) continue;
        changed = true;
        auto& k = it->second;
        if (--k.n <= 0) { m_.erase(it); continue; }
        k.w[0] = std::max(0.f, k.w[0] - w[0]);
        k.w[1] = std::max(0.f, k.w[1] - w[1]);
    }
    if (changed) save();
}

void StyleLog::clear() {
    refresh();
    m_.clear();
    save();
}

// 英字の語の綴り: 英字・数字だけ (間の空白は除く) を小文字にしたもの。英字・数字・空白以外を含めば空
// 英字の語の綴り (小文字・空白なし)。エンジンの latin_spell と同じ決まり: 英字か数字で始まり、英字・数字と記号
// / * @ : ; , \ _ | ! " # $ % & ' . - + が続く語 (Node.js・C++・user_id・Q&A・Yahoo!。12/06 ユーザー「メジャーな記号も入れよう」)
u16 latin_key(const u16& w) {
    u16 s;
    for (char16_t c : w) if (c != u' ') s += c;
    auto an = [](char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9'); };
    const u16 sym = u"/*@:;,\\_|!\"#$%&'.-+~";
    if (s.empty() || !an(s[0])) return u16();
    u16 k;
    for (char16_t c : s) {
        if (an(c)) k += c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c;
        else if (sym.find(c) != u16::npos) k += c;
        else if (c == u'・' || c == u'･') k += u'/';   // 中点は / キーで打つ (エンジンの latin_spell と同じ。12/06)
        else if (c == u'～' || c == u'〜') k += u'~';   // 全角の ～ と波ダッシュは ~ キーで打つ (同じ。12/06)
        else return u16();
    }
    return k;
}

void UserDict::build_latin() const {
    if (latin_ok_ && latin_ver_ == version_) return;
    latin_.clear();
    latin_map_.clear();
    each([&](const Entry& e) {
        u16 k = latin_key(e.word);
        if (k.size() < 2) return;
        latin_map_.emplace(k, e.word);   // 同じ綴りが 2 つあれば先の語 (前の探し方と同じ)
        latin_.push_back({std::move(k), e.word});
    });
    latin_ver_ = version_;
    latin_ok_ = true;
}

const std::vector<std::pair<u16, u16>>& UserDict::latin_words() const {
    build_latin();
    return latin_;
}

u16 UserDict::latin_find(const u16& key) const {
    build_latin();
    auto f = latin_map_.find(key);
    return f == latin_map_.end() ? u16() : f->second;
}

std::string UserDict::add(const u16& reading, const u16& word, const std::string& pos, const std::string& group, const std::string& pack,
                          bool trim_surface) {
    refresh();
    Entry en;
    std::string err = make_entry(reading, word, pos, group, pack, en, trim_surface);
    if (!err.empty()) return err;
    for (auto& e : entries_) if (e.reading == en.reading && e.word == en.word) return "もう登録してあります";
    entries_.push_back(std::move(en));
    save();
    return "";
}

std::string UserDict::update(const u16& old_reading, const u16& old_word, const u16& reading, const u16& word, const std::string& pos, const std::string& group,
                             const std::string& pack, bool trim_surface) {
    refresh();
    Entry en;
    std::string err = make_entry(reading, word, pos, group, pack, en, trim_surface);
    if (!err.empty()) return err;
    Entry* target = nullptr;
    for (auto& e : entries_) {
        if (e.reading == old_reading && e.word == old_word) target = &e;
        else if (e.reading == en.reading && e.word == en.word) return "もう登録してあります";
    }
    if (!target) return "編集する語が見つかりません。ほかで消されたか、書き換えられています";
    *target = std::move(en);
    save();
    return "";
}

std::string UserDict::make_entry(const u16& reading0, const u16& word0, const std::string& pos, const std::string& group, const std::string& pack,
                                 Entry& out, bool trim_surface) const {
    auto trim = [](u16 s) {
        while (!s.empty() && (s.back() == u' ' || s.back() == 0x3000)) s.pop_back();
        size_t i = 0;
        while (i < s.size() && (s[i] == u' ' || s[i] == 0x3000)) i++;
        return s.substr(i);
    };
    u16 r = to_hiragana(trim(reading0)), w = trim_surface ? trim(word0) : word0;
    // 英字の語 (ShuntiLettuce・shuntIME): 読みを空にすると、打ったままの綴り (小文字・空白なし) を読みにする。
    // ローマ字で英字のまま打つと出る (エンジンの英字の辺・打ち切った綴りが同じなら候補の 2 番目。2026-10-23)
    std::string p = pos;
    if (p == "latin" || (r.empty() && latin_key(w).size() >= 2)) {
        if (latin_key(w).size() < 2) return "英字の語は、英字・数字 (と語の間の空白) で 2 字以上入れてください (例: ShuntiLettuce)";
        r = latin_key(w);
        p = "latin";
    }
    if (r.empty() || w.empty()) return "読みと単語を入れてください";
    // 読みには、ひらがなのほか英数字・記号も使える (＠ほーむ・ｗｗ・１ばん)。漢字は不可 (打てない)
    for (char16_t c : r) {
        if ((c >= 0x4E00 && c <= 0x9FFF) || c == 0x3005) return "読みに漢字は使えません。ひらがなで入れてください";
        if (c < 0x20) return "読みに使えない字があります";
    }
    if (pos == "verb") {
        if (group == "ichidan") {
            if (!ends_with(r, u"る") || !ends_with(w, u"る")) return "一段の動詞は「る」で終わる形で入れてください (例: たべる / 食べる)";
        } else if (!godan_of(r.back()) || w.back() != r.back()) {
            return "動詞は終止形で、読みと単語の最後を同じかなにしてください (例: ぐぐる / ググる)";
        }
    } else if (pos == "adjective") {
        if (!ends_with(r, u"い") || !ends_with(w, u"い")) return "形容詞は「い」で終わる形で入れてください (例: えもい / エモい)";
    }
    out = Entry{r, w, p, p == "verb" ? group : "", pack};
    return "";
}

int UserDict::remove_many(const std::vector<std::pair<u16, u16>>& items) {
    refresh();
    std::unordered_set<u16> want;
    for (auto& it : items) want.insert(pair_key(it.first, it.second));
    const size_t before = entries_.size();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return want.count(pair_key(e.reading, e.word)) > 0; }),
                   entries_.end());
    const int n = int(before - entries_.size());
    if (n) save();
    return n;
}

void UserDict::remove(const u16& reading, const u16& word) {
    refresh();
    auto it = std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.reading == reading && e.word == word; });
    if (it == entries_.end()) return;
    entries_.erase(it, entries_.end());
    save();
}

void UserDict::save() {
    if (!loaded_) return;
    version_++;
    // 1 語 1 行 (手で読み書きしやすく。1 行に全部つなげていて見にくかった。ブログの報告 2026-10-18)
    std::string o = "[\n";
    o.reserve(entries_.size() * 96 + 16);
    for (size_t i = 0; i < entries_.size(); i++) {
        auto& e = entries_[i];
        if (i) o += ",\n";
        o += "  {\"r\":" + json::quote(to_utf8(e.reading)) + ",\"w\":" + json::quote(to_utf8(e.word)) +
             ",\"p\":" + json::quote(e.pos) + ",\"g\":" + json::quote(e.group) +
             (e.pack.empty() ? std::string() : ",\"k\":" + json::quote(e.pack)) + "}";
    }
    o += entries_.empty() ? "]\n" : "\n]\n";
    if (write_file_atomic(file_, o)) stamp_of(file_, stamp_);
}

std::vector<UserDict::Form> UserDict::engine_forms() const {
    std::vector<Form> out;
    each([&](const Entry& e) {
        const u16& r = e.reading;
        const u16& w = e.word;
        auto stem = [&](const u16& tr, const u16& ts, const u16& suf) {
            out.push_back({r.substr(0, r.size() - 1) + suf, w.substr(0, w.size() - 1) + suf,
                           tr.substr(0, tr.size() - 1) + suf, ts.substr(0, ts.size() - 1) + suf});
        };
        if (e.pos == "verb") {
            if (e.group == "ichidan") {
                for (auto s : ICHIDAN) stem(u"たべる", u"食べる", s);
            } else if (const Godan* g = godan_of(r.back())) {
                for (const char16_t* p = g->sufs; *p; p++) stem(g->r, g->s, u16(1, *p));
            }
        } else if (e.pos == "adjective") {
            for (auto s : ADJ) stem(u"たかい", u"高い", s);
        } else {
            // 品詞を写す代表語。組織名は地名と同じ固有名詞、副詞・感動詞はそれぞれの代表語、それ以外 (短縮よみ・顔文字) は名詞
            Tmpl t = e.pos == "person" ? Tmpl{u"やまだ", u"山田"}
                   : e.pos == "place" || e.pos == "org" ? Tmpl{u"とうきょう", u"東京"}
                   : e.pos == "adverb" ? Tmpl{u"とても", u"とても"}
                   : e.pos == "interjection" ? Tmpl{u"こんにちは", u"こんにちは"}
                   : Tmpl{u"ねこ", u"猫"};
            const bool whole = e.pos == "abbrev";   // 短縮よみは、その読みだけを打ったときだけ
            out.push_back({r, w, t.r, t.s, whole});
            // 読みに英数字・記号があれば、全角と半角の両方で引けるように
            const u16 rh = to_halfwidth_ascii(r), rf = to_fullwidth_ascii(r);
            if (rh != r) out.push_back({rh, w, t.r, t.s, whole});
            if (rf != r && rf != rh) out.push_back({rf, w, t.r, t.s, whole});
        }
    });
    return out;
}

}  // namespace shunti
