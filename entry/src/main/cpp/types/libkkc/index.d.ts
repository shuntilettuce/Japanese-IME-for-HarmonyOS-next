// libkkc.so (napi_kkc.cpp) の型。entry/src/main/cpp/types/libkkc/index.d.ts に置く
import resourceManager from '@ohos.resourceManager';

/** 辞書とモデルを開く (裏のスレッドで)。rawfile の kkc_lex.bin / kkc_model.bin を HAP の中のまま mmap する。
 * dir は 1.6.1 までの写し (filesDir に写していたもの) を消すためだけに使う */
export const loadAsync: (resMgr: resourceManager.ResourceManager, dir: string, threads: number) => Promise<boolean>;
/** 変換の結果: 候補と、1 位の候補の語の区切り (ends[i] = i 語目の読みの終わり、lens[i] = 表記の長さ) */
export interface KkcResult {
  cands: string[];
  ends: number[];
  lens: number[];
  /** 上位の経路 (表示しない。確定した語を学習するのに使う)。1 本ごとに "読みの終わり\u0001表記\u0001…"。convertAsync のときだけ */
  paths?: string[];
  /** 1 位の経路 (paths[0]) の文節 (自立語 + 付属語) ごとの読みの終わり (PC 版と同じ決まり。学習の置き換えの単位)。convertAsync のときだけ */
  phraseEnds?: number[];
  /** 1 位の語ごとの品詞の左 ID (ends と同じ並び。品詞ごとの学習)。convertAsync のときだけ。分からなければ空 */
  lids?: number[];
  /** 待ち時間の内訳 (ms): 裏のスレッドの順番待ち / 変換 / 変換が終わってから JS に届くまで */
  waitMs: number;
  runMs: number;
  deliverMs: number;
  /** 提案 (変換の域を超えるもの: 打ち間違いの直し・日付・郵便番号の住所)。convertAsync のときだけ。候補には入らない */
  sugg?: string[];
  /** 提案の種類: 1 = 打ち間違いの直し、2 = 日付・時刻、3 = 住所 */
  suggKinds?: number[];
}
/** 変換 (呼んだスレッドで。時間の内訳は 0)。文節を選ぶとき・語を作れるかを確かめるときに。
 * keys・span = 打ったキーと、読みの字ごとの「その字までのキーの数」(読みに英字が残るときだけ。kkc_set_keys) */
export const convert: (ctx: string, kana: string, max: number, keys?: string, span?: number[]) => KkcResult;
/** 変換 (裏のスレッドで。UI を止めない)。keys・span = 打ったキーと、読みの字ごとの「その字までのキーの数」(kkc_set_keys) */
export const convertAsync: (ctx: string, kana: string, max: number, keys?: string, span?: number[]) => Promise<KkcResult>;
/** 予測: 読みが prefix で始まり、あと maxExtra 字までの辞書の語を、よく使う順に最大 maxOut 個 */
export const complete: (prefix: string, maxExtra: number, maxOut: number) => string[];
/** 読み・表記の語が辞書にあるか (PC 版 Converter::has_word。未知語の MID 照合に使う) */
export const hasWord: (reading: string, surface: string) => boolean;
/** ユーザー辞書を入れ直す。forms は [読み, 表記, 代表語の読み, 代表語の表記] を 4 つずつ並べたもの。入った形の数を返す。
 * lids は形ごとの品詞の左 ID (省略可)。0 以上の形は辞書のその品詞の仲間の項目として置く */
