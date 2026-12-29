// 端末で動くかな漢字変換エンジン (ラティス + スコアラー + 上位 k)。外部ライブラリなしの C++17。
// shuntelligence の推論エンジン。学習側 (非公開) と同じ計算をし、候補の並びが学習側と一致することを確かめてある。
// Android では JNI、HarmonyOS では NAPI (napi_kkc.cpp) から呼ぶ。
#pragma once
#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#define KKC_API extern "C" __declspec(dllexport)
#else
#define KKC_API extern "C" __attribute__((visibility("default")))
#endif

struct kkc_engine;

// 辞書 (shuntorge, kkc_lex.bin) とモデル (shuntelligence, kkc_model.bin) の中身。呼び出し側が mmap したものをそのまま渡す (エンジンは複製しない)。
KKC_API kkc_engine* kkc_open(const void* lex, size_t lex_size, const void* model, size_t model_size);
// 辞書の索引 (kkc_index_save で書いたもの) を使って開く。索引が辞書と合わなければ kkc_open と同じく辞書をなめて作る。
// idx は 8 バイト境界で、エンジンを閉じるまで置いておく (ファイルを写したまま渡す)
KKC_API kkc_engine* kkc_open_index(const void* lex, size_t lex_size, const void* model, size_t model_size, const void* idx, size_t idx_size);
// 辞書の索引を out に書く。返り値は要るバイト数 (cap が足りなければ書かない)。kkc_index_used は索引から指した中身 (0 なら作った)
KKC_API size_t kkc_index_save(kkc_engine* e, void* out, size_t cap);
KKC_API int kkc_index_used(kkc_engine* e);
// PC 用: ファイルを読み込んで開く
KKC_API kkc_engine* kkc_open_files(const char* lex_path, const char* model_path);
KKC_API void kkc_close(kkc_engine* e);
KKC_API void kkc_set_threads(kkc_engine* e, int n);
KKC_API void kkc_set_typo(kkc_engine* e, int on, float bias);
// 提案の種類 (kkc_last_suggest)
enum { KKC_SUGGEST_TYPO = 1, KKC_SUGGEST_DATE = 2, KKC_SUGGEST_ADDRESS = 3, KKC_SUGGEST_ENGLISH = 4, KKC_SUGGEST_ALT = 5, KKC_SUGGEST_MOOD = 6, KKC_SUGGEST_SYMBOL = 7, KKC_SUGGEST_TYPO_TOP = 8, KKC_SUGGEST_AFTER = 9 };
// 提案: オンにすると、変換の域を超えるもの (打ち間違いの直し・日付・郵便番号の住所) を候補に混ぜず kkc_last_suggest に出す
KKC_API void kkc_set_suggest(kkc_engine* e, int on);
// 豆腐になる字を含む候補を除外する (1 = 変体仮名、2 = ヒエログリフ、4 = 麻雀牌など。既定 7)。端末側で字形の有無を調べるなら 0 に
KKC_API void kkc_set_char_filter(kkc_engine* e, int mask);
KKC_API void kkc_set_latin(kkc_engine* e, int on);
KKC_API void kkc_set_latin_mid2(kkc_engine* e, int on);   // M5 の世代: 英字の語の後ろに残ったキーを読み直してつなぐ (IDha -> ID + は)
KKC_API int kkc_has_word(kkc_engine* e, const uint16_t* r, int nr, const uint16_t* s, int ns);   // 読み r・表記 s の語が辞書にあるか (12/15)
KKC_API int kkc_latin_word(kkc_engine* e, const uint16_t* key, int nk, uint16_t* out, int cap);   // 綴り -> 辞書の英字の語の表記   // 英字の打ち分け (ローマ字で打った英単語のエッジ)。既定はオン
KKC_API int kkc_reading_of(kkc_engine* e, const uint16_t* text, int n, uint16_t* out, int cap);   // 表記 (256 字まで) の読みを辞書から推し量る。読みの候補を改行で区切って返す (先頭がいちばん安い道)。返り値は長さ (分からなければ 0)
KKC_API void kkc_set_typo_promote(kkc_engine* e, double per_char);   // 打ち間違いの直しを 1 位にする差 (1 字あたり)
KKC_API double kkc_last_typo_margin(kkc_engine* e);
KKC_API int kkc_last_suggest(kkc_engine* e, uint16_t* out, int cap, int32_t* kinds, int kcap);   // 打ち間違いの直し (S7〜): on/off と控えめにする値

