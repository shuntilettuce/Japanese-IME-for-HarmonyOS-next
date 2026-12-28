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
    using K = Kind;
    static const std::vector<Template> T = {
        {"trim", "そのほか", "前後の空白と改行を落とす",
         "コピーした文の頭と終わりの空白・改行を消します。", K::Special, "", "", "", false},
        {"share_url_only", "共有の宣伝文を落とす", "フリマ・通販の共有の文を URL だけにする",
         "アプリの共有で付く宣伝の文を落として、URL だけを残します。\n文の中に URL が 1 つだけのときに働きます。", K::UrlOnly,
         "paypayfleamarket.yahoo.co.jp,mercari.com,merc.li,fril.jp,aliexpress.com,aliexpress.us,temu.com,shein.com,amazon.co.jp,amzn.asia,amzn.to,a.co,"
         "rakuten.co.jp,a.r10.to,auctions.yahoo.co.jp,shopping.yahoo.co.jp", "", "", true},
        {"unwrap", "追跡用の部分を剥がす", "転送用の URL から元の URL を取り出す",
         "Google の検索結果や Facebook からコピーした、転送用の URL を元の URL に戻します。", K::Special,
         "google.com,l.facebook.com,l.instagram.com", "", "", true},
        {"mobile_pc", "そのほか", "スマホ版の URL を PC 版にする",
         "m.youtube.com・ja.m.wikipedia.org のような URL から m. を外します。", K::Special,
         "m.youtube.com,mobile.x.com,mobile.twitter.com,m.facebook.com,m.wikipedia.org", "", "", false},
        {"strip_common", "追跡用の部分を剥がす", "どのサイトでも追跡用の部分を剥がす",
         "URL の後ろに付く、広告や解析のための印を消します。\nページの中身には関係ない部分です。", K::RemoveParam, "",
         "utm_*,fbclid,gclid,dclid,gbraid,wbraid,msclkid,yclid,mc_eid,mc_cid,_hsenc,_hsmi,mkt_tok,_ga,_gl", "", true},
        {"strip_youtube", "追跡用の部分を剥がす", "YouTube の共有の印を剥がす",
         "共有ボタンでコピーした URL に付く印を消します。\n誰が共有したかが相手に伝わらなくなります。", K::RemoveParam,
         "youtube.com,youtu.be,youtube-nocookie.com", "si,pp,feature,embeds_referring_euri,embeds_referring_origin,source_ve_path", "", true},
        {"strip_x", "追跡用の部分を剥がす", "X の共有の印を剥がす",
         "X の URL の後ろに付く印を消します。\n共有した人と端末の印です。検索の言葉 (q) などは残します。", K::RemoveParam,
         "x.com,twitter.com,vxtwitter.com,fxtwitter.com,fixupx.com,fixvx.com", "*,!q,!f,!src,!lang,!vertical", "", true},   // 12/29 ?Yg=… のような名前の変わる印が残った
        {"strip_insta", "追跡用の部分を剥がす", "Instagram・Threads の共有の印を剥がす",
         "共有で付く印を消します。\n共有した人のアカウントの印です。", K::RemoveParam, "instagram.com,threads.net,threads.com", "igsh,igshid", "", true},
        {"strip_spotify", "追跡用の部分を剥がす", "Spotify の共有の印を剥がす",
         "共有で付く印を消します。\n共有した人の印です。", K::RemoveParam, "spotify.com", "si,nd,context", "", true},
        {"strip_tiktok", "追跡用の部分を剥がす", "TikTok の共有の印を剥がす",
         "共有で付く端末とアカウントの印を消します。", K::RemoveParam, "tiktok.com",
         "_r,_t,is_from_webapp,sender_device,sender_web_id,share_app_id,share_link_id,social_share_type,tt_from,u_code,timestamp,user_id,is_copy_url,web_id,_d,checksum,sec_user_id,share_item_id,utm_*", "", true},
        {"strip_amazon", "追跡用の部分を剥がす", "Amazon の URL を短くする",
         "商品の URL を /dp/商品番号 だけにします。\n検索の言葉や、どこから来たかの印が消えます。", K::Special, "amazon.co.jp,amazon.com", "", "", true},
        {"strip_aliexpress", "追跡用の部分を剥がす", "AliExpress の URL を短くする",
         "商品の URL を /item/商品番号.html だけにします。", K::Special, "aliexpress.com,aliexpress.us", "", "", true},
        {"yt_single", "YouTube", "YouTube の再生リストを外す",
         "再生リストから開いた曲をコピーしたとき、その 1 曲だけの URL にします。\n開いた人が再生リストの 1 曲目に飛ばされません。\n再生リストそのものの URL は変えません。", K::Special,
         "youtube.com,youtu.be", "", "", true},
        {"x_vx", "埋め込みを直す", "X を vxtwitter.com に替える",
         "Discord などに貼ったとき、画像や動画が埋め込まれるようになります。", K::Host, "", "x.com,twitter.com", "vxtwitter.com", false},
        {"x_fx", "埋め込みを直す", "X を fxtwitter.com に替える",
         "vxtwitter.com と同じ目的の別のサイトです。", K::Host, "", "x.com,twitter.com", "fxtwitter.com", false},
        {"bsky_fx", "埋め込みを直す", "Bluesky を fxbsky.app に替える",
         "貼ったときの埋め込みが直ります。", K::Host, "", "bsky.app", "fxbsky.app", false},
        {"insta_dd", "埋め込みを直す", "Instagram を ddinstagram.com に替える",
         "貼ったときの埋め込みが直ります。\n置き換え先のサイトが止まっていることがあります。", K::Host, "", "instagram.com", "ddinstagram.com", false},
        {"tiktok_tnk", "埋め込みを直す", "TikTok を tnktok.com に替える",
         "貼ったときの埋め込みが直ります。\n置き換え先のサイトが止まっていることがあります。", K::Host, "", "tiktok.com", "tnktok.com", false},
        {"reddit_ez", "埋め込みを直す", "Reddit を redditez.com に替える",
         "貼ったときの埋め込みが直ります。\n置き換え先のサイトが止まっていることがあります。", K::Host, "", "reddit.com", "redditez.com", false},
        {"yt_short", "YouTube", "YouTube の URL を短い形にする",
         "youtube.com/watch?v=… を youtu.be/… にします。", K::Special, "youtube.com", "", "", false},
        {"decode", "そのほか", "崩れた日本語の URL を読める形にする",
         "%E3%81%82 のようになった日本語を元の文字に戻します。", K::Special, "", "", "", false},
        {"pdf_join", "そのほか", "PDF の文の途中の改行をつなぐ",
         "PDF からコピーした文の、行の途中で切れた改行をつなぎます。\n段落の区切りは残します。\nURL には働きません。", K::Special, "", "", "", false},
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
        case Kind::Special: return "専用の処理";
    }
    return "";
}

