// 同じ読みの語の選び直し。モデルが取り違えやすい組だけを、前後の語を根拠に直す。
// 根拠がはっきりしないときは何もしない (モデルの答えのまま)。
//
// - 構成 → 校正 (原稿を書き上げて構成を頼む): Wikipedia の文で測ると、モデルは 校正 が正しい文でもほとんど 構成 にしていた。
//   構成 のほうがずっと多い語なので、校正 の点数をいつも上げると 構成 が正しい文が壊れる
// - 現行 → 原稿 (現行の構成を考える) と、逆の 原稿 → 現行 (原稿を維持する): モデルはどちらも 95% ほど当てる。間違えやすい言い方だけを、点数の差が小さいときに直す
#pragma once
#include <initializer_list>
#include <iterator>
#include <string>

namespace homophone {

using str = std::u32string;

inline bool starts(const str& s, const char32_t* t) { const str k(t); return s.compare(0, k.size(), k) == 0; }
inline bool ends(const str& s, const char32_t* t) { const str k(t); return s.size() >= k.size() && s.compare(s.size() - k.size(), k.size(), k) == 0; }
inline bool has(const str& s, const char32_t* t) { return s.find(t) != str::npos; }
template <class F> bool any(std::initializer_list<const char32_t*> l, F f) { for (const char32_t* t : l) if (f(t)) return true; return false; }

// 構成 の前の文 pre・後ろの文 post (どちらも変換した表記) から、校正 と言い切れるか
inline bool is_proofreading(const str& pre, const str& post) {
    const auto next = [&](const char32_t* t) { return starts(post, t); };
    const auto prev = [&](const char32_t* t) { return ends(pre, t); };

    // 直前の語とつながって 構成 になる形 (再構成・ページ構成)
    if (any({U"再", U"ページ", U"画面", U"番組", U"チーム", U"システム", U"シリーズ", U"写真", U"家族", U"楽曲"}, prev)) return false;
    // 後ろに続けば 校正 に決まる語 (校正係・校正刷り・校正記号)
    if (any({U"係", U"刷", U"ずり", U"スリ", U"紙", U"記号", U"ミス", U"上のミス", U"漏れ", U"もれ", U"支援", U"完了", U"不足", U"・校閲", U"校閲", U"と校閲", U"や校閲"}, next)) return true;
    // 後ろに続けば 構成 の語 (構成要素・構成を考える)
    if (any({U"要素", U"員", U"比", U"図", U"案", U"さ", U"する要素", U"する単語", U"する文", U"する部分", U"している要素", U"を考", U"を決", U"を練", U"を変",
             U"を見直", U"を組", U"を工夫", U"を立て", U"を作", U"を整", U"を説明", U"を示", U"を理解", U"を検討", U"を相談", U"をまと", U"を固", U"を直", U"を維持", U"を崩", U"を分析"}, next)) return false;
    // 前に並べば 校正 に決まる語 (推敲・校正)
    if (any({U"推敲・", U"推敲と", U"推敲や", U"推敲、", U"校閲・", U"校閲と", U"校閲や", U"校閲、", U"点検・", U"点検と", U"点検や", U"誤字脱字の", U"誤植の", U"原稿を", U"草稿を",
             U"ゲラの", U"ゲラを", U"刷りの", U"刷りを", U"計測器を", U"測定器を"}, prev)) return true;
    // 原稿の校正を〜・原稿の校正や〜 と、原稿の の後で こうせい だけを変換したとき (原稿の構成は三部からなる は直さない)
    if (any({U"原稿の", U"草稿の"}, prev) && (post.empty() || any({U"を", U"や", U"、"}, next))) return true;

    // 〜の・〜を が直前にあるなら、それが文章か計器のときだけ (番組の構成を依頼する・チームを構成して は直さない)
    if (!pre.empty() && (pre.back() == U'の' || pre.back() == U'を')) {
        const str noun = pre.substr(0, pre.size() - 1);
        if (ends(noun, U"日本") || !any({U"原稿", U"草稿", U"文章", U"文書", U"論文", U"記事", U"著書", U"書籍", U"本", U"書類", U"資料", U"冊子", U"訳文", U"翻訳", U"辞書",
                                          U"本文", U"テキスト", U"レポート", U"出版社", U"印刷所", U"計測器", U"測定器", U"計", U"機器", U"秤", U"センサー", U"装置"},
                                         [&](const char32_t* t) { return ends(noun, t); })) return false;
    }
    const auto near = [&](const char32_t* t) { return has(pre, t) || has(post, t); };
    // 人に頼む・手伝う のは、番組や組織の話でなければ 校正
    if (any({U"を頼", U"を手伝", U"を依頼"}, next) &&
        !any({U"番組", U"台本", U"脚本", U"ドラマ", U"放送", U"舞台", U"演出", U"映画", U"作曲", U"音楽", U"チーム", U"組織", U"システム", U"サーバ", U"ネットワーク", U"画面",
              U"デザイン", U"レイアウト", U"企画"}, near)) return true;
    // 出版か計測の話で、校正 に合う動作が続く (原稿を書き上げて校正をお願いする)
    return any({U"原稿", U"草稿", U"ゲラ刷", U"誤植", U"誤字", U"脱字", U"校閲", U"推敲", U"印刷所", U"印刷物", U"出版社", U"出版物", U"入稿", U"編集者", U"著書", U"刊行", U"書き上げ",
                U"書き終", U"清書", U"校了", U"スペルチェック", U"誤訳", U"分銅", U"計測器", U"測定器", U"標準器", U"標準物質", U"温度計", U"トルクレンチ"}, near) &&
           any({U"作業", U"をお願", U"を願", U"を受け", U"を終", U"をかけ", U"をし", U"を行", U"を済ま", U"をチェック", U"を始", U"を急", U"を任せ", U"を経", U"に出", U"に回",
                U"が終", U"が済", U"が必要", U"が入", U"が行わ", U"がなさ", U"がほとんど", U"が不十分", U"が足り", U"は終", U"の仕事", U"の段階", U"の担当", U"の締", U"の際",
                U"も行", U"も兼", U"前に", U"後に", U"中に", U"し終", U"し直", U"して", U"した", U"します", U"し、", U"するため", U"スタッフ"}, next);
}

// 現行 の前の文 pre・後ろの文 post から、原稿 と言い切れるか
inline bool is_manuscript(const str& pre, const str& post) {
    const auto next = [&](const char32_t* t) { return starts(post, t); };
    const auto near = [&](const char32_t* t) { return has(pre, t) || has(post, t); };
    // 制度や製品の話、今のままにする・変える話なら 現行
    if (any({U"システム", U"サーバ", U"ネットワーク", U"制度", U"法律", U"法令", U"憲法", U"番組", U"体制", U"組織", U"チーム", U"内閣", U"車両", U"機種", U"モデル", U"製品",
             U"部品", U"設備", U"画面", U"アプリ", U"維持", U"踏襲", U"変更", U"廃止", U"移行"}, near)) return false;
    // 後ろに続けば 原稿 に決まる言い方
    if (any({U"紛失", U"枚数", U"待ち", U"執筆", U"の紛失", U"の枚数", U"の執筆", U"の締め", U"の締切", U"の〆切", U"の提出を", U"の提出が", U"の提出は", U"の提出期限",
             U"の依頼を", U"の依頼が", U"の依頼に", U"の校正", U"の推敲", U"の清書", U"の添削", U"の件で", U"の件に", U"の件は"}, next)) return true;
    if (!next(U"の構成")) return false;
    // 文章を組み立てる話 (原稿の構成を考える)、または出版の話
    const str rest = post.substr(3);
    return any({U"を考", U"を練", U"を決", U"を組", U"を立て", U"を相談", U"を担当", U"をまと", U"がまと", U"が決", U"が固", U"が甘", U"が弱", U"で悩", U"に悩", U"に迷", U"に困",
                U"について相談", U"について打", U"についてアドバイス", U"案"}, [&](const char32_t* t) { return starts(rest, t); }) ||
           any({U"記事", U"雑誌", U"執筆", U"連載", U"編集者", U"締め切り", U"締切", U"入稿", U"読者", U"段落", U"見出し", U"出版"}, near);
}

// 原稿 の前の文 pre・後ろの文 post から、現行 と言い切れるか
inline bool is_current(const str& pre, const str& post) {
    if (is_manuscript(pre, post)) return false;   // 下の 2 つの規則が互いに打ち消さないように
    const auto next = [&](const char32_t* t) { return starts(post, t); };
    const auto near = [&](const char32_t* t) { return has(pre, t) || has(post, t); };
    // じかに続けば 現行 に決まる語 (現行モデル・現行制度)。原稿用紙・原稿料 などは入れない
    if (any({U"記事", U"作品", U"制度", U"法", U"憲法", U"刑法", U"民法", U"版", U"モデル", U"車", U"機", U"型", U"品", U"世代", U"シリーズ", U"路線", U"ダイヤ", U"ルール",
             U"システム", U"バージョン", U"ヴァージョン", U"プラン", U"サービス", U"契約", U"体制"}, next)) return true;
    // 書き物の話なら 原稿 のまま (原稿の質を維持する・原稿のまま入稿する)
    if (any({U"執筆", U"編集者", U"連載", U"入稿", U"校正", U"校閲", U"推敲", U"締め切り", U"締切", U"〆切", U"作家", U"著者", U"書き上げ", U"掲載", U"出版", U"講演", U"スピーチ",
             U"手書き", U"直筆", U"質", U"クオリティ", U"ペース"}, near)) return false;
    // 今のままにする・今のものと比べる言い方
    if (any({U"を維持", U"を踏襲", U"を継続", U"を据え置", U"のまま使", U"のまま維持", U"のまま運用", U"のまま継続", U"のまま続", U"のまま据え", U"のままで良", U"のままでよ",
             U"のままでい", U"のままで問題", U"のままで大丈夫", U"とは異な", U"とは違", U"より安", U"より高", U"より早", U"より速", U"より大き", U"より小さ", U"より広", U"より軽",
             U"より優", U"の制度", U"の法", U"の体制", U"のシステム", U"のモデル", U"の機種", U"のバージョン", U"のヴァージョン", U"のやり方", U"の運用", U"の契約", U"のレーベル",
             U"のシリーズ", U"の車両", U"の路線", U"のダイヤ", U"の設備", U"のプラン", U"のサービス", U"の記事"}, next)) return true;
    // 現行の〜を維持する (同じ節の中だけ)
    const str clause = post.substr(0, post.find_first_of(U"、。"));
    return next(U"の") && any({U"を維持", U"を踏襲", U"を据え置"}, [&](const char32_t* t) { return has(clause, t); });
}

struct Rule {
    const char32_t* from;
    const char32_t* to;
    double max_gap;   // モデルの点数の差 (コスト) がこれより大きければ直さない
    bool (*test)(const str& pre, const str& post);
};
constexpr Rule RULES[] = {   // 上から順に当てる (原稿 に直してから 校正 を見る)
    {U"原稿", U"現行", 2500.0, is_current},
    {U"現行", U"原稿", 2500.0, is_manuscript},
    {U"構成", U"校正", 1e9, is_proofreading},
};

// pre・post は長くてもよい。離れた話題に引かれないように、近くだけを見る
inline bool applies(const Rule& r, const str& pre, const str& post) {
    return r.test(pre.size() > 40 ? pre.substr(pre.size() - 40) : pre, post.substr(0, 24));
}

}  // namespace homophone