// 変換。ctx = 左の文脈 (確定済みの文)、kana = 読み (UTF-16)。上位 maxout 個の表記を 0 区切りの UTF-16 で out に書く。
// 返り値は候補の数 (out が足りなければ -1)。use_model = 0 なら辞書のコストだけ (スコアラーを通さない)。
// use_model = 2 なら段階式: まず辞書だけで変換し、辞書が迷っている (1 位と 2 位のコストの差が小さい) ときだけスコアラーを通す。
KKC_API int kkc_convert(kkc_engine* e, const uint16_t* ctx, int nctx, const uint16_t* kana, int nk,
                        int maxout, int use_model, uint16_t* out, int cap);

// 打ったキーの並び (ローマ字の英字) を渡す。英字のまま打った語 (github) を候補にできるようにする。
// keys = 打ったキー (英字・記号そのまま)。span_end[i] = 読みの i 文字目がキーの何文字目までで決まったか (単調増加)。
// 直後の 1 回の kkc_convert にだけ効く (その変換の読みの長さが nk と合わなければ使わない)
KKC_API void kkc_set_keys(kkc_engine* e, const uint16_t* keys, int nkeys, const int32_t* span_end, int nk);

// 音声入力 (β): 聞き間違いの操作の表 (hear_ops.tsv) を読む (全部の engine で共通)。返り値は操作の数、読めなければ -1
KKC_API int kkc_voice_hear(const char* path);
// 12/09: 音素の辞書を普通の辞書 (版 1) から作る (voice_lex_ph.bin と同じ中身)。malloc した領域を返し、kkc_free_buf で返す。失敗は nullptr
KKC_API uint8_t* kkc_make_lex_ph(const uint8_t* lex, size_t size, size_t* out_size);
KKC_API void kkc_free_buf(void* p);
// 音声入力 (β): 音響モデルが聞いた音素 (番号 1〜42) を、音素の辞書 (lex_ph.bin) と音素を入口にしたモデルで開いた engine で変換する。
// 上位 maxout 個を 0 区切りで out に、返り値は個数。cost = 1 位のパスの合計コスト (小さいほど良い。1000 = スコア 1)
KKC_API int kkc_convert_phones(kkc_engine* e, const uint8_t* ids, int nids, int maxout, uint16_t* out, int cap, double* cost);
// 12/09 XS4L: 次の kkc_convert_heard の間の段階・高低の確かさ (聞いた音素ごと 0〜3)。n = 0 で消す。kkc_heard_v2 = モデルが使うか
KKC_API void kkc_set_heard_extra(kkc_engine* e, const uint8_t* gap, const uint8_t* hlc, int n);
KKC_API int kkc_heard_v2(kkc_engine* e);
// 12/09 声の学習: 直前の声の変換のエッジを作った聞き間違いの操作 (kkc_ph_edges と同じ並びで 2 つずつ、無ければ -1)・操作の名前・使う人ごとのコストの足し引き
KKC_API int kkc_ph_edge_ops(kkc_engine* e, int32_t* ops2, int ecap);
KKC_API int kkc_voice_op_name(int i, char* out, int cap);
KKC_API int kkc_voice_op_bias(const char* tsv);
// 迷いつきの声の変換 (12/01、XS3L0 のように迷いの入口を学んだモデル用。engine.cpp の説明を参照)
KKC_API int kkc_convert_heard(kkc_engine* e, const uint8_t* ids, const uint8_t* q1, const uint8_t* alt, const uint8_t* q2, const uint8_t* hl, int n,
                              const uint8_t* xs, const uint8_t* xc, const uint8_t* ins, const uint8_t* ic,
                              int alt_k, int alt_span, int alt_cap, double alt_lam, double alt_max,
                              int beam, int maxout, uint16_t* out, int cap, double* cost);
