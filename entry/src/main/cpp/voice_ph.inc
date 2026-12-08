// 声の入力 (音声入力 β、2026-11-23): 音響モデルが聞いた音素の列を、音素を入口にした変換モデル (XS2L) で変換するための部品。
// engine.cpp の中で include する (Lex・Edge・edges() を使う)。学習側 (shuntllim の kkcnative2_ph.cpp) と同じ作り:
//   聞いた音素 -> 拍ごとの正規のかな K -> 音素の辞書 (lex_ph.bin) で K のラティス -> 聞き間違いを直したエッジ (hear_ops.tsv) と ー の形を足す
//   -> エッジのスパンを音素の位置に移し、モデルの入力は音素 (U+E000 + 番号)
// 音素の番号 1〜42 は下の PH の順 (hiragana-asr の音素の頭と同じ 42 個)
namespace vph {
static const char* PH[] = {"A","E","I","N","O","U","a","b","by","ch","cl","d","dy","e","f","g","gy","h","hy","i","j","k","ky","m","my","n","ny",
                           "o","p","py","r","ry","s","sh","t","ts","ty","u","v","w","y","z"};
static int ph(const std::string& p) {
    for (int i = 0; i < 42; i++) if (p == PH[i]) return i + 1;
    return -1;
}
// 発音のかな -> 音素の番号。表に無い字があれば空
static std::vector<uint8_t> g2p(const std::u32string& w) {
    static const char32_t* ROW[] = {U"あいうえお", U"かきくけこ", U"さしすせそ", U"たちつてと", U"なにぬねの", U"はひふへほ", U"まみむめも",
                                    U"らりるれろ", U"がぎぐげご", U"ざじずぜぞ", U"だぢづでど", U"ばびぶべぼ", U"ぱぴぷぺぽ"};
    static const char* CON[] = {"", "k", "s", "t", "n", "h", "m", "r", "g", "z", "d", "b", "p"};
    static const char* V[] = {"a", "i", "u", "e", "o"};
    std::vector<std::string> o;   // 子音と母音の並び
    auto vow = [&](size_t k) { return std::string(V[k]); };
    for (size_t i = 0; i < w.size(); i++) {
        char32_t c = w[i], n = i + 1 < w.size() ? w[i + 1] : 0;
        std::string con; int v = -1;
        bool found = false;
        for (int r = 0; r < 13 && !found; r++) {
            const char32_t* p = ROW[r];
            for (int k = 0; k < 5; k++) if (p[k] == c) { con = CON[r]; v = k; found = true; break; }
        }
        if (c == U'し') con = "sh"; else if (c == U'ち') con = "ch"; else if (c == U'つ') con = "ts"; else if (c == U'ふ') con = "f";
        else if (c == U'じ' || c == U'ぢ') con = "j"; else if (c == U'づ') con = "z";
        if (!found) {
            if (c == U'や') { con = "y"; v = 0; } else if (c == U'ゆ') { con = "y"; v = 2; } else if (c == U'よ') { con = "y"; v = 4; }
            else if (c == U'わ') { con = "w"; v = 0; } else if (c == U'を') { v = 4; } else if (c == U'ゔ') { con = "v"; v = 2; }
            else if (c == U'ん') { o.push_back("N"); continue; } else if (c == U'っ') { o.push_back("cl"); continue; }
            else if (c == U'ー') {
                for (auto it = o.rbegin(); it != o.rend(); ++it) if (it->size() == 1 && strchr("aiueo", (*it)[0])) { o.push_back(*it); break; }
                continue;
            } else return {};
        }
        // 小さい字との組
        if (n == U'ゃ' || n == U'ゅ' || n == U'ょ') {
            const int k = n == U'ゃ' ? 0 : n == U'ゅ' ? 2 : 4;
            if (v == 1 && !con.empty()) {
                if (con != "sh" && con != "ch" && con != "j") con += (con == "t" || con == "d") ? "y" : "y";
                o.push_back(con); o.push_back(vow(size_t(k))); i++; continue;
            }
            if (c == U'ふ' || c == U'ゔ') { o.push_back(con + (c == U'ふ' ? "" : "")); o.push_back(vow(size_t(k))); i++; continue; }
        }
        if (n == U'ぁ' || n == U'ぃ' || n == U'ぅ' || n == U'ぇ' || n == U'ぉ') {
            const int k = int(std::u32string_view(U"ぁぃぅぇぉ").find(n));
            std::string cc = con;
            if (c == U'う') cc = "w";
            else if (c == U'て' || c == U'で') cc = c == U'て' ? "t" : "d";
            else if (c == U'き' || c == U'ぎ' || c == U'に' || c == U'ひ' || c == U'び' || c == U'ぴ' || c == U'み' || c == U'り') cc = con + "y";
            if (!cc.empty()) o.push_back(cc);
            o.push_back(vow(size_t(k))); i++; continue;
        }
        if (!con.empty()) o.push_back(con);
        o.push_back(vow(size_t(v)));
    }
    std::vector<uint8_t> r;
    for (auto& p : o) { int id = ph(p); if (id < 0) return {}; r.push_back(uint8_t(id)); }
    return r;
}

// ---- 拍と音素 ----
inline std::map<std::vector<uint8_t>, ustr>& MORA() { static std::map<std::vector<uint8_t>, ustr> m; return m; }   // 拍の音素 -> 正規のかな
inline std::map<ustr, std::vector<uint8_t>>& K2P() { static std::map<ustr, std::vector<uint8_t>> m; return m; }   // 正規のかなの拍 -> 音素

inline void build_mora() {
    auto& MO = MORA();
    if (!MO.empty()) return;
    std::vector<std::u32string> c;
    for (char32_t a = 0x3041; a <= 0x3094; a++) c.push_back(std::u32string(1, a));
    const std::u32string sm = U"ゃゅょぁぃぅぇぉ";
    for (char32_t a = 0x3041; a <= 0x3094; a++)
        for (char32_t b : sm) c.push_back(std::u32string{a, b});
    auto is_v = [](uint8_t id) { const char* p = PH[id - 1]; return p[1] == 0 && strchr("aiueo", p[0]); };
    MO[{uint8_t(ph("N"))}] = U"ん";
    MO[{uint8_t(ph("cl"))}] = U"っ";
    for (auto& s : c) {
        auto p = g2p(s);
        bool ok = (p.size() == 1 && is_v(p[0])) ||
                  (p.size() == 2 && is_v(p[1]) && !is_v(p[0]) && p[0] != ph("N") && p[0] != ph("cl"));
        if (ok && !MO.count(p)) MO[p] = ustr(s.begin(), s.end());
    }
    for (auto& kv : MO) K2P()[kv.second] = kv.first;
}

// 音素 -> 正規のかなと、かなの字ごとの音素の位置 (拍の 2 字目は -1)
inline bool p2k(const std::vector<uint8_t>& P, ustr& K, std::vector<int>& st) {
    K.clear(); st.clear();
    auto low = [](uint8_t id) {   // 無声化の大文字 -> 小文字
        const char* p = PH[id - 1];
        if (p[1] == 0 && strchr("AIUEO", p[0])) { char b[2] = {char(p[0] + 32), 0}; return uint8_t(ph(b)); }
        return id;
    };
    auto& MO = MORA();
    for (size_t i = 0; i < P.size();) {
        st.push_back(int(i));
        const uint8_t a = low(P[i]);
        size_t used = 1;
        auto it = MO.find({a});
        if (it == MO.end() && i + 1 < P.size()) { it = MO.find({a, low(P[i + 1])}); used = 2; }
        if (it == MO.end()) return false;
        for (size_t q = 1; q < it->second.size(); q++) st.push_back(-1);
        K += it->second;
        i += used;
    }
    st.push_back(int(P.size()));
    return true;
}

inline char32_t vowel_of(char32_t c) {
    static const char32_t* R[] = {U"あかさたなはまやらわがざだばぱぁゃゎ", U"いきしちにひみりぎじぢびぴぃ", U"うくすつぬふむゆるぐずづぶぷぅゅゔ",
                                  U"えけせてねへめれげぜでべぺぇ", U"おこそとのほもよろをごぞどぼぽぉょ"};
    for (int i = 0; i < 5; i++) for (const char32_t* p = R[i]; *p; p++) if (*p == c) return U"あいうえお"[i];
    return 0;
}

// ---- 聞き間違いのエッジ (学習の kkcnative2_ph.cpp と同じ作り) ----
struct HearOp { int t; int a, b; double w; };   // t: 0 CS・1 VS・2 DEL・3 INS
constexpr int HV = 1000, HN = 1001, HCL = 1002;
struct Hear { std::vector<HearOp> ops; std::vector<int> bias; int pair = 0, ops2 = 30, win = 6, minlen = 1, cost = 0; };   // bias: 操作ごとの使う人のコスト (12/09 声の学習)
inline Hear& H() { static Hear h; return h; }

inline bool is_small(char32_t c) { return c == U'ゃ' || c == U'ゅ' || c == U'ょ' || c == U'ぁ' || c == U'ぃ' || c == U'ぅ' || c == U'ぇ' || c == U'ぉ'; }
inline std::vector<ustr> moras(const ustr& K) {
    std::vector<ustr> M;
    for (size_t i = 0; i < K.size(); i++) {
        if (is_small(K[i]) && !M.empty()) M.back().push_back(K[i]);
        else M.push_back(ustr(1, K[i]));
    }
    return M;
}
inline bool is_vowel_id(int id) { const char* p = PH[id - 1]; return p[1] == 0 && strchr("aiueo", p[0]); }
inline int vowel_of_mora(const ustr& m) {
    auto it = K2P().find(m);
    if (it == K2P().end() || it->second.empty() || !is_vowel_id(it->second.back())) return -1;
    return it->second.back();
}
inline ustr mora_of(const std::vector<uint8_t>& p) { auto it = MORA().find(p); return it == MORA().end() ? ustr() : it->second; }

// 聞いた拍の列 M の i 番目に、聞いた音 -> 正解の向きで操作を当てる (直すエッジを作るとき)
inline bool apply_op(const std::vector<ustr>& M, int i, const HearOp& op, std::vector<ustr>& out) {
    const int from = op.b, to = op.a;
    out = M;
    if (op.t == 0 || op.t == 1) {
        if (i >= int(M.size())) return false;
        auto it = K2P().find(M[size_t(i)]);
        if (it == K2P().end()) return false;
        std::vector<uint8_t> p = it->second;
        if (op.t == 0) { if (p.size() != 2 || p[0] != from) return false; p[0] = uint8_t(to); }
        else { if (p.back() != from || !is_vowel_id(p.back())) return false; p.back() = uint8_t(to); }
        ustr m = mora_of(p);
        if (m.empty()) return false;
        out[size_t(i)] = m;
        return true;
    }
    const bool remove = op.t == 3;   // INS の逆 = 拍を消す・DEL の逆 = 拍を足す
    const int s = op.t == 2 ? op.a : op.b;
    if (remove) {
        if (i >= int(M.size())) return false;
        const ustr& m = M[size_t(i)];
        if (s == HN) { if (m != U"ん") return false; }
        else if (s == HCL) { if (m != U"っ") return false; }
        else { if (i == 0 || m.size() != 1 || vowel_of_mora(m) < 0 || K2P()[m].size() != 1 || vowel_of_mora(M[size_t(i - 1)]) != K2P()[m][0]) return false; }
        out.erase(out.begin() + i);
        return true;
    }
    if (i > int(M.size())) return false;
    ustr add;
    if (s == HN) { if (i == 0 || M[size_t(i - 1)] == U"ん" || M[size_t(i - 1)] == U"っ") return false; add = U"ん"; }
    else if (s == HCL) {
        if (i == 0 || i >= int(M.size()) || M[size_t(i - 1)] == U"っ" || M[size_t(i - 1)] == U"ん") return false;
        auto it = K2P().find(M[size_t(i)]);
        if (it == K2P().end() || it->second.size() != 2) return false;
        add = U"っ";
    } else {
        if (i == 0) return false;
        const int v = vowel_of_mora(M[size_t(i - 1)]);
        if (v < 0) return false;
        add = mora_of({uint8_t(v)});
        if (add.empty()) return false;
    }
    out.insert(out.begin() + i, add);
    return true;
}

inline void lookup_variant(const Lex& NL, const std::vector<ustr>& V, int ca, int cb, int d, int L0, int nm, const std::vector<int>& off,
                           std::set<std::tuple<int, int, ustr>>& seen, std::vector<Edge>& E, int op1 = -1, int op2 = -1) {
    const Hear& h = H();
    int add = 0;   // 使う人ごとの操作のコスト
    for (int o : {op1, op2}) if (o >= 0 && o < int(h.bias.size())) add += h.bias[size_t(o)];
    std::vector<uint16_t> key;
    for (int vs = std::max(0, cb - 2 * h.win); vs <= std::min(ca, int(V.size()) - 1); vs++) {
        key.clear();
        uint64_t hh = 1469598103934665603ULL;
        for (int ve = vs + 1; ve <= int(V.size()); ve++) {
            for (char32_t c : V[size_t(ve - 1)]) { key.push_back(uint16_t(c)); hh ^= uint16_t(c); hh *= 1099511628211ULL; }
            if (int(key.size()) > NL.max_word || !NL.maybe_head(hh ^ (hh >> 29))) break;
            if (ve < cb || ve - vs < h.minlen) continue;
            const int ms = L0 + vs, me = L0 + ve - d;
            if (me <= ms || me > nm) continue;
            uint32_t a, b;
            if (!NL.find(key.data(), int(key.size()), a, b)) continue;
            for (uint32_t j = a; j < b; j++) {
                const Ent en = NL.ent(j);
                if (en.cost >= ENG_COST) continue;
                ustr sf = from16(NL.s_blob + en.soff, en.slen);
                if (!seen.insert({off[size_t(ms)], off[size_t(me)], sf}).second) continue;
                E.push_back({off[size_t(ms)], off[size_t(me)], std::move(sf), int32_t(en.lid), int32_t(en.rid), int32_t(en.cost) + h.cost + add, K_TYPO, 0,
                             int16_t(op1), int16_t(op2)});
            }
        }
    }
}

inline void op_cover(const HearOp& op, int x, int& a, int& b, int& d) {
    const bool remove = op.t == 3, insert = op.t == 2;
    a = x; b = remove ? x : x + 1; d = insert ? 1 : remove ? -1 : 0;
}

inline void hear_edges(const Lex& NL, const ustr& K, std::vector<Edge>& E) {
    const Hear& h = H();
    const std::vector<ustr> M = moras(K);
    const int nm = int(M.size());
    std::vector<int> off(size_t(nm) + 1, 0);
    for (int i = 0; i < nm; i++) off[size_t(i + 1)] = off[size_t(i)] + int(M[size_t(i)].size());
    std::set<std::tuple<int, int, ustr>> seen;
    for (auto& e : E) seen.insert({e.s, e.e, e.surf});
    std::vector<ustr> V1, V2;
    for (int i = 0; i <= nm; i++) {
        const int L0 = std::max(0, i - 2 * h.win), L1 = std::min(nm, i + 2 * h.win + 1);
        const std::vector<ustr> W(M.begin() + L0, M.begin() + L1);
        const int x = i - L0;
        for (int oi = 0; oi < int(h.ops.size()); oi++) {
            const HearOp& op = h.ops[size_t(oi)];
            if (!apply_op(W, x, op, V1)) continue;
            int a1, b1, d1;
            op_cover(op, x, a1, b1, d1);
            lookup_variant(NL, V1, a1, b1, d1, L0, nm, off, seen, E, oi);
            for (int y = std::max(0, x - h.pair); y <= std::min(int(V1.size()), x + h.pair); y++) {
                for (int k = 0; k < h.ops2 && k < int(h.ops.size()); k++) {
                    const HearOp& op2 = h.ops[size_t(k)];
                    if (!apply_op(V1, y, op2, V2)) continue;
                    int a2, b2, d2;
                    op_cover(op2, y, a2, b2, d2);
                    int aa = a1, bb = b1;
                    if (y <= a1 && d2 != 0) { aa += d2; bb += d2; }
                    lookup_variant(NL, V2, std::min(aa, a2), std::max(bb, b2), d1 + d2, L0, nm, off, seen, E, oi, k);
                }
            }
        }
    }
}

// 操作の表 (hear_ops.tsv: 種類 正解の音 聞いた音 重み)。RATE・GAP の行は学習で崩す時だけ使うので読まない
inline int load_hear(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    Hear& h = H();
    h.ops.clear();
    char line[256];
    auto id = [](const char* s) { if (!strcmp(s, "V")) return HV; if (!strcmp(s, "N")) return HN; if (!strcmp(s, "cl")) return HCL; return ph(s); };
    while (fgets(line, sizeof line, f)) {
        // sscanf は使わない: glibc 2.38 の __isoc23_sscanf を要求して Linux 版の動く範囲が狭まる (12/06)
        char t[8], a[8], b[8]; double w;
        char* fld[4]; int nf = 0;
        for (char* q = line; *q && nf < 4;) {
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') *q++ = 0;
            if (!*q) break;
            fld[nf++] = q;
            while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') q++;
        }
        if (nf != 4) continue;
        for (char* q = fld[3]; *q; q++) if (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') { *q = 0; break; }
        if (strlen(fld[0]) > 7 || strlen(fld[1]) > 7 || strlen(fld[2]) > 7) continue;
        strcpy(t, fld[0]); strcpy(a, fld[1]); strcpy(b, fld[2]);
        char* e = nullptr;
        w = strtod(fld[3], &e);
        if (e == fld[3]) continue;
        HearOp o{-1, -1, -1, w};
        if (!strcmp(t, "CS")) o.t = 0; else if (!strcmp(t, "VS")) o.t = 1; else if (!strcmp(t, "DEL")) o.t = 2; else if (!strcmp(t, "INS")) o.t = 3;
        if (o.t < 0) continue;
        if (o.t <= 1) { o.a = ph(a); o.b = ph(b); if (o.a < 0 || o.b < 0) continue; }
        else if (o.t == 2) o.a = id(a); else o.b = id(b);
        h.ops.push_back(o);
    }
    fclose(f);
    std::stable_sort(h.ops.begin(), h.ops.end(), [](const HearOp& x, const HearOp& y) { return x.w > y.w; });
    h.bias.assign(h.ops.size(), 0);
    build_mora();
    return int(h.ops.size());
}

// 12/09 声の学習: 操作の名前 ("CS	b	m"・"DEL	V	-" の形。表の行の頭と同じ)
inline std::string op_label(const HearOp& o) {
    static const char* T[4] = {"CS", "VS", "DEL", "INS"};
    auto nm = [](int id) -> std::string { if (id == HV) return "V"; if (id == HN) return "N"; if (id == HCL) return "cl"; return id >= 1 && id <= 42 ? PH[id - 1] : "?"; };
    return std::string(T[o.t]) + "	" + (o.t == 3 ? "-" : nm(o.a)) + "	" + (o.t == 2 ? "-" : nm(o.b));
}
inline int op_name(int i, char* out, int cap) {
    const Hear& h = H();
    if (i < 0 || i >= int(h.ops.size())) return -1;
    const std::string s = op_label(h.ops[size_t(i)]);
    if (int(s.size()) + 1 > cap) return -1;
    memcpy(out, s.c_str(), s.size() + 1);
    return int(s.size());
}
// 行 = 種類 TAB 正解の音 TAB 聞いた音 TAB 足すコスト。表に無い操作の行は飛ばす。返り値は当てた行の数
inline int set_op_bias(const char* tsv) {
    Hear& h = H();
    h.bias.assign(h.ops.size(), 0);
    if (!tsv) return 0;
    std::vector<std::string> names;
    for (auto& o : h.ops) names.push_back(op_label(o));
    int n = 0;
    const char* p = tsv;
    while (*p) {
        const char* q = p;
        while (*q && *q != 10) q++;
        std::string line(p, q);
        p = *q ? q + 1 : q;
        const size_t t3 = line.rfind(char(9));
        if (t3 == std::string::npos) continue;
        const std::string key = line.substr(0, t3);
        long v = 0;   // strtol は使わない (glibc 2.38 の __isoc23_strtol を要求して Linux 版の動く範囲が狭まる)
        bool neg = false;
        for (size_t k = t3 + 1; k < line.size(); k++) {
            const char c = line[k];
            if (c == '-' && k == t3 + 1) neg = true;
            else if (c >= '0' && c <= '9') v = v * 10 + (c - '0');
            else break;
        }
        if (neg) v = -v;
        for (size_t i = 0; i < names.size(); i++) if (names[i] == key) { h.bias[i] = int(v); n++; break; }
    }
    return n;
}

// ---- 極太の迷い (12/01、学習の kkcnative2_ph.cpp の alt_edges と同じ作り) ----
// 音響モデルがその場所で迷った音素 (2〜4 位・抜けたかもしれない音素・余分かもしれない音素) で聞いた列を直し、直した列から引いた語を
// 直すエッジ (K_TYPO) としてラティスに足す。1 語に直す所は k まで
struct AltEdit { int t; int pi; uint8_t ph; float cost; };   // t: 0 置き換え・1 消す (余分)・2 pi の前に足す (抜け)
struct AltSet {
    std::vector<AltEdit> edits;   // P の位置
    std::vector<uint8_t> P;       // その例の音素 (p2k に渡したもの)
    int k = 2, span = 4, cap = 20000;
    double lam = 0, mx = 99;      // 直しのコスト (ln の比の和) に掛けて語のコストに足す値・和の上限
};

inline void alt_edges(const Lex& NL, const ustr& K, const AltSet& S, std::vector<Edge>& E) {
    const std::vector<uint8_t>& P = S.P;
    ustr K2; std::vector<int> st;
    if (!p2k(P, K2, st) || K2 != K) return;
    Hear& h = H();
    const std::vector<ustr> M = moras(K);
    const int nm = int(M.size());
    std::vector<int> off(size_t(nm) + 1, 0), mb;   // mb[m] = 拍 m の最初の音素の位置
    for (int i = 0; i < nm; i++) off[size_t(i + 1)] = off[size_t(i)] + int(M[size_t(i)].size());
    for (int i = 0; i < nm; i++) mb.push_back(st[size_t(off[size_t(i)])]);
    mb.push_back(int(P.size()));
    auto mora_at = [&](int pi) { int m = int(std::upper_bound(mb.begin(), mb.end(), pi) - mb.begin()) - 1; return std::max(0, std::min(nm - 1, m)); };
    std::vector<AltEdit> A;
    std::vector<int> am;
    for (auto& e : S.edits) if (e.cost <= S.mx && e.pi >= 0 && e.pi <= int(P.size()) && !(e.t != 2 && e.pi == int(P.size()))) A.push_back(e);
    std::sort(A.begin(), A.end(), [](const AltEdit& x, const AltEdit& y) { return x.pi != y.pi ? x.pi < y.pi : x.t < y.t; });
    for (auto& e : A) am.push_back(e.t == 2 && e.pi == int(P.size()) ? nm - 1 : mora_at(e.pi));
    std::set<std::tuple<int, int, ustr>> seen;
    for (auto& e : E) seen.insert({e.s, e.e, e.surf});
    long tried = 0;
    std::vector<int> pick;
    std::vector<uint8_t> loc;
    std::function<void(int, double)> rec = [&](int from, double cost) {
        if (!pick.empty()) {
            if (++tried > S.cap) return;
            const int mlo = am[size_t(pick.front())], mhi = am[size_t(pick.back())];
            const int L0 = std::max(0, mlo - 2 * h.win), L1 = std::min(nm, mhi + 2 * h.win + 1);
            loc.clear();
            size_t k = 0;
            for (int pi = mb[size_t(L0)]; pi <= mb[size_t(L1)]; pi++) {
                bool del = false, sub = false;
                for (; k < pick.size() && A[size_t(pick[k])].pi == pi; k++) {
                    const AltEdit& e = A[size_t(pick[k])];
                    if (e.t == 2) loc.push_back(e.ph);
                    else if (e.t == 1) del = true;
                    else { loc.push_back(e.ph); sub = true; }
                }
                if (pi < mb[size_t(L1)] && !del && !sub) loc.push_back(P[size_t(pi)]);
            }
            ustr VK; std::vector<int> vst;
            if (!loc.empty() && p2k(loc, VK, vst)) {
                const std::vector<ustr> V = moras(VK);
                const int W = L1 - L0, ca = mlo - L0;
                int suf = 0;   // 後ろの同じ拍の数 (直した所より前には入らない)
                while (suf < int(V.size()) - ca && suf < W - ca && V[V.size() - 1 - size_t(suf)] == M[size_t(L1 - 1 - suf)]) suf++;
                const int cb = int(V.size()) - suf, d = int(V.size()) - W;
                bool same = int(V.size()) == W;
                for (int i = 0; same && i < W; i++) same = V[size_t(i)] == M[size_t(L0 + i)];
                if (!same && cb >= ca) {
                    const int keep = h.cost;
                    h.cost = keep + int(std::lround(S.lam * cost));
                    lookup_variant(NL, V, ca, std::max(cb, ca), d, L0, nm, off, seen, E);
                    h.cost = keep;
                }
            }
        }
        if (int(pick.size()) >= S.k) return;
        for (int j = from; j < int(A.size()); j++) {
            if (!pick.empty()) {
                const AltEdit& last = A[size_t(pick.back())];
                if (am[size_t(j)] - am[size_t(pick.front())] > S.span) break;
                if (A[size_t(j)].pi == last.pi && (A[size_t(j)].t != 2 || last.t == 2)) continue;   // 同じ音素に 2 つの直し
            }
            if (cost + A[size_t(j)].cost > S.mx) continue;
            pick.push_back(j);
            rec(j + 1, cost + A[size_t(j)].cost);
            pick.pop_back();
            if (tried > S.cap) return;
        }
    };
    rec(0, 0.0);
}

// 音素のラティスに足すエッジ: 聞き間違いの直し・極太の直し (alt があれば) と、母音の繰り返しを ー と書いた形。拍の途中で切れるエッジは除く
inline void extra_edges(const Lex& NL, const ustr& K, std::vector<Edge>& E, const AltSet* alt = nullptr) {
    if (!H().ops.empty()) hear_edges(NL, K, E);
    if (alt && !alt->edits.empty()) alt_edges(NL, K, *alt, E);
    auto mid = [&](int p) { if (p <= 0 || p >= int(K.size())) return false; return is_small(K[size_t(p)]); };
    E.erase(std::remove_if(E.begin(), E.end(), [&](const Edge& e) { return mid(e.s) || mid(e.e); }), E.end());
    auto rep = [&](size_t i) {
        if (i == 0) return false;
        const char32_t v = vowel_of(K[i - 1]);
        return v && K[i] == v;
    };
    for (size_t i = 1; i < K.size(); i++)
        if (rep(i) && !mid(int(i + 1))) E.push_back({int(i), int(i + 1), U"ー", NL.noun, NL.noun, NL.oov, K_KANA});
    const size_t n0 = E.size();
    for (size_t j = 0; j < n0; j++) {
        if (E[j].kind != K_KATA || E[j].e - E[j].s < 2) continue;
        ustr s = E[j].surf;
        bool ch = false;
        for (int i = E[j].s + 1; i < E[j].e; i++) if (rep(size_t(i))) { s[size_t(i - E[j].s)] = U'ー'; ch = true; }
        if (ch) { Edge e2 = E[j]; e2.surf = s; E.push_back(std::move(e2)); }
    }
}

// 聞いた音素 (1〜42) を整える: 母音の抜けた子音には母音を補い (sh・ch・j の後は i、ほかは u)、最後の っ を落とす
inline std::vector<uint8_t> fill_vowels(const uint8_t* ids, int n) {
    std::vector<uint8_t> P;
    auto isv = [](uint8_t id) { const char* p = PH[id - 1]; return p[1] == 0 && strchr("aiueoAIUEO", p[0]); };
    const uint8_t N_ = uint8_t(ph("N")), CL = uint8_t(ph("cl")), U_ = uint8_t(ph("u")), I_ = uint8_t(ph("i"));
    const uint8_t SH = uint8_t(ph("sh")), CH = uint8_t(ph("ch")), J = uint8_t(ph("j")), Y = uint8_t(ph("y")), W = uint8_t(ph("w"));
    for (int i = 0; i < n; i++) {
        const uint8_t c = ids[i];
        if (c < 1 || c > 42) continue;
        P.push_back(c);
        if (!isv(c) && c != N_ && c != CL) {
            const bool nextv = i + 1 < n && ids[i + 1] >= 1 && ids[i + 1] <= 42 && isv(ids[i + 1]);
            const bool glide = i + 1 < n && (ids[i + 1] == Y || ids[i + 1] == W);
            if (!nextv && !glide) P.push_back(c == SH || c == CH || c == J ? I_ : U_);
        }
    }
    if (!P.empty() && P.back() == CL) P.pop_back();
    return P;
}
}  // namespace vph
