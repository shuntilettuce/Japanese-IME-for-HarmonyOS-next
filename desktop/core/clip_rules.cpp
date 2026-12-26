// クリップボードの書き換え。clip_rules.h を参照
#include "clip_rules.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "json.h"

namespace shunti {
namespace cliprules {

namespace fs = std::filesystem;

const std::vector<Template>& templates() {
    static const std::vector<Template> T = {
        {"strip_common", "追跡用の部分を剥がす", "どのサイトでも追跡用の部分を剥がす",
         "URL の後ろに付く、広告や解析のための印を消します。\nutm_・fbclid・gclid など、ページの中身には関係ない部分です。", true},
        {"strip_youtube", "追跡用の部分を剥がす", "YouTube の共有の印を剥がす",
         "共有ボタンでコピーした URL に付く si・pp・feature を消します。\n誰が共有したかが相手に伝わらなくなります。", true},
        {"strip_x", "追跡用の部分を剥がす", "X の共有の印を剥がす",
         "X の共有で付く s・t を消します。\n共有した人と端末の印です。", true},
        {"strip_insta", "追跡用の部分を剥がす", "Instagram・Threads の共有の印を剥がす",
         "igsh・igshid を消します。\n共有した人のアカウントの印です。", true},
        {"strip_spotify", "追跡用の部分を剥がす", "Spotify の共有の印を剥がす",
         "共有で付く si を消します。\n共有した人の印です。", true},
        {"strip_tiktok", "追跡用の部分を剥がす", "TikTok の共有の印を剥がす",
         "共有で付く端末とアカウントの印を消します。", true},
        {"strip_amazon", "追跡用の部分を剥がす", "Amazon の URL を短くする",
         "商品の URL を /dp/商品番号 だけにします。\n検索の言葉や、どこから来たかの印が消えます。", true},
        {"share_url_only", "共有の宣伝文を落とす", "フリマ・通販の共有の文を URL だけにする",
         "アプリの共有で付く宣伝の文を落として、URL だけを残します。\n対象: Yahoo!フリマ・メルカリ・ラクマ・AliExpress・Temu・SHEIN・Amazon・楽天・ヤフオク・Yahoo!ショッピング\n文の中に URL が 1 つだけのときに働きます。", true},
        {"strip_aliexpress", "追跡用の部分を剥がす", "AliExpress の URL を短くする",
         "商品の URL を /item/商品番号.html だけにします。", true},
        {"unwrap", "追跡用の部分を剥がす", "転送用の URL から元の URL を取り出す",
         "Google の検索結果や Facebook からコピーした、転送用の URL を元の URL に戻します。", true},
        {"yt_single", "YouTube", "YouTube の再生リストを外す",
         "再生リストから開いた曲をコピーしたとき、その 1 曲だけの URL にします。\nlist・index を外すので、開いた人が再生リストの 1 曲目に飛ばされません。", true},
        {"yt_short", "YouTube", "YouTube の URL を短い形にする",
         "youtube.com/watch?v=… を youtu.be/… にします。", false},
        {"x_vx", "埋め込みを直す", "X を vxtwitter.com に替える",
         "x.com・twitter.com を vxtwitter.com にします。\nDiscord などに貼ったとき、画像や動画が埋め込まれるようになります。", false},
        {"x_fx", "埋め込みを直す", "X を fxtwitter.com に替える",
         "x.com・twitter.com を fxtwitter.com にします。\nvxtwitter.com と同じ目的の別のサイトです。", false},
        {"bsky_fx", "埋め込みを直す", "Bluesky を fxbsky.app に替える",
         "bsky.app を fxbsky.app にします。\n貼ったときの埋め込みが直ります。", false},
        {"insta_dd", "埋め込みを直す", "Instagram を ddinstagram.com に替える",
         "instagram.com を ddinstagram.com にします。\n置き換え先のサイトが止まっていることがあります。", false},
        {"tiktok_tnk", "埋め込みを直す", "TikTok を tnktok.com に替える",
         "tiktok.com を tnktok.com にします。\n置き換え先のサイトが止まっていることがあります。", false},
        {"reddit_ez", "埋め込みを直す", "Reddit を redditez.com に替える",
         "reddit.com を redditez.com にします。\n置き換え先のサイトが止まっていることがあります。", false},
        {"mobile_pc", "そのほか", "スマホ版の URL を PC 版にする",
         "m.youtube.com・ja.m.wikipedia.org のような URL から m. を外します。", false},
        {"decode", "そのほか", "崩れた日本語の URL を読める形にする",
         "%E3%81%82 のようになった日本語を元の文字に戻します。", false},
        {"pdf_join", "そのほか", "PDF の文の途中の改行をつなぐ",
         "PDF からコピーした文の、行の途中で切れた改行をつなぎます。\n段落の区切りは残します。", false},
        {"trim", "そのほか", "前後の空白と改行を落とす",
         "コピーした文の頭と終わりの空白・改行を消します。", false},
    };
    return T;
}

const char* kind_label(Kind k) {
    switch (k) {
        case Kind::Replace: return "置き換え";
        case Kind::CutAfter: return "以降を消す";
        case Kind::RemoveParam: return "URL の項目を消す";
        case Kind::Host: return "サイトを置き換え";
        case Kind::UrlOnly: return "URL だけ残す";
    }
    return "";
}

bool Rules::is_removed(const std::string& id) const {
    return std::find(removed.begin(), removed.end(), id) != removed.end();
}

void Rules::remove_template(const std::string& id) {
    if (!is_removed(id)) removed.push_back(id);
}

void Rules::restore_templates() { removed.clear(); }

std::string UserRule::name() const {
    if (!title.empty()) return title;
    if (kind == Kind::UrlOnly) return site + " の URL だけ残す";
    return std::string(kind_label(kind)) + ": " + find;
}

bool Rules::is_on(const std::string& id) const {
    if (is_removed(id)) return false;
    for (auto& p : on) if (p.first == id) return p.second;
    for (auto& t : templates()) if (id == t.id) return t.def;
    return false;
}

void Rules::set_on(const std::string& id, bool v) {
    for (auto& p : on) if (p.first == id) { p.second = v; return; }
    on.emplace_back(id, v);
}

bool Rules::load(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    json::Value v;
    if (!json::Parser(ss.str()).parse(v) || v.type != json::Value::Object) return false;
    if (auto* x = v.get("enabled"); x && x->type == json::Value::Bool) enabled = x->b;
    if (auto* x = v.get("notify"); x && x->type == json::Value::Bool) notify = x->b;
    on.clear();
    if (auto* x = v.get("templates"); x && x->type == json::Value::Object)
        for (auto& kv : x->obj) if (kv.second.type == json::Value::Bool) on.emplace_back(kv.first, kv.second.b);
    removed.clear();
    if (auto* x = v.get("removed"); x && x->type == json::Value::Array)
        for (auto& r : x->arr) if (r.type == json::Value::String) removed.push_back(r.str);
    rules.clear();
    if (auto* x = v.get("rules"); x && x->type == json::Value::Array)
        for (auto& r : x->arr) {
            if (r.type != json::Value::Object) continue;
            UserRule u;
            if (auto* b = r.get("on"); b && b->type == json::Value::Bool) u.on = b->b;
            if (auto* k = r.get("kind"); k && k->type == json::Value::Number) u.kind = Kind(std::clamp(int(k->num), 0, 4));
            u.site = r.get_str("site");
            u.find = r.get_str("find");
            u.repl = r.get_str("repl");
            u.title = r.get_str("title");
            u.desc = r.get_str("desc");
            if (!u.find.empty() || (u.kind == Kind::UrlOnly && !u.site.empty())) rules.push_back(u);
        }
    return true;
}

static std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o + "\"";
}

bool Rules::save(const fs::path& p) const {
    std::string o = "{\n  \"enabled\": " + std::string(enabled ? "true" : "false") + ",\n  \"notify\": " + (notify ? "true" : "false") + ",\n  \"templates\": {";
    bool first = true;
    for (auto& t : templates()) {
        o += first ? "\n    " : ",\n    ";
        first = false;
        o += jstr(t.id) + ": " + (is_on(t.id) ? "true" : "false");
    }
    o += "\n  },\n  \"removed\": [";
    for (size_t i = 0; i < removed.size(); i++) o += (i ? ", " : "") + jstr(removed[i]);
    o += "],\n  \"rules\": [";
    for (size_t i = 0; i < rules.size(); i++) {
        const UserRule& r = rules[i];
        o += i ? ",\n    " : "\n    ";
        o += "{\"on\": " + std::string(r.on ? "true" : "false") + ", \"kind\": " + std::to_string(int(r.kind)) + ", \"site\": " + jstr(r.site) +
             ", \"find\": " + jstr(r.find) + ", \"repl\": " + jstr(r.repl) + ", \"title\": " + jstr(r.title) + ", \"desc\": " + jstr(r.desc) + "}";
    }
    o += "\n  ]\n}\n";
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = fs::path(p).concat(".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << o;
        if (!f) return false;
    }
    fs::rename(tmp, p, ec);
    return !ec;
}

// ---------------------------------------------------------------- URL
namespace {

std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

bool host_is(const std::string& host, const std::string& d) {
    return host == d || (host.size() > d.size() && host.compare(host.size() - d.size(), d.size(), d) == 0 && host[host.size() - d.size() - 1] == '.');
}

int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool valid_utf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 9;
        if (n == 9 || i + n >= s.size() + (n ? 0 : 1)) return false;
        for (size_t k = 1; k <= n; k++) if ((static_cast<unsigned char>(s[i + k]) >> 6) != 2) return false;
        i += n + 1;
    }
    return true;
}