// 直前の声の変換のラティスのエッジ (音素の位置・そのエッジを通る最良のパスのコスト・表記)。文節ツリー用。返り値はエッジの数
// suf (null 可) = そのエッジから最後までの最良のコスト (エッジ自身を含む)
KKC_API int kkc_ph_edges(kkc_engine* e, int32_t* s, int32_t* en, double* marg, double* suf, int ecap, uint16_t* surf, int scap);
// 読みの打ち直し (PC のキー配列の打ち間違い)。buf に count 個の読みを続けて、lens[i] = i 個目の字数、nk = 打ったとおりの読みの字数。
// 直後の 1 回の kkc_convert にだけ効き、打ち間違いのエッジをローマ字の打ち直しの代わりにこれで作る (count = 0 でもローマ字の打ち直しを止める)
KKC_API void kkc_set_alt_readings(kkc_engine* e, const uint16_t* buf, const int32_t* lens, int count, int nk);
// 声の入力の言い換え (shunti_voice.exe)。full = 音響の 1 位の読み、buf に count 個の言い換えの読み (lens[i] 字)、costs[i] = その
// 言い換えのコスト (打ち間違いの TYPO_COST の代わり)。打ち間違いのエッジと同じ形でラティスに入る。count = 0 で消すまで効き続ける。
// 打ち間違いのエッジを知っているモデル (S7 から) と kkc_set_typo(on) が要る。プロセスで 1 つ (声の窓のように 1 スレッドで使う)
KKC_API void kkc_set_voice_alts(kkc_engine* e, const uint16_t* full, int nfull, const uint16_t* buf, const int32_t* lens,
                                const int32_t* costs, int count);
// カーソルの後ろの文 (後ろの文脈、80 字ほど)。直後の 1 回の kkc_convert にだけ効く。後ろの文脈を学んだモデル (S8 から) だけが使う
KKC_API void kkc_set_right_ctx(kkc_engine* e, const uint16_t* text, int n);
// モデルが後ろの文脈を学んでいるか (S8 から 1)。使わないモデルでは後ろの文脈を作る手間を省ける
KKC_API int kkc_has_right_ctx(kkc_engine* e);

// 直前の kkc_convert の 1 位と 2 位 (表記が違う最初の 2 つ) の経路のコストの差 (大きいほど迷いが少ない)。
// 段階式 (辞書だけで決まるときはモデルを呼ばない) の判定に使う。2 位が無ければとても大きな値
KKC_API double kkc_last_margin(kkc_engine* e);
// 直前の kkc_convert の時間の内訳 (ミリ秒): [ラティス, ドラフト, エンコーダ, 区間と語, 上位 k]
KKC_API void kkc_last_times(kkc_engine* e, double* t5);
KKC_API void kkc_set_typo_cache(kkc_engine* e, int on);   // 試験用: 打ち間違いの窓の控えを使うか (既定は使う)
KKC_API void kkc_set_typo_ins(kkc_engine* e, const char* s);   // 試験用: 1 打の抜けで入れる字
KKC_API void kkc_typo_times(double* t6);   // 計測用: 打ち間違いのエッジづくりの内訳の合計 (ミリ秒)

// 検証用: 直前の kkc_convert のラティスのエッジごとのスコア u (エッジの順は学習側と同じ)。返り値はエッジの数
KKC_API int kkc_last_scores(kkc_engine* e, float* u, int cap);

// 直前の kkc_convert の 1 位の候補の語の区切り。ends[i] = i 語目の読みの終わりの位置 (読みの UTF-16 の字数)、
// lens[i] = i 語目の表記の長さ (UTF-16)。返り値は語の数。長い入力で「前の方を固定して後ろだけ変換する」ために使う
KKC_API int kkc_last_segments(kkc_engine* e, int32_t* ends, int32_t* lens, int cap);

// 直前の kkc_convert の上位の経路 (候補の木の窓用)。経路 p のコスト costs[p]・語の数 counts[p]、語ごとに読みの終わり ends と
// 表記の長さ lens (UTF-16)、表記は text に続けて書く。返り値は経路の数。kkc_convert のすぐ後に同じスレッドで呼ぶ
KKC_API int kkc_last_paths(kkc_engine* e, int pmax, double* costs, int32_t* counts, int32_t* ends, int32_t* lens, int wcap,
                           uint16_t* text, int tcap);

// 直前の kkc_convert の 1 位の候補の語ごとの品詞の左右 ID (辞書の ID。辞書に無い語は名詞の ID)。返り値は語の数。
// PC 版が文節 (自立語 + 付属語) の区切りを決めるのに使う
KKC_API int kkc_last_segment_pos(kkc_engine* e, int32_t* lids, int32_t* rids, int cap);