Rule from_template(const Template& t) {
    Rule r;
    r.id = t.id;
    r.on = t.def;
    r.kind = t.kind;
    r.site = t.site;
    r.find = t.find;
    r.repl = t.repl;
    r.title = t.title;
    r.desc = t.desc;
    return r;
}

std::string Rule::name() const {
    if (!title.empty()) return title;
    if (kind == Kind::UrlOnly) return site + " の URL だけ残す";
    return std::string(kind_label(kind)) + ": " + find;
}

Rules::Rules() {
    for (auto& t : templates()) rules.push_back(from_template(t));
}

bool Rules::has(const std::string& id) const {
    for (auto& r : rules) if (r.id == id) return true;
    return false;
}

bool Rules::missing_templates() const {
    for (auto& t : templates()) if (!has(t.id)) return true;
    return false;
}

static int template_index(const std::string& id) {
    const auto& T = templates();
    for (size_t i = 0; i < T.size(); i++) if (id == T[i].id) return int(i);
    return -1;
}

void Rules::restore_templates() {
    const auto& T = templates();
    for (size_t i = 0; i < T.size(); i++) {
        if (has(T[i].id)) continue;
        // 初めの並びで前にある用意した規則のすぐ後ろへ (無ければ先頭)
        size_t at = 0;
        for (size_t j = 0; j < rules.size(); j++) {
            const int k = template_index(rules[j].id);
            if (k >= 0 && k < int(i)) at = j + 1;
        }
        rules.insert(rules.begin() + std::ptrdiff_t(at), from_template(T[i]));
    }
}