// %XX をすべて戻す (転送用の URL の中身を取り出すとき)。+ は空白
std::string unescape_all(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) { o += char(hexv(s[i + 1]) * 16 + hexv(s[i + 2])); i += 2; }
        else if (s[i] == '+') o += ' ';
        else o += s[i];
    }
    return o;
}

// 0x80 以上になる %XX の並びだけ戻す (日本語を読める形に。%20 や %2F などの記号はそのまま)。UTF-8 として崩れるなら戻さない
std::string unescape_nonascii(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '%' && i + 2 < s.size() && hexv(s[i + 1]) >= 8 && hexv(s[i + 2]) >= 0) {
            std::string run, raw;
            size_t j = i;
            while (j + 2 < s.size() && s[j] == '%' && hexv(s[j + 1]) >= 8 && hexv(s[j + 2]) >= 0) {
                run += char(hexv(s[j + 1]) * 16 + hexv(s[j + 2]));
                raw.append(s, j, 3);
                j += 3;
            }
            o += valid_utf8(run) ? run : raw;
            i = j;
        } else o += s[i++];
    }
    return o;
}

struct Url {
    std::string scheme, host, port, path, frag;   // host は小文字
    std::vector<std::pair<std::string, std::string>> q;   // 項目 (書いたままの形)
    std::vector<bool> q_has_eq;