// ユーザー辞書。登録した語を辞書の語と同じくラティスに入れ、モデルが文脈でスコアを付ける (読みが文の途中に出てきても候補になる)。
// 品詞の左右 ID とコストは、辞書にある「同じ品詞・同じ活用の形の代表語」(読み tr・表記 ts) から写す
// (例: 登録語 ぐぐら/ググら の代表に はしら/走ら)。コストは代表語より bonus だけ下げる (選ばれやすくする)。
// 代表語が辞書に無ければ足さずに 0 を返す。kkc_convert と同じスレッドで呼ぶ
KKC_API void kkc_user_clear(kkc_engine* e);
// M5 の個人化 (版 6 のモデルのとき効く)。表記ゆれの表 (UTF-16 の TSV: かな 	 漢字 	 見出し 	 種類)。返り値は表記の数
KKC_API int kkc_set_variants(kkc_engine* e, const uint16_t* tsv, int n);
// モデルが M5 の個人化 (スタイルのマーク) を知っているか
KKC_API int kkc_personal(kkc_engine* e);
// 直前の変換で、打ち間違いの直しのパスの直したエッジの読みの区間 (始め, 終わり) × 返り値の数
KKC_API int kkc_typo_spans(kkc_engine* e, int32_t* out, int cap);
// 確定した文を読みのラティスの上でたどり、通った語のうち表記ゆれの表にある表記を 0 区切りで out に (表記の記録に数える語)
KKC_API int kkc_path_variants(kkc_engine* e, const uint16_t* reading, int nr, const uint16_t* text, int nt, uint16_t* out, int cap);
// 確定した文になる経路のうちコストのいちばん低いものの語ごとの 読みの終わり・表記の長さ・品詞の左右 ID。返り値は語の数 (無ければ 0、cap 不足は -1)
KKC_API int kkc_path_pos(kkc_engine* e, const uint16_t* reading, int nr, const uint16_t* text, int nt,
                         int32_t* ends, int32_t* l16, int32_t* lids, int32_t* rids, int cap);
// 学習した語をラティスに置く。lid >= 0 なら辞書のその品詞の項目だけを見本にする (無ければ置かない)。flags は kkc_user_add_like2 と同じ
// groups (品詞の左 ID ごとの仲間の字、長さ ngroups) を渡すと、同じ仲間の項目のうちいちばん安いものを見本にする
KKC_API int kkc_user_add_pos(kkc_engine* e, const uint16_t* r, int nr, const uint16_t* s, int ns, int bonus, int flags, int lid,
                             const char* groups, int ngroups);
// 表記が表記ゆれの表にあれば out3 = (見出しの番号, 種類, 漢字か) で 1、無ければ 0
KKC_API int kkc_variant_info(kkc_engine* e, const uint16_t* s, int n, int32_t* out3);
// 表記ごとのユーザーのマーク (1〜24 = 回数の段階 × 時期。表記を 0 区切りで並べたもの と それぞれのマーク)
KKC_API void kkc_set_marks(kkc_engine* e, const uint16_t* surfs, int n, const int32_t* marks, int nm);
// 表記の記録: fam = (見出しの番号, 漢字か, 回数) × nf、cls = 種類 0〜7 ごとの (かな, 漢字) の回数 (16 個)
KKC_API void kkc_set_style(kkc_engine* e, const int32_t* fam, int nf, const int32_t* cls);
// kkc_user_add_like と同じ。flags & 1 = 読み全体が一致したときだけ置く (短縮よみ)
KKC_API int kkc_user_add_like2(kkc_engine* e, const uint16_t* r, int nr, const uint16_t* s, int ns, const uint16_t* tr, int ntr,
                               const uint16_t* ts, int nts, int bonus, int flags);
KKC_API int kkc_user_add_like(kkc_engine* e, const uint16_t* r, int nr, const uint16_t* s, int ns, const uint16_t* tr, int ntr,
                              const uint16_t* ts, int nts, int bonus);

// 読みがちょうど r の辞書の語の表記を、コストの低い順に最大 maxout 個、0 区切りの UTF-16 で out に書く (候補の続き用。
// kkc_complete は打った読みそのものの語を除く)。返り値は数 (out が足りなければ -1)
KKC_API int kkc_words_of(kkc_engine* e, const uint16_t* r, int nr, int maxout, uint16_t* out, int cap);

// 予測: 読みが prefix で始まり、prefix より長い (長くても max_extra 字まで) 辞書の語の表記を、コストの低い (よく使う) 順に
// 最大 maxout 個、0 区切りの UTF-16 で out に書く (こん → こんにちは・こんばんは・今度…)。返り値は数 (out が足りなければ -1)。
// 辞書を読むだけなので、変換中の別のスレッドから呼んでもよい
KKC_API int kkc_complete(kkc_engine* e, const uint16_t* prefix, int np, int max_extra, int maxout, uint16_t* out, int cap);