export const setUserWords: (forms: string[], bonus: number, lids?: number[]) => number;
/** 確定した文 (読み, 表記) になるパスの語ごとの [読みの終わり, 表記の長さ, 左 ID, 右 ID] を並べたもの。パスが無ければ空 */
export const pathPos: (reading: string, text: string) => number[];
/** pathPos を裏のスレッドで */
export const pathPosAsync: (reading: string, text: string) => Promise<number[]>;
/** 品詞の表 [分類, 仲間] (左 ID ごとに 1 字) */
export const posTables: () => string[];
/** 中国語をキーで打つ: 拼音 typed の候補と、候補ごとに消費する打った字の数 */
export interface ZhResult {
  cands: string[];
  use: number[];
}
export const zhCandidates: (typed: string) => ZhResult;
/** 直前の変換の時間の内訳 (ms): [網, 下書き, エンコーダ, 区間と語, 上位k] */
export const times: () => number[];
/** 提案を分けて出すか (オフなら日付・住所・打ち間違いの直しを候補に混ぜる) */
export const setSuggest: (on: boolean) => boolean;
/** AI学習 (設定、既定オフ) のオン・オフ。path = 育てた中身の保存先 (空ならオフ)。同じ保存先なら、学習のリセットで消されたかだけを見る */
export const setAiLearn: (path: string) => boolean;
/** 確定した文 (左の文脈・読み・表記) から 1 歩学んで保存する (裏のスレッドで)。学ぶ前の損失 (学ばなかったら負) */
export const aiLearnAsync: (ctx: string, reading: string, text: string) => Promise<number>;
/** AI学習で育てた中身を消す (学習のリセット。オフでも消す)。使っていれば初めの値に戻す */
export const aiForget: (path: string) => boolean;
export const close: () => boolean;
/** 声の入力の部品を開く (裏のスレッドで)。rawfile の kkc_lex.bin / voice_xs3l0.bin / voice_e3.bin を HAP の中のまま mmap し、
 * 初回は kkc_lex.bin から音素の辞書を作って cache に控える。hear = 聞き間違いの表のファイル。
 * 返り値: 0 = 開けた、1 = 開けた (音素の辞書を作った)、負 = 失敗 */
export const voiceOpenAsync: (resMgr: resourceManager.ResourceManager, cache: string, hear: string) => Promise<number>;
/** 声の認識 (裏のスレッドで)。pcm = 16 kHz・モノラル・-1〜1 の Float32. 返り値 = [音響の ms, 変換の ms, 候補…] */
export const voiceRecognizeAsync: (pcm: ArrayBuffer) => Promise<string[]>;
/** 最後の認識の文節ツリー (VoiceTree.parse に渡す行の並び) */
export const voiceTree: () => string[];
/** 聞き間違いの操作の名前 ("CS\tb\tm")、無ければ空 */
export const voiceOpName: (i: number) => string;
/** 使う人ごとの操作のコスト (行 = 種類 TAB 正解 TAB 聞いた TAB 足すコスト)。空で消す */
export const voiceOpBias: (tsv: string) => void;
/** 声の入力の部品を閉じる */
export const voiceClose: () => boolean;
/** グライド入力の結果: 読み (mode 0) か英単語 (mode 1) の候補を良い順に、なぞりのコスト、変換で選び直した候補の番号 */
export interface GlideResult {
  readings: string[];
  costs: number[];
  /** かな: 選ばなかった読みの変換の 1 位 (良い順)。入力中の読み全体を置き換える表記 */
  alts: string[];
  pick: number;
  ms: number;
  decodeMs: number;
}
/** なぞった軌跡から候補を出す (裏のスレッドで)。mode 0 = かな、1 = 英単語。keys = キーの文字、kxy = キーの中心 (x, y の並び)、
 * pts = 軌跡 (x, y の並び)。座標はキーの横の間隔を 1 にした単位。ctx = 左の文脈、prefix = 入力中の読み (選び直しに使う) */
export const glideAsync: (mode: number, keys: string, kxy: number[], pts: number[], ctx: string, prefix: string, rerank?: boolean) => Promise<GlideResult>;
/** かなの選び直しだけを後から (glideAsync の rerank = false の後で)。pick と alts を埋めて返す */
export const glideRerankAsync: (ctx: string, prefix: string, readings: string[], costs: number[]) => Promise<GlideResult>;
/** グライドの辞書の木を前もって作る (裏のスレッドで)。木の節の数 */
export const glidePrepareAsync: (mode: number) => Promise<number>;
/** なぞりの語の一覧 (キー TAB 表記|表記 TAB コスト) を rawfile から読む。mode 2 = 中国語の拼音。行の数 */
export const glideLoadWordsAsync: (resMgr: object, mode: number, name: string) => Promise<number>;