    bool parse(const std::string& s) {
        const size_t c = s.find("://");
        if (c == std::string::npos) return false;
        scheme = lower(s.substr(0, c));
        if (scheme != "http" && scheme != "https") return false;
        size_t i = c + 3;
        size_t e = s.find_first_of("/?#", i);
        std::string auth = s.substr(i, e == std::string::npos ? std::string::npos : e - i);
        if (auth.empty() || auth.find('@') != std::string::npos) return false;
        const size_t colon = auth.rfind(':');
        if (colon != std::string::npos && auth.find(']') == std::string::npos) { port = auth.substr(colon + 1); auth.resize(colon); }
        host = lower(auth);
        if (e == std::string::npos) return true;
        std::string rest = s.substr(e);
        const size_t h = rest.find('#');
        if (h != std::string::npos) { frag = rest.substr(h + 1); rest.resize(h); }
        const size_t qm = rest.find('?');
        path = rest.substr(0, qm);
        if (qm != std::string::npos) {
            std::string qs = rest.substr(qm + 1);
            size_t a = 0;
            while (a <= qs.size()) {
                size_t b = qs.find('&', a);
                if (b == std::string::npos) b = qs.size();
                std::string kv = qs.substr(a, b - a);
                if (!kv.empty()) {
                    const size_t eq = kv.find('=');
                    q.emplace_back(kv.substr(0, eq), eq == std::string::npos ? "" : kv.substr(eq + 1));
                    q_has_eq.push_back(eq != std::string::npos);
                }
                a = b + 1;
            }
        }
        return true;
    }
    std::string str() const {
        std::string o = scheme + "://" + host + (port.empty() ? "" : ":" + port) + path;
        bool first = true;
        for (size_t i = 0; i < q.size(); i++) {
            o += first ? "?" : "&";
            first = false;
            o += q[i].first;
            if (q_has_eq[i]) o += "=" + q[i].second;
        }
        if (!frag.empty()) o += "#" + frag;
        return o;
    }
    const std::string* get(const std::string& k) const {
        for (auto& p : q) if (p.first == k) return &p.second;
        return nullptr;
    }
    // 名前が一致する項目を消す。pat は , 区切りで、末尾の * は前方一致
    bool remove(const std::string& pats) {
        std::vector<std::string> ps;
        size_t a = 0;
        while (a <= pats.size()) {
            size_t b = pats.find(',', a);
            if (b == std::string::npos) b = pats.size();
            std::string p = pats.substr(a, b - a);
            while (!p.empty() && p.front() == ' ') p.erase(0, 1);
            while (!p.empty() && p.back() == ' ') p.pop_back();
            if (!p.empty()) ps.push_back(p);
            a = b + 1;
        }
        bool hit = false;
        for (size_t i = 0; i < q.size();) {
            bool m = false;
            for (auto& p : ps)
                if (p.back() == '*' ? q[i].first.compare(0, p.size() - 1, p, 0, p.size() - 1) == 0 : q[i].first == p) { m = true; break; }
            if (m) { q.erase(q.begin() + long(i)); q_has_eq.erase(q_has_eq.begin() + long(i)); hit = true; }
            else i++;
        }
        return hit;
    }
};