static Rule read_rule(const json::Value& r) {
    Rule u;
    if (auto* b = r.get("on"); b && b->type == json::Value::Bool) u.on = b->b;
    if (auto* k = r.get("kind"); k && k->type == json::Value::Number) u.kind = Kind(std::clamp(int(k->num), 0, 5));
    u.id = r.get_str("id");
    u.site = r.get_str("site");
    u.find = r.get_str("find");
    u.repl = r.get_str("repl");
    u.title = r.get_str("title");
    u.desc = r.get_str("desc");
    return u;
}

static bool usable(const Rule& u) {
    if (u.kind == Kind::Special) return template_index(u.id) >= 0;
    if (u.kind == Kind::UrlOnly) return !u.site.empty();
    return !u.find.empty();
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
    const json::Value* ver = v.get("version");
    if (ver && ver->type == json::Value::Number && ver->num >= 2) {
        rules.clear();
        if (auto* x = v.get("rules"); x && x->type == json::Value::Array)
            for (auto& r : x->arr) {
                if (r.type != json::Value::Object) continue;
                Rule u = read_rule(r);
                if (u.id == "strip_x" && u.find == "s,t,ref_src,ref_url") {   // 12/29 前の初めの値のままなら、今の初めの値に (名前の変わる印も消す)
                    const int ti = template_index(u.id);
                    if (ti >= 0) { u.site = templates()[size_t(ti)].site; u.find = templates()[size_t(ti)].find; u.desc = templates()[size_t(ti)].desc; }
                }
                if (usable(u)) rules.push_back(u);
            }
        return true;
    }
    // 古い形: templates (オン・オフ)・removed (削除した id)・rules (自分の決まり) → 1 つの並びに
    rules.clear();
    std::vector<std::string> removed;
    if (auto* x = v.get("removed"); x && x->type == json::Value::Array)
        for (auto& r : x->arr) if (r.type == json::Value::String) removed.push_back(r.str);
    const json::Value* on = v.get("templates");
    size_t user_at = 0;
    for (auto& t : templates()) {
        if (std::find(removed.begin(), removed.end(), t.id) != removed.end()) continue;
        Rule r = from_template(t);
        if (on && on->type == json::Value::Object)
            if (auto* b = on->get(t.id); b && b->type == json::Value::Bool) r.on = b->b;
        rules.push_back(r);
        if (std::string(t.id) == "yt_single") user_at = rules.size();   // 自分の決まりは前と同じく再生リストの後に
    }
    if (auto* x = v.get("rules"); x && x->type == json::Value::Array) {
        std::vector<Rule> users;
        for (auto& r : x->arr) {
            if (r.type != json::Value::Object) continue;
            Rule u = read_rule(r);
            u.id.clear();
            if (u.kind == Kind::Special) continue;
            if (usable(u)) users.push_back(u);
        }
        if (user_at == 0) user_at = rules.size();
        rules.insert(rules.begin() + std::ptrdiff_t(std::min(user_at, rules.size())), users.begin(), users.end());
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
    std::string o = "{\n  \"version\": 2,\n  \"enabled\": " + std::string(enabled ? "true" : "false") + ",\n  \"notify\": " + (notify ? "true" : "false") + ",\n  \"rules\": [";
    for (size_t i = 0; i < rules.size(); i++) {
        const Rule& r = rules[i];
        o += i ? ",\n    " : "\n    ";
        o += "{\"id\": " + jstr(r.id) + ", \"on\": " + std::string(r.on ? "true" : "false") + ", \"kind\": " + std::to_string(int(r.kind)) +
             ", \"site\": " + jstr(r.site) + ", \"find\": " + jstr(r.find) + ", \"repl\": " + jstr(r.repl) + ", \"title\": " + jstr(r.title) +
             ", \"desc\": " + jstr(r.desc) + "}";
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
                if (p[0] != '!' && (p.back() == '*' ? q[i].first.compare(0, p.size() - 1, p, 0, p.size() - 1) == 0 : q[i].first == p)) { m = true; break; }
            for (auto& p : ps)   // !名前 = 消さない (* で全部消すときに残す項目)
                if (p[0] == '!' && q[i].first == p.substr(1)) { m = false; break; }
            if (m) { q.erase(q.begin() + long(i)); q_has_eq.erase(q_has_eq.begin() + long(i)); hit = true; }
            else i++;
        }
        return hit;
    }
};