// ユーザーごとに育つ小さいモデル。本体は固めたまま、確定した文から少しずつ動く (約 1 万個の数)。
// オンにすると変換のスコアに上乗せが入る (初めは 0 = 本体そのまま)。版 7 のモデルはユーザーベクトルも、それより前の版は MLP だけ
KKC_API int kkc_romance_enable(kkc_engine* e, int on);   // 返り値は動かす数の個数
KKC_API void kkc_romance_config(kkc_engine* e, float lr_v, float lr_W, float lr_net, float l2, float cap);
// 確定した文 text から学ぶ (直前の kkc_convert のラティスで)。1 = 学んだ、0 = ラティスに経路が無い、-1 = 直前のラティスが無い
KKC_API int kkc_romance_learn(kkc_engine* e, const uint16_t* text, int nt, float* loss);
// AI学習の移植 (12/25): 直前のラティスのエッジごとの Δu を取り出し、別のモデルの AI学習をその Δu に合わせて学ぶ
KKC_API int kkc_romance_edge_count(kkc_engine* e);
KKC_API int kkc_romance_edge(kkc_engine* e, int i, int* s, int* en, uint16_t* surf, int cap, float* delta);
KKC_API float kkc_romance_fit(kkc_engine* e, const int32_t* idx, const float* target, int n);
// 表記ごとの点数の表 (12/25 試し、既定はオフ)。鍵は表記のハッシュなのでモデルに依らない
KKC_API int kkc_romance_table(kkc_engine* e, int bits, float lr);
KKC_API void kkc_romance_table_ctx(kkc_engine* e, float lr);
KKC_API int kkc_romance_table_get(kkc_engine* e, float* out, int cap);
KKC_API int kkc_romance_table_set(kkc_engine* e, const float* in, int n);
// 保存と復元 (float の並び。大きさが違えば復元しない)
KKC_API int kkc_romance_size(kkc_engine* e);
KKC_API int kkc_romance_get(kkc_engine* e, float* out, int cap);
KKC_API int kkc_romance_set(kkc_engine* e, const float* in, int n);
KKC_API int kkc_romance_updates(kkc_engine* e);
KKC_API void kkc_romance_reset(kkc_engine* e);   // 初めの値に戻す
// 読み込んだモデルのタグ (モデルのファイルの中身から作る 32bit)。AI学習の中身はモデルの内側の数に掛ける重みなので、
// モデルごとに別のファイルに保存する (ai_learn_<タグ>.bin。軽量・標準の切り替えや更新で消えない。2026-11-06)
KKC_API uint32_t kkc_model_tag(kkc_engine* e);

// グライド入力 (QWERTY をなぞる)。mode 0 = かな (辞書の読みをローマ字の綴りでたどる)、1 = 英字 (辞書の英単語)。
// 辞書の読みの木を作る (初めの 1 回は数百 ms。kkc_glide_decode も無ければ作る)。返り値は木の節の数
KKC_API int kkc_glide_prepare(kkc_engine* e, int mode);
// 英字のなぞりの語の一覧を渡す (glide_en.tsv の中身。キー TAB 表記|表記 TAB コスト)。無ければ辞書の英字の語を使う。返り値は語の数
KKC_API int kkc_glide_set_words(int mode, const char* tsv, int n);
// 中国語をキーで打つ: 拼音 typed の候補 (0 区切り) と、候補ごとに消費する打った字の数 use。返り値は候補の数
KKC_API int kkc_zh_candidates(const char* typed, int n, int maxout, uint16_t* out, int cap, int32_t* use);
// 英字のなぞりのネットワーク (glide_nn.bin の中身)。読めれば 1
KKC_API int kkc_glide_set_net(const void* data, int n);
// keys = キーの文字 (nkeys 個)、kxy = キーの中心 (x, y を nkeys 組。キーの横の間隔を 1 にした座標)、pts = 軌跡 (x, y を npts 組、同じ座標)。
// 読みの候補を良い順に最大 nbest 個、0 区切りで out に、なぞりのコストを costs に。返り値は候補の数。kkc_convert と同じスレッドで
KKC_API int kkc_glide_decode(kkc_engine* e, int mode, const char* keys, const float* kxy, int nkeys, const float* pts, int npts,
                             int nbest, uint16_t* out, int cap, float* costs);