bool is_youtube(const std::string& h) { return host_is(h, "youtube.com") || h == "youtu.be" || host_is(h, "youtube-nocookie.com"); }
bool is_x(const std::string& h) { return h == "x.com" || h == "twitter.com" || h == "www.x.com" || h == "www.twitter.com" || h == "mobile.x.com" || h == "mobile.twitter.com"; }
bool is_amazon(const std::string& h) {
    const size_t p = h.find("amazon.");
    return p != std::string::npos && (p == 0 || h[p - 1] == '.');
}

// 商品番号 (ASIN): /dp/XXXXXXXXXX・/gp/product/XXXXXXXXXX・/gp/aw/d/XXXXXXXXXX
std::string asin_of(const std::string& path) {
    for (const char* key : {"/dp/", "/gp/product/", "/gp/aw/d/"}) {
        const size_t p = path.find(key);
        if (p == std::string::npos) continue;
        const std::string id = path.substr(p + std::char_traits<char>::length(key), 10);
        if (id.size() == 10 && std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); })) return id;
    }
    return "";
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    auto sp = [&](size_t i) { return s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n' || s.compare(i, 3, "\xE3\x80\x80") == 0; };
    while (a < b) { if (s.compare(a, 3, "\xE3\x80\x80") == 0) a += 3; else if (sp(a)) a++; else break; }
    while (b > a) { if (b >= a + 3 && s.compare(b - 3, 3, "\xE3\x80\x80") == 0) b -= 3; else if (sp(b - 1)) b--; else break; }
    return s.substr(a, b - a);
}

bool single_url(const std::string& t) {
    if (t.compare(0, 7, "http://") != 0 && t.compare(0, 8, "https://") != 0) return false;
    return t.find_first_of(" \t\r\n") == std::string::npos;
}