bool is_youtube(const std::string& h) { return host_is(h, "youtube.com") || h == "youtu.be" || host_is(h, "youtube-nocookie.com"); }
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

// サイトの並び (, 区切り) のどれかに当たるか。空はどこでも
bool site_match(const std::string& host, const std::string& sites) {
    if (sites.empty()) return true;
    const std::string h = lower(host), s = lower(sites);
    size_t a = 0;
    while (a <= s.size()) {
        size_t b = s.find(',', a);
        if (b == std::string::npos) b = s.size();
        std::string d = trim(s.substr(a, b - a));
        if (!d.empty() && host_is(h, d)) return true;
        a = b + 1;
    }
    return false;
}

// サイトを置き換え: find の並びのどれかに当たれば repl へ。www.・m.・mobile. は repl に揃え (www. は残す)、ほかの頭 (vm. など) は残す
bool swap_host(std::string& host, const std::string& finds, const std::string& repl) {
    if (repl.empty()) return false;
    const std::string h = lower(host), s = lower(finds), r = lower(repl);
    size_t a = 0;
    while (a <= s.size()) {
        size_t b = s.find(',', a);
        if (b == std::string::npos) b = s.size();
        const std::string d = trim(s.substr(a, b - a));
        a = b + 1;
        if (d.empty() || !host_is(h, d)) continue;
        if (h == d) host = r;
        else {
            const std::string head = h.substr(0, h.size() - d.size());   // "www." など
            if (head == "www.") host = "www." + r;
            else if (head == "m." || head == "mobile.") host = r;
            else host = head + r;
        }
        return host != h;
    }
    return false;
}

// 専用の処理。s は今の文 (URL の物は 1 つの URL のとき)
bool special(const std::string& id, std::string& s) {
    if (id == "trim") { const std::string t = trim(s); if (t == s) return false; s = t; return true; }
    if (id == "pdf_join") {
        if (single_url(trim(s))) return false;
        const std::string j = join_lines(s);
        if (j == s) return false;
        s = j;
        return true;
    }
    const std::string t = trim(s);
    if (!single_url(t)) return false;
    Url u;
    if (!u.parse(t)) return false;
    bool hit = false;
    if (id == "unwrap") {
        const std::string* inner = nullptr;
        if (host_is(u.host, "google.com") || u.host.compare(0, 7, "google.") == 0 || u.host.find(".google.") != std::string::npos) {
            if (u.path == "/url") { inner = u.get("q"); if (!inner || inner->compare(0, 4, "http") != 0) inner = u.get("url"); }
        } else if ((u.host == "l.facebook.com" || u.host == "lm.facebook.com" || u.host == "l.instagram.com") && u.path == "/l.php") inner = u.get("u");
        if (inner) {
            Url v;
            const std::string w = unescape_all(*inner);
            if (single_url(w) && v.parse(w)) { u = v; hit = true; }
        }
    } else if (id == "mobile_pc") {
        std::string h = u.host;
        if (h == "m.youtube.com") h = "www.youtube.com";
        else if (h == "mobile.x.com") h = "x.com";
        else if (h == "mobile.twitter.com") h = "twitter.com";
        else if (h == "m.facebook.com") h = "www.facebook.com";
        else if (h.size() > 16 && h.compare(h.size() - 16, 16, ".m.wikipedia.org") == 0) h = h.substr(0, h.size() - 16) + ".wikipedia.org";
        if (h != u.host) { u.host = h; hit = true; }
    } else if (id == "strip_amazon") {
        if (!is_amazon(u.host)) return false;
        const std::string a = asin_of(u.path);
        if (!a.empty()) {
            if (u.path != "/dp/" + a || !u.q.empty()) { u.path = "/dp/" + a; u.q.clear(); u.q_has_eq.clear(); hit = true; }
        } else if (u.remove("ref,ref_,tag,pd_rd_*,pf_rd_*,linkCode,linkId,content-id,crid,sprefix,qid,sr,dib,dib_tag,_encoding")) hit = true;
        const size_t r = u.path.find("/ref=");   // パスの後ろの /ref=… (検索の結果などの URL)
        if (r != std::string::npos) { u.path.resize(r); hit = true; }
    } else if (id == "strip_aliexpress") {
        if (!host_is(u.host, "aliexpress.com") && !host_is(u.host, "aliexpress.us")) return false;
        const size_t p = u.path.find("/item/");
        if (p != std::string::npos && !u.q.empty()) { u.path = u.path.substr(p); u.q.clear(); u.q_has_eq.clear(); hit = true; }
        else if (u.remove("spm,scm,aff_*,sk,terminal_id,afSmartRedirect,gatewayAdapt,algo_*,pdp_*,utparam,_randl_*,bizType,srcSns,businessType,platform,social_params,tt,mb,fromSns,shareId,sourceType,shareFrom")) hit = true;
    } else if (id == "yt_single") {
        if (is_youtube(u.host) && u.get("v") && u.remove("list,index,start_radio,rv,pp")) hit = true;
    } else if (id == "yt_short") {
        if ((u.host == "www.youtube.com" || u.host == "youtube.com" || u.host == "m.youtube.com") && u.path == "/watch") {
            if (const std::string* v = u.get("v"); v && !v->empty()) {
                const std::string vid = *v;
                u.remove("v");
                u.host = "youtu.be";
                u.path = "/" + vid;
                hit = true;
            }
        }
    } else if (id == "decode") {
        const std::string d = unescape_nonascii(t);
        if (d == t) return false;
        s = d;
        return true;
    }
    if (!hit) return false;
    s = u.str();
    return true;
}

}  // namespace

