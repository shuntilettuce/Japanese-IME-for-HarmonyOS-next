#include "layout_import.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "romaji.h"
#include "text.h"

namespace shunti {
namespace {

// 配列面の 4 段 (JIS 106 キーの並び。表のキーの名前で: ¥ = yen、ろ = ro、Enter の左 = \)
const std::vector<std::vector<std::string>>& rows() {
    static const std::vector<std::vector<std::string>> R = {
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "yen"},
        {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "[", "]"},
        {"a", "s", "d", "f", "g", "h", "j", "k", "l", ";", "'", "\\"},
        {"z", "x", "c", "v", "b", "n", "m", ",", ".", "/", "ro"},
    };
    return R;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    return s.substr(a, b - a);
}

std::vector<std::string> lines_of(const std::string& t) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= t.size()) {
        size_t j = t.find('\n', i);
        if (j == std::string::npos) j = t.size();
        std::string l = t.substr(i, j - i);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(l);
        i = j + 1;
    }
    return out;
}

bool starts(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }

// 同時打鍵の相方のキーを JIS のキートップの字で書いたもの → 表のキーの名前
std::string keytop_key(std::string k) {
    k = to_utf8(to_halfwidth_ascii(from_utf8(k)));
    if (k.size() == 1 && k[0] >= 'A' && k[0] <= 'Z') k[0] = char(k[0] + 32);
    if (k == "@") return "[";
    if (k == "[") return "]";
    if (k == ":") return "'";
    if (k == "]") return "\\";
    if (k == "\\") return "ro";
    if (k == "^") return "=";
    if (k.size() == 1 && ((k[0] >= 'a' && k[0] <= 'z') || (k[0] >= '0' && k[0] <= '9') || k == ";" || k == "," || k == "." ||
                          k == "/" || k == "-"))
        return k;
    return std::string();
}

// スキャンコード (DvorakJ の相方のキー) → 表のキーの名前
std::string scan_key(int sc) {
    static const std::map<int, std::string> M = [] {
        std::map<int, std::string> m;
        const char* e = "1234567890";
        for (int i = 0; i < 10; i++) m[0x02 + i] = std::string(1, e[i]);
        m[0x0C] = "-"; m[0x0D] = "="; m[0x7D] = "yen";
        const char* d = "qwertyuiop";
        for (int i = 0; i < 10; i++) m[0x10 + i] = std::string(1, d[i]);
        m[0x1A] = "["; m[0x1B] = "]";
        const char* c = "asdfghjkl";
        for (int i = 0; i < 9; i++) m[0x1E + i] = std::string(1, c[i]);
        m[0x27] = ";"; m[0x28] = "'"; m[0x2B] = "\\";
        const char* b = "zxcvbnm";
        for (int i = 0; i < 7; i++) m[0x2C + i] = std::string(1, b[i]);
        m[0x33] = ","; m[0x34] = "."; m[0x35] = "/"; m[0x73] = "ro";
        m[0x39] = "space"; m[0x7B] = "lthumb"; m[0x79] = "rthumb";
        return m;
    }();
    auto it = M.find(sc);
    return it == M.end() ? std::string() : it->second;
}