// PDF の改行をつなぐ: 空行 (段落) は残す。行末が文の終わり (。．！？」』) でなければ次の行とつなぐ。英字どうしは空白を挟む
std::string join_lines(const std::string& s) {
    std::string t;
    for (char c : s) if (c != '\r') t += c;
    std::vector<std::string> lines;
    size_t a = 0;
    while (true) {
        size_t b = t.find('\n', a);
        lines.push_back(t.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    if (lines.size() < 2) return s;
    auto ends_sentence = [](const std::string& l) {
        for (const char* e : {"。", "．", "！", "？", "」", "』", "：", ":", ".", "!", "?"})
            if (l.size() >= strlen(e) && l.compare(l.size() - strlen(e), strlen(e), e) == 0) return true;
        return false;
    };
    std::string o;
    for (size_t i = 0; i < lines.size(); i++) {
        o += lines[i];
        if (i + 1 == lines.size()) break;
        const std::string cur = trim(lines[i]), next = trim(lines[i + 1]);
        if (cur.empty() || next.empty() || ends_sentence(cur)) { o += "\n"; continue; }
        const unsigned char l = static_cast<unsigned char>(cur.back()), r = static_cast<unsigned char>(next.front());
        if (l < 0x80 && r < 0x80 && l != '-') o += " ";
        else if (l == '-' && r < 0x80) o.pop_back();   // 英語の行末のハイフン (単語の分割)
    }
    return o;
}

// 文の中の URL (http:// か https:// から、空白・改行・全角の記号の手前まで)
std::vector<std::string> urls_in(const std::string& s) {
    std::vector<std::string> o;
    for (size_t p = 0; (p = s.find("http", p)) != std::string::npos;) {
        if (s.compare(p, 7, "http://") != 0 && s.compare(p, 8, "https://") != 0) { p += 4; continue; }
        size_t e = p;
        while (e < s.size()) {
            const unsigned char c = static_cast<unsigned char>(s[e]);
            if (c <= ' ' || c >= 0x80 || c == '"' || c == '<' || c == '>' || c == '`') break;
            e++;
        }
        while (e > p && (s[e - 1] == '.' || s[e - 1] == ',' || s[e - 1] == ')' || s[e - 1] == '!')) e--;   // 文の終わりの記号
        o.push_back(s.substr(p, e - p));
        p = e;
    }
    return o;
}

bool share_site(const std::string& h) {
    for (const char* d : {"paypayfleamarket.yahoo.co.jp", "jp.mercari.com", "mercari.com", "merc.li", "fril.jp", "item.fril.jp", "aliexpress.com", "aliexpress.us",
                          "a.aliexpress.com", "temu.com", "share.temu.com", "shein.com", "onelink.shein.com", "amazon.co.jp", "amzn.asia", "amzn.to", "a.co",
                          "rakuten.co.jp", "a.r10.to", "auctions.yahoo.co.jp", "page.auctions.yahoo.co.jp", "shopping.yahoo.co.jp", "store.shopping.yahoo.co.jp"})
        if (host_is(h, d)) return true;
    return false;
}

}  // namespace

std::string Rules::apply(const std::string& text, std::vector<std::string>* applied) const {
    auto mark = [&](const char* id) {
        if (!applied) return;
        for (auto& t : templates()) if (std::string(id) == t.id) { applied->push_back(t.title); return; }
    };
    std::string t = trim(text);
    std::string out = text;
    if (is_on("trim") && t != text) { out = t; mark("trim"); }
    if (t.empty()) return out;
    // 共有の宣伝文を落とす: URL が 1 つだけで、そのサイトが決まりに当たれば URL だけにする
    if (!single_url(t)) {
        const std::vector<std::string> us = urls_in(t);
        if (us.size() == 1) {
            Url u;
            if (u.parse(us[0])) {
                bool hit = is_on("share_url_only") && share_site(u.host);
                const char* by = hit ? "share_url_only" : nullptr;
                std::string user;
                for (auto& r : rules)
                    if (!hit && r.on && r.kind == Kind::UrlOnly && !r.site.empty() && host_is(u.host, lower(r.site))) { hit = true; user = r.name(); }
                if (hit) {
                    t = us[0];
                    out = t;
                    if (by) mark(by);
                    else if (applied) applied->push_back(user);
                }
            }
        }
    }

    if (single_url(t)) {
        Url u;
        if (!u.parse(t)) return out;
        const std::string before = u.str();
        // 1. 転送用の URL の中身
        if (is_on("unwrap")) {
            const std::string* inner = nullptr;
            if (host_is(u.host, "google.com") || u.host.compare(0, 7, "google.") == 0 || u.host.find(".google.") != std::string::npos) {
                if (u.path == "/url") { inner = u.get("q"); if (!inner || inner->compare(0, 4, "http") != 0) inner = u.get("url"); }
            } else if ((u.host == "l.facebook.com" || u.host == "lm.facebook.com" || u.host == "l.instagram.com") && u.path == "/l.php") inner = u.get("u");
            if (inner) {
                Url v;
                const std::string s = unescape_all(*inner);
                if (single_url(s) && v.parse(s)) { u = v; mark("unwrap"); }
            }
        }
        // 2. スマホ版 → PC 版
        if (is_on("mobile_pc")) {
            std::string h = u.host;
            if (h == "m.youtube.com") h = "www.youtube.com";
            else if (h == "mobile.x.com") h = "x.com";
            else if (h == "mobile.twitter.com") h = "twitter.com";
            else if (h == "m.facebook.com") h = "www.facebook.com";
            else if (h.size() > 16 && h.compare(h.size() - 16, 16, ".m.wikipedia.org") == 0) h = h.substr(0, h.size() - 16) + ".wikipedia.org";
            if (h != u.host) { u.host = h; mark("mobile_pc"); }
        }
        // 3. 追跡用の項目
        if (is_on("strip_common") && u.remove("utm_*,fbclid,gclid,dclid,gbraid,wbraid,msclkid,yclid,mc_eid,mc_cid,_hsenc,_hsmi,mkt_tok,_ga,_gl")) mark("strip_common");
        if (is_on("strip_youtube") && is_youtube(u.host) && u.remove("si,pp,feature,embeds_referring_euri,embeds_referring_origin,source_ve_path")) mark("strip_youtube");
        if (is_on("strip_x") && is_x(u.host) && u.remove("s,t,ref_src,ref_url")) mark("strip_x");
        if (is_on("strip_insta") && (host_is(u.host, "instagram.com") || host_is(u.host, "threads.net") || host_is(u.host, "threads.com")) && u.remove("igsh,igshid")) mark("strip_insta");
        if (is_on("strip_spotify") && host_is(u.host, "spotify.com") && u.remove("si,nd,context")) mark("strip_spotify");
        if (is_on("strip_tiktok") && host_is(u.host, "tiktok.com") &&
            u.remove("_r,_t,is_from_webapp,sender_device,sender_web_id,share_app_id,share_link_id,social_share_type,tt_from,u_code,timestamp,user_id,is_copy_url,web_id,_d,checksum,sec_user_id,share_item_id,utm_*"))
            mark("strip_tiktok");
        if (is_on("strip_amazon") && is_amazon(u.host)) {
            const std::string id = asin_of(u.path);
            if (!id.empty()) {
                if (u.path != "/dp/" + id || !u.q.empty()) { u.path = "/dp/" + id; u.q.clear(); u.q_has_eq.clear(); mark("strip_amazon"); }
            } else if (u.remove("ref,ref_,tag,pd_rd_*,pf_rd_*,linkCode,linkId,content-id,crid,sprefix,qid,sr,dib,dib_tag,_encoding")) mark("strip_amazon");
            const size_t r = u.path.find("/ref=");   // パスの後ろの /ref=… (検索の結果などの URL)
            if (r != std::string::npos) { u.path.resize(r); mark("strip_amazon"); }
        }
        if (is_on("strip_aliexpress") && (host_is(u.host, "aliexpress.com") || host_is(u.host, "aliexpress.us"))) {
            const size_t p = u.path.find("/item/");
            if (p != std::string::npos && !u.q.empty()) { u.path = u.path.substr(p); u.q.clear(); u.q_has_eq.clear(); mark("strip_aliexpress"); }
            else if (u.remove("spm,scm,aff_*,sk,terminal_id,afSmartRedirect,gatewayAdapt,algo_*,pdp_*,utparam,_randl_*,bizType,srcSns,businessType,platform,social_params,tt,mb,fromSns,shareId,sourceType,shareFrom")) mark("strip_aliexpress");
        }
        // 4. 再生リストを外す
        if (is_on("yt_single") && is_youtube(u.host) && u.get("v") && u.remove("list,index,start_radio,rv,pp")) mark("yt_single");
        std::string s = u.str();
        // 5. 自分の決まり
        for (auto& r : rules) {
            if (!r.on || r.find.empty()) continue;
            Url w;
            if (!w.parse(s)) break;
            if (!r.site.empty() && !host_is(w.host, lower(r.site))) continue;
            const std::string old = s;
            if (r.kind == Kind::Replace) {
                for (size_t p = s.find(r.find); p != std::string::npos; p = s.find(r.find, p + r.repl.size())) s.replace(p, r.find.size(), r.repl);
            } else if (r.kind == Kind::CutAfter) {
                const size_t p = s.find(r.find);
                if (p != std::string::npos) s.resize(p);
            } else if (r.kind == Kind::RemoveParam) {
                if (w.remove(r.find)) s = w.str();
            } else if (r.kind == Kind::Host) {
                if (host_is(w.host, lower(r.find)) && !r.repl.empty()) {
                    w.host = w.host.size() > r.find.size() ? w.host.substr(0, w.host.size() - r.find.size()) + lower(r.repl) : lower(r.repl);
                    s = w.str();
                }
            }
            if (s != old && applied) applied->push_back(r.name());
        }
        // 6. 埋め込みの直るサイト
        {
            Url w;
            if (w.parse(s)) {
                std::string h = w.host;
                const char* id = nullptr;
                if (is_x(h) && is_on("x_vx")) { h = "vxtwitter.com"; id = "x_vx"; }
                else if (is_x(h) && is_on("x_fx")) { h = "fxtwitter.com"; id = "x_fx"; }
                else if ((h == "bsky.app" || h == "www.bsky.app") && is_on("bsky_fx")) { h = "fxbsky.app"; id = "bsky_fx"; }
                else if ((h == "instagram.com" || h == "www.instagram.com") && is_on("insta_dd")) { h = "www.ddinstagram.com"; id = "insta_dd"; }
                else if (host_is(h, "tiktok.com") && h.find("tnktok") == std::string::npos && is_on("tiktok_tnk")) { h = h == "vm.tiktok.com" || h == "vt.tiktok.com" ? h.substr(0, 3) + "tnktok.com" : "www.tnktok.com"; id = "tiktok_tnk"; }
                else if ((h == "reddit.com" || h == "www.reddit.com" || h == "old.reddit.com") && is_on("reddit_ez")) { h = "www.redditez.com"; id = "reddit_ez"; }
                if (id) { w.host = h; s = w.str(); mark(id); }
            }
        }
        // 7. youtu.be の短い形
        if (is_on("yt_short")) {
            Url w;
            if (w.parse(s) && (w.host == "www.youtube.com" || w.host == "youtube.com" || w.host == "m.youtube.com") && w.path == "/watch") {
                if (const std::string* v = w.get("v"); v && !v->empty()) {
                    const std::string id = *v;
                    w.remove("v");
                    w.host = "youtu.be";
                    w.path = "/" + id;
                    s = w.str();
                    mark("yt_short");
                }
            }
        }
        // 8. 日本語を読める形に
        if (is_on("decode")) {
            const std::string d = unescape_nonascii(s);
            if (d != s) { s = d; mark("decode"); }
        }
        if (s != before || s != t) return s == t ? out : s;
        return out;
    }

    // URL でない文
    std::string s = out;
    for (auto& r : rules) {
        if (!r.on || r.find.empty() || !r.site.empty()) continue;
        const std::string old = s;
        if (r.kind == Kind::Replace) {
            for (size_t p = s.find(r.find); p != std::string::npos; p = s.find(r.find, p + r.repl.size())) s.replace(p, r.find.size(), r.repl);
        } else if (r.kind == Kind::CutAfter) {
            const size_t p = s.find(r.find);
            if (p != std::string::npos) s.resize(p);
        }
        if (s != old && applied) applied->push_back(r.name());
    }
    if (is_on("pdf_join")) {
        const std::string j = join_lines(s);
        if (j != s) { s = j; mark("pdf_join"); }
    }
    return s;
}

}  // namespace cliprules
}  // namespace shunti