std::string Rules::apply(const std::string& text, std::vector<std::string>* applied) const {
    std::string s = text;
    bool url_touched = false;   // URL の規則が効いたら、前後の空白は落とした形で返す (前と同じ)
    for (const Rule& r : rules) {
        if (!r.on) continue;
        const std::string old = s;
        const std::string t = trim(s);
        const bool one = single_url(t);
        switch (r.kind) {
            case Kind::Special:
                if (special(r.id, s) && one && r.id != "trim") url_touched = true;
                break;
            case Kind::UrlOnly: {
                if (one || r.site.empty()) break;
                const std::vector<std::string> us = urls_in(t);
                Url u;
                if (us.size() == 1 && u.parse(us[0]) && site_match(u.host, r.site)) s = us[0];
                break;
            }
            case Kind::RemoveParam: {
                Url u;
                if (one && u.parse(t) && site_match(u.host, r.site) && u.remove(r.find)) { s = u.str(); url_touched = true; }
                break;
            }
            case Kind::Host: {
                Url u;
                if (one && u.parse(t) && site_match(u.host, r.site) && swap_host(u.host, r.find, r.repl)) { s = u.str(); url_touched = true; }
                break;
            }
            case Kind::Replace:
            case Kind::CutAfter: {
                if (r.find.empty()) break;
                std::string* w = &s;
                std::string tt = t;
                if (!r.site.empty()) {   // サイトを決めた規則は、そのサイトの URL だけ
                    Url u;
                    if (!one || !u.parse(t) || !site_match(u.host, r.site)) break;
                    w = &tt;
                }
                if (r.kind == Kind::Replace) {
                    for (size_t p = w->find(r.find); p != std::string::npos; p = w->find(r.find, p + r.repl.size())) w->replace(p, r.find.size(), r.repl);
                } else {
                    const size_t p = w->find(r.find);
                    if (p != std::string::npos) w->resize(p);
                }
                if (w == &tt && tt != t) { s = tt; url_touched = true; }
                break;
            }
        }
        if (s != old && applied) applied->push_back(r.name());
    }
    (void)url_touched;
    return s;
}

}  // namespace cliprules
}  // namespace shunti