int hex_value(const std::string& s) {
    if (s.empty() || s.size() > 3) return -1;
    int v = 0;
    for (char ch : s) {
        int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

// 面の状態: 何を押しながら打つ面か
struct Plane {
    bool on = false;            // 読む面か (英数の面などは false)
    std::string mod;            // "" ・ "S" (小指シフト)・"lthumb"・"rthumb"・"space"
    int prefix = 0;             // 前置シフトの番号 (0 = なし)
    std::vector<std::vector<std::string>> partners{{}};   // 同時打鍵の相方 (組ごと。空の組 = 相方なし)
};

struct Entry { std::string key; u16 value; bool romaji = false; };

class Builder {
public:
    std::string name, url, version, author, kind;   // kind: [配列] の 種類= (ローマ字・英字。書いていなければ字から決める)
    bool base_empty = false;                          // [配列] の 元のローマ字=使わない
    std::vector<Entry> entries;
    std::set<std::string> seen;

    // 面 p の key の位置に value を置く
    void put(const Plane& p, const std::string& key, const u16& value, bool romaji) {
        for (auto& part : p.partners) {
            std::vector<std::string> keys = part;
            if (std::find(keys.begin(), keys.end(), key) != keys.end()) continue;   // 相方と同じキー
            std::string spec;
            if (p.prefix) {
                if (!keys.empty() || !p.mod.empty()) continue;   // 前置シフトと同時打鍵・Shift の組み合わせは表に書けない
                spec = "p" + std::to_string(p.prefix) + ">" + key;
            } else if (p.mod == "S") {
                if (!keys.empty()) continue;
                spec = "S-" + key;
            } else {
                if (!p.mod.empty()) keys.push_back(p.mod);
                keys.push_back(key);
                for (auto& k : keys) spec += (spec.empty() ? "" : "+") + k;
            }
            if (!seen.insert(spec).second) continue;   // 先に書いた方
            entries.push_back({spec, value, romaji});
        }
    }

    std::string spellings;   // ローマ字の綴りの表 (Google 日本語入力のローマ字テーブルを表の行にしたもの)

    bool finish(const std::string& fallback, const std::string& format, LayoutImport& out, std::string& err) {
        if (kind == "ローマ字" || !spellings.empty()) return finish_romaji(fallback, format, out, err);
        bool kana = false, multi = false, chord = false;
        int romaji = 0;
        for (auto& e : entries) {
            if (e.romaji) { romaji++; if (e.value.size() > 1) multi = true; continue; }
            for (char16_t c : e.value)
                if ((c >= 0x3041 && c <= 0x30FA) || c == 0x309B || c == 0x309C || c == 0xE000 || c == 0xE001) kana = true;
        }
        const bool letters = kind == "英字" || (!kana && romaji > 0 && !multi);   // 英字だけを置き換える配列 (Dvorak など): 字をローマ字に流す
        std::string body;
        int n = 0;
        Romaji rom;
        for (auto& e : entries) {
            u16 v = e.value;
            if (e.romaji && !letters) {   // ローマ字で書いた字 (ｋａ) → かな
                rom.reset();
                u16 k;
                for (char16_t c : v) k += rom.process(c).committed;
                k += rom.flush();
                bool ok = !k.empty();
                for (char16_t c : k) ok = ok && !(c < 0x80);
                if (!ok) continue;
                v = k;
            }
            if (e.key.find('+') != std::string::npos) chord = true;
            body += e.key + "\t" + to_utf8(v) + "\n";
            n++;
        }
        if (n == 0) {
            err = "日本語を打つ面が見つかりませんでした";
            return false;
        }
        std::string nm = name.empty() ? fallback : name;
        if (!version.empty()) nm += " (" + version + ")";
        std::string head = "#! name " + nm + "\n";
        head += std::string("#! kind ") + (letters ? "letters" : chord ? "chord" : "kana") + "\n";
        if (!author.empty()) head += "#! author " + author + "\n";
        if (!url.empty()) head += "#! url " + url + "\n";
        head += "# " + format + " の配列定義ファイルから読み込んだ\n";
        out.tsv = head + body;
        out.rows = n;
        return true;
    }

    // ローマ字の配列: 綴りの表 + キーの読み替え (面に書いた英字・記号)
    bool finish_romaji(const std::string& fallback, const std::string& format, LayoutImport& out, std::string& err) {
        std::string keys;
        int n = 0;
        for (auto& e : entries) {
            if (e.key.find('+') != std::string::npos || e.key.find('>') != std::string::npos) continue;
            keys += e.key + "\t" + to_utf8(e.value) + "\n";
            n++;
        }
        for (char c : spellings) n += c == '\n';
        if (n == 0) {
            err = "綴りもキーの読み替えもありません";
            return false;
        }
        std::string head = "#! name " + (name.empty() ? fallback : name) + (version.empty() ? "" : " (" + version + ")") + "\n#! kind romaji\n";
        if (!author.empty()) head += "#! author " + author + "\n";
        if (!url.empty()) head += "#! url " + url + "\n";
        if (base_empty) head += "#! base empty\n";
        head += "# " + format + " の配列定義ファイルから読み込んだ\n";
        out.tsv = head + spellings + (keys.empty() ? "" : "#! keys\n" + keys);
        out.rows = n;
        return true;
    }
};

u16 cell_value(std::string raw, bool yab, bool& romaji);

// 面の 1 つの値を表の字に直す。返り値が空なら置かない。romaji = ローマ字で書いた字
u16 cell_value(std::string raw, bool yab, bool& romaji) {
    romaji = false;
    raw = trim(raw);
    if (raw.empty()) return u16();
    if (raw[0] == '\'' || raw[0] == '"') {   // そのまま出す字。打鍵 (左・入 など) と交互に並べてよい ('「」'左・'」'入入'「'入)
        u16 v;
        size_t i = 0;
        while (i < raw.size()) {
            const char q = raw[i];
            if (q == '\'' || q == '"') {
                const size_t e = raw.find(q, i + 1);
                if (e == std::string::npos) return u16();
                v += from_utf8(raw.substr(i + 1, e - i - 1));
                i = e + 1;
                continue;
            }
            size_t n = 1;   // UTF-8 の 1 字
            while (i + n < raw.size() && (uint8_t(raw[i + n]) & 0xC0) == 0x80) n++;
            bool r2 = false;
            const u16 cmd = cell_value(raw.substr(i, n), true, r2);
            if (cmd.empty() || cmd[0] != u'{') return u16();
            v += cmd;
            i += n;
        }
        return v;
    }
    const u16 w = from_utf8(raw);
    if (w.size() == 1) {
        switch (w[0]) {
            case u'無': case u'空': case u'挿': case u'日': case u'換': case u'変': return u16();
            case u'後': return u"{bs}";
            case u'逃': return u"{esc}";
            case u'入': return u"{enter}";
            case u'消': return u"{del}";
            case u'上': return u"{up}";
            case u'下': return u"{down}";
            case u'左': return u"{left}";
            case u'右': return u"{right}";
            case u'家': return u"{home}";
            case u'終': return u"{end}";
            case u'前': return u"{pgup}";
            case u'次': return u"{pgdn}";
            case u'濁': return u"゛";
            case u'半': return u"゜";
            case u'拗': return u16(1, char16_t(0xE000));
            case u'修': return u16(1, char16_t(0xE001));
            default: break;
        }
        if (yab && w[0] >= u'0' && w[0] <= u'9') return u"{p" + w + u"}";   // 前置シフトのキー
    }
    if (yab && w[0] == u'v' && w.size() >= 2) return u16();   // 仮想キーコード
    if (yab && w.size() > 1) {   // 字の後ろの 入・左 などは打鍵 (［］入左 = ［］を確定してカーソルを間に)
        size_t e = w.size();
        u16 cmds;
        while (e > 1) {
            bool r2 = false;
            const u16 c = cell_value(to_utf8(u16(1, w[e - 1])), true, r2);
            if (c.empty() || c[0] != u'{' || c[1] == u'p') break;
            cmds = c + cmds;
            e--;
        }
        if (!cmds.empty()) {
            bool r2 = false;
            const u16 head = cell_value(to_utf8(w.substr(0, e)), true, r2);
            return head.empty() || r2 ? u16() : head + cmds;
        }
    }
    // {BS} などの打鍵 (DvorakJ)
    u16 out;
    for (size_t i = 0; i < w.size();) {
        if (!yab && w[i] == u'{') {
            const size_t e = w.find(u'}', i);
            if (e == u16::npos) return u16();
            const std::string k = to_utf8(w.substr(i + 1, e - i - 1));
            static const std::map<std::string, std::string> CMD = {
                {"BS", "bs"}, {"Backspace", "bs"}, {"ENTER", "enter"}, {"Enter", "enter"}, {"ESC", "esc"}, {"Esc", "esc"},
                {"DEL", "del"}, {"Delete", "del"}, {"HOME", "home"}, {"END", "end"}, {"←", "left"}, {"→", "right"},
                {"↑", "up"}, {"↓", "down"}, {"Left", "left"}, {"Right", "right"}, {"Up", "up"}, {"Down", "down"}};
            auto it = CMD.find(k);
            if (it == CMD.end()) return u16();   // 読めない打鍵を含む値は置かない
            out += from_utf8("{" + it->second + "}");
            i = e + 1;
            continue;
        }
        out.push_back(w[i++]);
    }
    // ローマ字で書いた字: 全角・半角の小文字の英字だけ
    const u16 h = to_halfwidth_ascii(out);
    bool letters = !h.empty();
    for (char16_t c : h) letters = letters && c >= u'a' && c <= u'z';
    if (letters) { romaji = true; return h; }
    for (char16_t c : out)
        if (c < 0x80 && c != u'{' && c != u'}' && !(c >= u'a' && c <= u'z')) {
            if (yab) return u16();   // 修飾キー付きの出力など (csaw)
        }
    return out;
}

// 値をコンマで分ける (引用符の中のコンマは分けない)
std::vector<std::string> split_cells(const std::string& line, char sep) {
    std::vector<std::string> out;
    std::string cur;
    char q = 0;
    for (size_t i = 0; i < line.size(); i++) {
        const char c = line[i];
        if (q) { cur += c; if (c == q) q = 0; continue; }
        if ((c == '\'' || c == '"') && trim(cur).empty() && sep == ',') { q = c; cur += c; continue; }
        if (c == sep) { out.push_back(cur); cur.clear(); continue; }
        cur += c;
    }
    out.push_back(cur);
    return out;
}

void put_row(Builder& b, const Plane& p, size_t r, const std::vector<std::string>& cells, bool yab) {
    if (!p.on || r >= rows().size()) return;
    const auto& names = rows()[r];
    for (size_t c = 0; c < cells.size() && c < names.size(); c++) {
        bool romaji = false;
        const u16 v = cell_value(cells[c], yab, romaji);
        if (!v.empty()) b.put(p, names[c], v, romaji);
    }
}

// ---- やまぶき・紅皿 (.yab・.bnz)
bool parse_yab(const std::vector<std::string>& ls, Builder& b) {
    Plane p;
    size_t row = 0;
    bool any = false, info = false;
    for (std::string l : ls) {
        l = trim(l);
        if (l.empty() || l[0] == ';') continue;
        if (l[0] == '[' && l.back() == ']') {
            std::string s = to_utf8(to_halfwidth_ascii(from_utf8(l.substr(1, l.size() - 2))));
            p = Plane();
            row = 0;
            info = s == "配列";
            int pre = 0;
            if (!s.empty() && s[0] >= '0' && s[0] <= '9') { pre = s[0] - '0'; s = s.substr(1); }
            if (!starts(s, "ローマ字")) continue;   // 英数の面・機能キーなどは読まない
            any = true;
            s = s.substr(std::string("ローマ字").size());
            if (s.size() > 1 && s[0] >= '0' && s[0] <= '9' && s.substr(1) == "プリフィックスシフト") { pre = s[0] - '0'; s = "シフト無し"; }
            if (s == "シフト無し") p.on = true;
            else if (s == "小指シフト" && !pre) { p.on = true; p.mod = "S"; }
            else if (s == "左親指シフト" && !pre) { p.on = true; p.mod = "lthumb"; }
            else if (s == "右親指シフト" && !pre) { p.on = true; p.mod = "rthumb"; }
            else if (s == "スペースシフト" && !pre) { p.on = true; p.mod = "space"; }
            p.prefix = pre;
            continue;
        }
        if (info) {   // [配列] 名称=・URL=・バージョン=
            const size_t eq = l.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
            if (k == "名称") b.name = v;
            else if (k == "URL") b.url = v;
            else if (k == "バージョン") b.version = v;
            else if (k == "作者") b.author = v;
            else if (k == "種類") b.kind = v;
            else if (k == "元のローマ字") b.base_empty = v == "使わない";
            continue;
        }
        if (l[0] == '<' || l[0] == '{') {   // 文字キーの同時打鍵: <k> の後の面は k と一緒に押す。<j><k> は 3 つ、<d k> はどちらか
            std::vector<std::vector<std::string>> groups;
            size_t i = 0;
            bool bad = false;
            while (i < l.size() && (l[i] == '<' || l[i] == '{')) {
                const char close = l[i] == '<' ? '>' : '}';
                const size_t e = l.find(close, i + 1);
                if (e == std::string::npos) { bad = true; break; }
                const std::string in = trim(l.substr(i + 1, e - i - 1));
                i = e + 1;
                if (in == "*") continue;
                std::vector<std::string> alts;
                for (auto& t : split_cells(in, ' ')) {
                    if (trim(t).empty()) continue;
                    const std::string k = keytop_key(trim(t));
                    if (k.empty()) { bad = true; break; }
                    alts.push_back(k);
                }
                if (!alts.empty()) groups.push_back(alts);
            }
            std::vector<std::vector<std::string>> sets{{}};
            for (auto& g : groups) {
                std::vector<std::vector<std::string>> next;
                for (auto& s : sets)
                    for (auto& k : g) { auto t = s; t.push_back(k); next.push_back(t); }
                sets = next;
            }
            p.partners = bad ? std::vector<std::vector<std::string>>{} : sets;
            row = 0;
            continue;
        }
        if (l.find(',') == std::string::npos) continue;
        put_row(b, p, row++, split_cells(l, ','), true);
    }
    return any;
}

// ---- DvorakJ (/* */ のコメント、[ ] の面、値は | で区切る)
bool parse_dvorakj(std::string t, Builder& b, std::string& err) {
    for (size_t i; (i = t.find("/*")) != std::string::npos;) {
        const size_t e = t.find("*/", i + 2);
        t.erase(i, e == std::string::npos ? std::string::npos : e + 2 - i);
    }
    const std::vector<std::string> ls = lines_of(t);
    size_t li = 0;
    while (li < ls.size() && trim(ls[li]).empty()) li++;
    const std::string type = li < ls.size() ? trim(ls[li]) : "";
    if (type == "順に打鍵する配列") {
        err = "DvorakJ の「順に打鍵する配列」は読めません (同時打鍵・単打の配列だけ)";
        return false;
    }
    std::string header;
    for (li++; li < ls.size(); li++) {
        const std::string l = trim(ls[li]);
        if (l.empty()) continue;
        if (l.back() != '[') { header += l; continue; }
        std::string h = trim(header + l.substr(0, l.size() - 1));
        header.clear();
        std::vector<std::vector<std::string>> body;
        for (li++; li < ls.size() && trim(ls[li]) != "]"; li++) {
            std::string r = trim(ls[li]);
            if (r.empty()) continue;
            auto cells = split_cells(r, '|');
            if (!cells.empty() && trim(cells.back()).empty()) cells.pop_back();
            body.push_back(cells);
        }
        Plane p;
        p.on = true;
        if (h.empty()) {
        } else if (h == "-shift") p.mod = "S";
        else if (h == "-muhenkan") p.mod = "lthumb";
        else if (h == "-henkan") p.mod = "rthumb";
        else if (h == "-space") p.mod = "space";
        else if (h[0] == '-') {   // 相方のキーのスキャンコード: -25・-25-24 (3 つ)・-25,-24 (どちらか)
            p.partners.clear();
            for (auto& alt : split_cells(h, ',')) {
                std::vector<std::string> keys;
                bool ok = true;
                for (auto& code : split_cells(trim(alt), '-')) {
                    if (trim(code).empty()) continue;
                    const std::string k = scan_key(hex_value(trim(code)));
                    if (k.empty()) { ok = false; break; }
                    keys.push_back(k);
                }
                if (ok && !keys.empty()) p.partners.push_back(keys);
            }
            if (p.partners.empty()) p.on = false;
        } else {
            p.on = false;   // 前置 ([x][)・順に打つ所 ({c}[) などは読まない
        }
        for (size_t r = 0; r < body.size(); r++) put_row(b, p, r, body[r], false);
    }
    return true;
}

// ---- Google 日本語入力のローマ字テーブル
std::string romaji_lines(const std::vector<std::string>& ls) {
    std::string body;
    for (auto& l : ls) {
        if (l.empty()) continue;
        auto cols = split_cells(l, '\t');
        if (cols.size() < 2 || cols[0].empty() || cols[1].empty()) continue;
        body += cols[0] + "\t" + cols[1] + "\n";   // 残す字 (3 つ目) は使わない: 子音を重ねた「っ」は元の表の決まりで出る
    }
    return body;
}

bool parse_romaji_table(const std::vector<std::string>& ls, LayoutImport& out, const std::string& name) {
    std::string body;
    int n = 0;
    for (auto& l : ls) {
        if (l.empty()) continue;
        auto cols = split_cells(l, '\t');
        if (cols.size() < 2 || cols[0].empty() || cols[1].empty()) continue;
        body += cols[0] + "\t" + cols[1] + "\n";   // 残す字 (3 つ目) は使わない: 子音を重ねた「っ」は元の表の決まりで出る
        n++;
    }
    if (!n) return false;
    out.tsv = "#! name " + name + "\n#! kind romaji\n# Google 日本語入力のローマ字テーブルから読み込んだ\n" + body;
    out.rows = n;
    out.format = "romaji";
    return true;
}

}  // namespace

bool import_layout(const std::string& text0, const std::string& name, LayoutImport& out, std::string& err) {
    out = LayoutImport();
    std::string text = starts(text0, "\xEF\xBB\xBF") ? text0.substr(3) : text0;
    const std::vector<std::string> ls = lines_of(text);
    bool shunti = false, yab = false, dvorakj = false;
    int tabbed = 0, nonempty = 0;
    for (auto& l0 : ls) {
        const std::string l = trim(l0);
        if (l.empty()) continue;
        nonempty++;
        if (starts(l, "#! kind")) shunti = true;
        if (starts(l, "[ローマ字") || starts(l, "[英数") || l == "[配列]" || starts(l, "[1ローマ字")) yab = true;
        if (l0.find('\t') != std::string::npos) tabbed++;
    }
    for (auto& l0 : ls) {
        const std::string l = trim(l0);
        if (l.empty()) continue;
        dvorakj = l == "同時に打鍵する配列" || l == "単打" || l == "順にも同時にも打鍵する配列" || l == "順に打鍵する配列";
        break;
    }
    if (shunti) {
        out.tsv = text;
        out.format = "shunti";
        for (auto& l : ls) if (!l.empty() && l[0] != '#') out.rows++;
        return true;
    }
    Builder b;
    if (yab) {
        parse_yab(ls, b);
        out.format = "yab";
        return b.finish(name, "やまぶき・紅皿", out, err);
    }
    if (dvorakj) {
        if (!parse_dvorakj(text, b, err)) return false;
        out.format = "dvorakj";
        return b.finish(name, "DvorakJ", out, err);
    }
    if (nonempty && tabbed * 5 >= nonempty * 4 && parse_romaji_table(ls, out, name)) return true;
    err = "読める形式ではありません (やまぶき・紅皿の .yab・.bnz、DvorakJ の配列、Google 日本語入力のローマ字テーブル)";
    return false;
}

bool load_layout_files(const std::function<bool(const std::string& file, std::string& text)>& read, const std::string& name,
                       std::string& tsv) {
    for (const std::string base : {"layout_" + name, name}) {
        std::string bnz, txt, err;
        if (read(base + ".bnz", bnz)) {
            read(base + ".txt", txt);
            LayoutImport r;
            if (import_layout_pair(bnz, txt, name, r, err)) { tsv = r.tsv; return true; }
        }
        if (read(base + ".tsv", tsv)) return true;
    }
    return false;
}

bool import_layout_pair(const std::string& bnz, const std::string& romaji, const std::string& name, LayoutImport& out, std::string& err) {
    out = LayoutImport();
    Builder b;
    parse_yab(lines_of(starts(bnz, "\xEF\xBB\xBF") ? bnz.substr(3) : bnz), b);
    b.spellings = romaji_lines(lines_of(starts(romaji, "\xEF\xBB\xBF") ? romaji.substr(3) : romaji));
    out.format = "yab";
    return b.finish(name, "やまぶき・紅皿", out, err);
}

}  // namespace shunti
