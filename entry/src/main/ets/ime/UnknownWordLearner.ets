// 未知語学習 (unknown-word learning): notice when the user is assembling a word
// the converter cannot produce on its own, and after enough repetitions offer
// the assembled word as an ordinary conversion candidate.
//
// The two behaviours this watches for are the ones people actually fall back on
// when a word is missing from the dictionary:
//
//   1. PIECEWISE  - converting the word one fragment at a time (音 + 街 + ウナ)
//                   because the whole reading converts to nothing useful.
//   2. TRUNCATED  - converting a longer word that merely CONTAINS the wanted
//                   surface, then backspacing the extra characters off
//                   (かける → 翔ける → ⌫⌫ → 翔).
//
// Both leave the same trace: a run of consecutive commits, ending in a surface
// made only of content characters, whose joined reading the converter does not
// already map to the joined surface. That pair is counted, and once it has been
// re-assembled LEARN_THRESHOLD times it starts appearing as a candidate for its
// reading -- so a name/term the user keeps hand-building becomes a single tap
// from roughly the fifth time onward.
//
// Deliberately NOT linguistic: the reading learned is whatever the user actually
// typed to build the surface, not a dictionary-correct yomi. That is the point --
// it only ever has to match what the same user types the next time, so it stays
// self-consistent even for the truncated case (かける→翔), where no principled
// reading→surface split exists.
//
// Dependency-free (the dictionary check arrives as a callback, same idiom as
// PredictiveConversion taking the learning store as a parameter) so this module
// stays independently testable.

// Counted assemblies needed before a word is offered. The count reaches this on
// the Nth assembly, so the word first appears as a candidate on the N+1th time
// the reading is typed.
// 2 にしてある (以前は 4)。手で組み立て直している時点でユーザーはもう
// 「変換できない語」だと分かっていて、5回目まで待たされるのは長い。誤って
// 覚えた場合は候補の長押しで消せる (SuppressedCandidates) ので、早めに出して
// 外れを消してもらう方が体感が良い。テストが追従できるよう公開している。
export const LEARN_THRESHOLD = 2;

// 未知語学習で覚えた語を入れるユーザー辞書のパック名
export const UNKNOWN_WORD_PACK = '未知語';

// Word-shape bounds for the joined result. A single-character surface is
// allowed on purpose: trimming a longer conversion down to one kanji (かける →
// 翔ける → 翔) is exactly the 単漢字 case this exists for, and such a run only
// reaches here when it was actually assembled (see `assembled` in flush), so an
// ordinary one-word commit still can't slip through. Above 8 chars the run is a
// phrase rather than a term.
const MIN_SURFACE_LEN = 1;
export const MAX_SURFACE_LEN = 12;
// A one-kana reading is too ambiguous to hang a learned surface off.
const MIN_READING_LEN = 2;
const MAX_READING_LEN = 16;

// A run longer than this is someone typing a sentence in content fragments, not
// building one word -- discarded rather than learned.
export const MAX_RUN_FRAGMENTS = 8;

export const MAX_KEYS = 2000;
const MAX_SURFACES_PER_KEY = 4;

// 推し量った読みの確度 (PC 版と同じ)。
// HIGH = 組み立てた断片の読みをつないだものと一致する。
// MID = 断片の表記の辞書の読みで区切れて、合わない字が全体で 1 字まで。
// LOW = 長さと時間の手がかりだけが合った (推し量った読みでは学習せず、準候補にだけ出す)。
export const enum Confidence {
  None = 0,
  Low = 1,
  Mid = 2,
  High = 3,
}

function parseLevel(s: string): Confidence {
  if (s === 'high') { return Confidence.High; }
  if (s === 'mid') { return Confidence.Mid; }
  if (s === 'low') { return Confidence.Low; }
  return Confidence.None;
}

function levelName(c: Confidence): string {
  if (c === Confidence.High) { return 'high'; }
  if (c === Confidence.Mid) { return 'mid'; }
  if (c === Confidence.Low) { return 'low'; }
  return '';
}

// Resolves whether the converter can ALREADY produce `surface` for `reading`.
// Anything it can is by definition not an unknown word.
export type KnownWordFn = (reading: string, surface: string) => boolean;
// 辞書の照合 (読み, 表記)。MID の区切り照合に使う。変換器の has_word を渡す。
export type DictWordFn = (reading: string, surface: string) => boolean;

export interface LearnedSurfaceData {
  count: number;
  inferred?: boolean;
  level?: string;
}

// 保存形式は reading -> surface -> 組み立て回数 (推し量った読みは inferred と level 付き) の JSON。
export type LearnedStore = Record<string, Record<string, number | LearnedSurfaceData>>;

interface SurfaceState {
  count: number;
  inferred: boolean;
  level: Confidence;
}

interface Ranked {
  surface: string;
  count: number;
}

interface InferredCandidate {
  ok: boolean;
  reading: string;
  level: Confidence;
  score: number;
  seconds: number;
}


// 組み立てた語が isKnown() 的には「もう変換できる」語だった (辞書のどこかに
// ある) ときに呼ばれる。呼び出し側 (KeyboardController) はこれを
// KanaKanjiConverter.recordChoice(reading, surface) に繋いで、通常の
// 学習ブーストにかける。
//
// 「志岐」(しき) のような、辞書には存在するが読み全体で一発では出てこない
// くらい埋もれている語がここに当てはまる。この語を「し」「き」で分けて
// 単漢字ずつ組み立てる打ち方を続けている限り、UnknownWordLearner は
// isKnown()=true で毎回黙って捨て (「もう変換できるので未知語ではない」
// という判定自体は正しい)、かつ recordChoice も「しき」をひとつの読みと
// して一度も打っていないので一切呼ばれず、埋もれたままいつまでも学習
// されない、という穴があった。
export type KnownAssemblyFn = (reading: string, surface: string) => void;

// 未知語として1回ぶん数えられたときの通知 (入力ログ用。KeyboardController が
// InputLog.recordUnknownWord に繋ぐ)。confirmed は、直前に同じ読みを変換せず
// 消して諦めていたのと一致した組み立てだったか。このモジュールを依存なしに
// 保つため、ログへの書き込み自体はここでは行わずコールバックで外に出す。
export type LearnedWordFn = (reading: string, surface: string, confirmed: boolean) => void;

// 推し量った読み (消した読み・消した文の続き) の提案ができたときの通知 (読み, 表記)。
// HIGH/MID はここでは覚えず pending に残す。confirmInferred で初めて覚える。
export type InferredFn = (reading: string, surface: string) => void;

export interface LearnedWordPair {
  reading: string;
  surface: string;
}

// 学習した語をユーザー辞書の「未知語」パックへ登録する通知
export type RegisterWordsFn = (pairs: LearnedWordPair[]) => void;

export interface PendingProposal {
  reading: string;
  surface: string;
  level: Confidence;
}

export class UnknownWordLearner {
  static onKnownAssembly: KnownAssemblyFn | undefined = undefined;
  static onLearn: LearnedWordFn | undefined = undefined;
  static onInferred: InferredFn | undefined = undefined;
  static onRegister: RegisterWordsFn | undefined = undefined;
  // MID の照合に使う辞書引き (読み, 表記)。空なら HIGH とカタカナのひらがな形だけを照合する。
  static hasWord: DictWordFn | undefined = undefined;
  // 未知語を覚えるか (設定)。オフなら組み立ての観察・学習・提案・候補出しをしない (保存は残す)。
  static learn: boolean = true;
  // 読みを推し量って覚えるか (設定)。オフなら A・B の推し量りをしない。
  static infer: boolean = true;
  // 時刻 (試験で 60 秒を進めるため差し替えられる)
  static now: () => number = (): number => Date.now();

  // reading -> (surface -> 組み立て回数・推し量った印・確度)
  private static counts: Record<string, Record<string, SurfaceState>> = {};
  // 確認待ちの新語 (推し量った読みの HIGH/MID)。確定するまで学習しない
  private static pending: PendingProposal | undefined = undefined;

  // The run being accumulated: parallel readings/surfaces of the consecutive
  // commits seen so far, newest last.
  private static runReadings: string[] = [];
  private static runSurfaces: string[] = [];
  // Whether any fragment in the current run was backspace-truncated. A run of a
  // single fragment only qualifies when it was (signal 2 above); an untouched
  // one-word commit is just ordinary typing.
  private static runTruncated: boolean = false;

  // 3つ目の信号: ABANDONED - ひらがなで読みを最後まで打って、変換候補を見た
  // (リアルタイム候補表示は常時出ているので、これは打っている間ずっと起きて
  // いる)のに、変換せず全部消して諦めた読み。この直後に同じ読みが手作業で
  // 組み立て直されたら、「辞書にこの語がないと分かって、自分で組み立てた」
  // という一番強い合図なので、1回の再現だけで即しきい値まで進める。
  // 一度きりの合図なので、次に flush() が起きたら (一致してもしなくても)
  // 必ず消す。
  private static abandonedReading: string = '';
  private static abandonedAt: number = 0;
  private static abandonedCommit: number = 0;
  // 文の途中で消した残りの読み (確定した前の分を除く)。次の組み立てで一度だけ使う。
  private static deletedTail: string = '';
  private static deletedAt: number = 0;
  // 確定の回数。消した読みのあとに別の確定が無かったかを見る。
  private static commitSeq: number = 0;
  // 組み立てが始まったときの時刻と確定の回数。
  private static runStarted: number = 0;
  private static runCommit: number = 0;
  private static runStartedOk: boolean = false;

  static setLearned(data: LearnedStore | undefined): void {
    const next: Record<string, Record<string, SurfaceState>> = {};
    if (data !== undefined && data !== null && typeof data === 'object') {
      for (const reading of Object.keys(data)) {
        const rawEntry = data[reading];
        if (typeof rawEntry !== 'object' || rawEntry === null) { continue; }
        const entry: Record<string, SurfaceState> = {};
        for (const surface of Object.keys(rawEntry)) {
          const v = rawEntry[surface];
          if (typeof v === 'number') {
            entry[surface] = { count: v, inferred: false, level: Confidence.None };
          } else if (v !== null && typeof v === 'object') {
            const d = v as LearnedSurfaceData;
            const count = typeof d.count === 'number' ? d.count : 0;
            const inferred = d.inferred === true;
            let level = Confidence.None;
            if (typeof d.level === 'string') { level = parseLevel(d.level); }
            else if (inferred) { level = Confidence.High; }   // 前の版の inferred は確度なしで学習済み
            entry[surface] = { count: count, inferred: inferred, level: level };
          }
        }
        next[reading] = entry;
      }
    }
    UnknownWordLearner.counts = next;
    UnknownWordLearner.pending = undefined;
  }

  static getLearned(): LearnedStore {
    const out: LearnedStore = {};
    for (const reading of Object.keys(UnknownWordLearner.counts)) {
      const entry = UnknownWordLearner.counts[reading];
      const saved: Record<string, number | LearnedSurfaceData> = {};
      for (const surface of Object.keys(entry)) {
        const s = entry[surface];
        if (s.inferred || s.level !== Confidence.None) {
          const d: LearnedSurfaceData = { count: s.count };
          if (s.inferred) { d.inferred = true; }
          if (s.level !== Confidence.None) { d.level = levelName(s.level); }
          saved[surface] = d;
        } else {
          saved[surface] = s.count;
        }
      }
      out[reading] = saved;
    }
    return out;
  }

  // Kanji, katakana (incl. ー) and 々 -- the characters a word gets built out
  // of. Hiragana is excluded on purpose: an okurigana tail or a particle is
  // what separates words, so its presence means the fragment is not (yet)
  // word-building material.
  private static isContentOnly(s: string): boolean {
    if (s.length === 0) { return false; }
    for (let i = 0; i < s.length; i++) {
      const c = s.charCodeAt(i);
      const kanji = c >= 0x4e00 && c <= 0x9fff;
      const katakana = c >= 0x30a1 && c <= 0x30fc;
      const iteration = c === 0x3005;
      if (!kanji && !katakana && !iteration) { return false; }
    }
    return true;
  }

  private static isAllHiragana(s: string): boolean {
    if (s.length === 0) { return false; }
    for (let i = 0; i < s.length; i++) {
      const c = s.charCodeAt(i);
      const hira = c >= 0x3041 && c <= 0x309f;
      const choon = c === 0x30fc;
      if (!hira && !choon) { return false; }
    }
    return true;
  }

  // カタカナだけの表記 (長音 ー を含む)。辞書に無くてもひらがな形を読みとして照合する。
  private static isAllKatakana(s: string): boolean {
    if (s.length === 0) { return false; }
    for (let i = 0; i < s.length; i++) {
      const c = s.charCodeAt(i);
      const kata = c >= 0x30a1 && c <= 0x30f6;
      const choon = c === 0x30fc;
      if (!kata && !choon) { return false; }
    }
    return true;
  }

  private static toHiragana(s: string): string {
    let out = '';
    for (let i = 0; i < s.length; i++) {
      const c = s.charCodeAt(i);
      out += (c >= 0x30a1 && c <= 0x30f6) ? String.fromCharCode(c - 0x60) : s.charAt(i);
    }
    return out;
  }

  // 断片の表記 surface が読み segment を持つか。辞書引きに加えて、カタカナはひらがな形にも当てる。
  private static pieceHasReading(surface: string, segment: string, hasWord: DictWordFn | undefined): boolean {
    if (surface.length === 0 || segment.length === 0) { return false; }
    if (hasWord !== undefined && hasWord(segment, surface)) { return true; }
    return UnknownWordLearner.isAllKatakana(surface) && segment === UnknownWordLearner.toHiragana(surface);
  }

  // target を断片の表記の辞書の読みで順に区切れるときの、合った字の数 (全部の断片が要る)。
  // 合わない字は全体で何字か飛ばせる (MID は target の字数 - 1 以上合えばよい)。
  // 断片の中の 1 字を落としても辞書の読みに当たるなら、その 1 字も合わない字として数える。
  private static bestMatchedKana(target: string, surfaces: string[], hasWord: DictWordFn | undefined): number {
    const L = target.length;
    const k = surfaces.length;
    if (L <= 0 || k <= 0) { return -1; }
    const NEG = -1000000;
    const dp: number[][] = [];
    for (let i = 0; i <= k; i++) {
      const row: number[] = [];
      for (let p = 0; p <= L; p++) { row.push(NEG); }
      dp.push(row);
    }
    dp[0][0] = 0;
    for (let i = 0; i <= k; i++) {
      for (let p = 0; p <= L; p++) {
        const cur = dp[i][p];
        if (cur === NEG) { continue; }
        if (p < L && dp[i][p + 1] < cur) { dp[i][p + 1] = cur; }
        if (i >= k) { continue; }
        const surface = surfaces[i];
        for (let q = p + 1; q <= L; q++) {
          const seg = target.slice(p, q);
          if (UnknownWordLearner.pieceHasReading(surface, seg, hasWord) && dp[i + 1][q] < cur + seg.length) {
            dp[i + 1][q] = cur + seg.length;
          }
          if (seg.length < 2) { continue; }
          for (let j = 0; j < seg.length; j++) {
            const shorter = seg.slice(0, j) + seg.slice(j + 1);
            if (shorter.length === 0 || !UnknownWordLearner.pieceHasReading(surface, shorter, hasWord)) { continue; }
            if (dp[i + 1][q] < cur + shorter.length) { dp[i + 1][q] = cur + shorter.length; }
          }
        }
      }
    }
    return dp[k][L];
  }

  private static clearRun(): void {
    UnknownWordLearner.runReadings = [];
    UnknownWordLearner.runSurfaces = [];
    UnknownWordLearner.runTruncated = false;
    UnknownWordLearner.runStartedOk = false;
  }

  // Evaluate the accumulated run and count it if it looks like a word the
  // converter cannot already produce. Always leaves the run empty.
  private static flush(isKnown: KnownWordFn): void {
    if (!UnknownWordLearner.learn) {
      UnknownWordLearner.clearRun();
      return;
    }
    const surfaces = UnknownWordLearner.runSurfaces;
    const readings = UnknownWordLearner.runReadings;
    const assembled = surfaces.length >= 2 || UnknownWordLearner.runTruncated;
    if (!assembled || surfaces.length === 0) {
      UnknownWordLearner.clearRun();
      return;
    }
    const surface = surfaces.join('');
    const reading = readings.join('');
    const runSurfaces = surfaces.slice();
    const runOk = UnknownWordLearner.runStartedOk;
    const runCommit = UnknownWordLearner.runCommit;
    const runStarted = UnknownWordLearner.runStarted;
    UnknownWordLearner.clearRun();

    if (surface.length < MIN_SURFACE_LEN || surface.length > MAX_SURFACE_LEN) { return; }
    if (reading.length < MIN_READING_LEN || reading.length > MAX_READING_LEN) { return; }
    if (!UnknownWordLearner.isAllHiragana(reading)) { return; }
    if (!UnknownWordLearner.isContentOnly(surface)) { return; }
    if (isKnown(reading, surface)) {
      // 未知語ではないが、単漢字ずつ組み立て直しているという行動自体が
      // 「読み全体で一発では出てこないくらい埋もれている」ことの合図。
      // 通常の学習ブースト (KanaKanjiConverter.recordChoice) に回す。
      if (UnknownWordLearner.onKnownAssembly !== undefined) {
        UnknownWordLearner.onKnownAssembly(reading, surface);
      }
      UnknownWordLearner.abandonedReading = '';
      UnknownWordLearner.deletedTail = '';
      UnknownWordLearner.deletedAt = 0;
      return;
    }
    // 消した読み (A) と、文の途中で消した残りの読み (B) から推し量る。
    // 確度: HIGH = 推し量った読みが組み立てた断片の読みをつないだものと一致 (score 1)。
    // MID = 断片の表記の辞書の読みで区切れて、合わない字が全体で 1 字まで (score = 合った字 / 全体の字)。
    // LOW = A の長さと時間の手がかりだけが合ったもの (60 秒以内・間に別の確定なし・
    //       表記の長さ <= 読みの長さ <= 表記の長さ * 4)。LOW は推し量った読みで学習せず準候補にだけ出す。
    // 候補が複数あるときは score の高い方を、同じなら消してからの秒数が短い方を使う。
    const exact = UnknownWordLearner.abandonedReading.length > 0 && reading === UnknownWordLearner.abandonedReading;
    const now = UnknownWordLearner.now();
    const ageOf = (t: number): number => (now > t ? (now - t) / 1000 : 0);
    const hasWord = UnknownWordLearner.hasWord;
    let best: InferredCandidate = { ok: false, reading: '', level: Confidence.Low, score: 0, seconds: 0 };
    const consider = (c: InferredCandidate): void => {
      if (!c.ok) { return; }
      if (!best.ok || c.score > best.score + 1e-9 ||
          (Math.abs(c.score - best.score) <= 1e-9 && c.seconds < best.seconds)) { best = c; }
    };
    const addCandidate = (cand: string, high: boolean, allowLow: boolean, seconds: number): void => {
      const total = cand.length;
      if (high || cand === reading) {
        consider({ ok: true, reading: cand, level: Confidence.High, score: 1.0, seconds: seconds });
        return;
      }
      let matched = UnknownWordLearner.bestMatchedKana(cand, runSurfaces, hasWord);
      if (matched < 0) { matched = 0; }
      const score = total > 0 ? matched / total : 0.0;
      if (matched >= total - 1) {
        consider({ ok: true, reading: cand, level: Confidence.Mid, score: score, seconds: seconds });
      } else if (allowLow) {
        consider({ ok: true, reading: cand, level: Confidence.Low, score: score, seconds: seconds });
      }
    };
    if (UnknownWordLearner.infer) {
      if (exact) {
        addCandidate(UnknownWordLearner.abandonedReading, true, false, ageOf(UnknownWordLearner.abandonedAt));
      } else if (runOk && UnknownWordLearner.abandonedReading.length > 0) {
        const n = UnknownWordLearner.abandonedReading.length;
        if (runCommit === UnknownWordLearner.abandonedCommit && runStarted >= UnknownWordLearner.abandonedAt &&
            runStarted - UnknownWordLearner.abandonedAt <= 60000 && n >= surface.length && n <= surface.length * 4) {
          addCandidate(UnknownWordLearner.abandonedReading, false, true, ageOf(UnknownWordLearner.abandonedAt));
        }
      }
      if (UnknownWordLearner.deletedTail.length > 0) {
        const age = ageOf(UnknownWordLearner.deletedAt);
        if (UnknownWordLearner.deletedTail.length >= reading.length &&
            UnknownWordLearner.deletedTail.startsWith(reading)) {
          // 短い方から見て、結合した読みがそのまま残りの先頭に当たる (厳密な先頭一致)。
          addCandidate(reading, true, false, age);
        }
        // 打った読みが違っても、残りの読みの頭を断片の表記の辞書の読みで区切れるなら MID。
        const maxLen = Math.min(UnknownWordLearner.deletedTail.length, 16);
        for (let e = 2; e <= maxLen; e++) {
          const cand = UnknownWordLearner.deletedTail.slice(0, e);
          const matched = UnknownWordLearner.bestMatchedKana(cand, runSurfaces, hasWord);
          if (matched < 0 || matched < e - 1) { continue; }
          consider({
            ok: true, reading: cand, level: cand === reading ? Confidence.High : Confidence.Mid,
            score: matched / e, seconds: age,
          });
        }
      }
    }
    const confirmed = exact;
    UnknownWordLearner.abandonedReading = '';
    UnknownWordLearner.deletedTail = '';
    UnknownWordLearner.deletedAt = 0;
    UnknownWordLearner.bump(reading, surface, 1);
    if (UnknownWordLearner.count(reading, surface) === LEARN_THRESHOLD) {
      UnknownWordLearner.registerWord(reading, surface);
    }
    if (UnknownWordLearner.infer && best.ok) {
      if (best.level === Confidence.Low) {
        UnknownWordLearner.offerQuasi(best.reading, surface, Confidence.Low);
      } else {
        UnknownWordLearner.pending = { reading: best.reading, surface: surface, level: best.level };
        if (UnknownWordLearner.onInferred !== undefined) {
          UnknownWordLearner.onInferred(best.reading, surface);
        }
      }
    }
    if (UnknownWordLearner.onLearn !== undefined) {
      UnknownWordLearner.onLearn(reading, surface, confirmed);
    }
  }

  // 準候補として出ていた表記が、確定前にタップされて選ばれた。単体でタップ
  // された commit は runSurfaces に1件積むだけで assembled 判定を満たさず
  // (flush の assembled = surfaces.length>=2 || runTruncated) 通常の run
  // 経路では絶対にカウントされないため、別経路として直接1つ進める。
  // これでしきい値に達すれば次から本採用の候補として出る (押されたら昇進)。
  // LOW の推し量りで準候補にしていたものは、ここで学習に進めて知らせる。
  static confirmQuasi(reading: string, surface: string): void {
    if (!UnknownWordLearner.learn) { return; }
    let wasInferred = false;
    let lv = Confidence.None;
    let oldCount = 0;
    const entry = UnknownWordLearner.counts[reading];
    if (entry !== undefined) {
      const s = entry[surface];
      if (s !== undefined) {
        wasInferred = s.inferred;
        lv = s.level;
        oldCount = s.count;
      }
    }
    UnknownWordLearner.bump(reading, surface, 1);
    if (!wasInferred && lv === Confidence.Low && oldCount < LEARN_THRESHOLD) {
      const e = UnknownWordLearner.counts[reading];
      if (e !== undefined) {
        const s = e[surface];
        if (s !== undefined && s.count >= LEARN_THRESHOLD) {
          s.inferred = true;
          if (UnknownWordLearner.onInferred !== undefined) {
            UnknownWordLearner.onInferred(reading, surface);
          }
        }
      }
    }
    if (UnknownWordLearner.count(reading, surface) === LEARN_THRESHOLD) {
      UnknownWordLearner.registerWord(reading, surface);
    }
  }

  // 確認待ちの新語 (無ければ undefined)。
  static getPending(): PendingProposal | undefined {
    if (!UnknownWordLearner.learn) { return undefined; }
    const p = UnknownWordLearner.pending;
    return p === undefined ? undefined : { reading: p.reading, surface: p.surface, level: p.level };
  }

  // 確認待ちの新語を覚える。reading・surface を渡したら編集後の値で覚える。
  static confirmInferred(reading: string = '', surface: string = ''): boolean {
    if (!UnknownWordLearner.learn) {
      UnknownWordLearner.pending = undefined;
      return false;
    }
    const p = UnknownWordLearner.pending;
    if (p === undefined) { return false; }
    const r = reading.length > 0 ? reading : p.reading;
    const s = surface.length > 0 ? surface : p.surface;
    UnknownWordLearner.pending = undefined;
    UnknownWordLearner.bump(r, s, 1, true, p.level);
    UnknownWordLearner.registerWord(r, s);
    return true;
  }

  // 確認待ちの新語を捨てる (推し量った読みでは学習しない)。
  static cancelInferred(): boolean {
    if (UnknownWordLearner.pending === undefined) { return false; }
    UnknownWordLearner.pending = undefined;
    return true;
  }

  // ひらがなで打った読みを、変換せず全部消して諦めた。次にこの読みが手作業で
  // 組み立て直されたときの確認信号として1回だけ覚えておく。
  static noteAbandonedReading(reading: string): void {
    if (!UnknownWordLearner.learn || !UnknownWordLearner.infer || reading.length < MIN_READING_LEN ||
        reading.length > MAX_READING_LEN || !UnknownWordLearner.isAllHiragana(reading)) {
      UnknownWordLearner.abandonedReading = '';
      return;
    }
    UnknownWordLearner.abandonedReading = reading;
    UnknownWordLearner.abandonedAt = UnknownWordLearner.now();
    UnknownWordLearner.abandonedCommit = UnknownWordLearner.commitSeq;
  }

  // 文の途中で確定した前の分を除いた、消した残りの読み。厳密な先頭一致と辞書の読みの区切りに使う。
  static noteDeletedTail(reading: string): void {
    if (!UnknownWordLearner.learn || !UnknownWordLearner.infer || reading.length < 2 || reading.length > 128 ||
        !UnknownWordLearner.isAllHiragana(reading)) {
      UnknownWordLearner.deletedTail = '';
      UnknownWordLearner.deletedAt = 0;
      return;
    }
    UnknownWordLearner.deletedTail = reading;
    UnknownWordLearner.deletedAt = UnknownWordLearner.now();
  }

  // 確定が起きた (読みを推し量る条件の「間に別の確定が無い」を数える)。
  static noteCommit(): void {
    if (!UnknownWordLearner.learn) { return; }
    UnknownWordLearner.commitSeq++;
  }

  private static bump(reading: string, surface: string, amount: number, inferred: boolean = false,
    level: Confidence = Confidence.None): void {
    let entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) {
      if (Object.keys(UnknownWordLearner.counts).length >= MAX_KEYS) {
        UnknownWordLearner.evictWeakestKey();
      }
      entry = {};
      UnknownWordLearner.counts[reading] = entry;
    }
    const existing = entry[surface];
    if (existing !== undefined) {
      existing.count += amount;
      if (inferred) { existing.inferred = true; }
      if (level !== Confidence.None) { existing.level = level; }
      return;
    }
    if (Object.keys(entry).length >= MAX_SURFACES_PER_KEY) {
      // Keep the established spellings for this reading rather than letting a
      // one-off typo displace them.
      return;
    }
    entry[surface] = { count: amount, inferred: inferred, level: level };
  }

  // LOW の推し量りは学習せず、準候補としてだけ覚えかける (回数は 1 のまま増やさない)。
  private static offerQuasi(reading: string, surface: string, level: Confidence): void {
    let entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) {
      if (Object.keys(UnknownWordLearner.counts).length >= MAX_KEYS) {
        UnknownWordLearner.evictWeakestKey();
      }
      entry = {};
      UnknownWordLearner.counts[reading] = entry;
    }
    const existing = entry[surface];
    if (existing !== undefined) {
      if (existing.inferred || existing.count >= LEARN_THRESHOLD) { return; }
      if (existing.count <= 0) { existing.count = 1; }
      if (existing.level !== level) { existing.level = level; }
      return;
    }
    if (Object.keys(entry).length >= MAX_SURFACES_PER_KEY) { return; }
    entry[surface] = { count: 1, inferred: false, level: level };
  }

  // Drop the reading whose best surface has been assembled least often, so a
  // full store keeps learning instead of freezing at the cap.
  private static evictWeakestKey(): void {
    const keys = Object.keys(UnknownWordLearner.counts);
    if (keys.length === 0) { return; }
    let weakest = keys[0];
    let weakestScore = Number.MAX_SAFE_INTEGER;
    for (const k of keys) {
      const entry = UnknownWordLearner.counts[k];
      let best = 0;
      for (const s of Object.keys(entry)) { if (entry[s].count > best) { best = entry[s].count; } }
      if (best < weakestScore) { weakestScore = best; weakest = k; }
    }
    const next: Record<string, Record<string, SurfaceState>> = {};
    for (const k of keys) { if (k !== weakest) { next[k] = UnknownWordLearner.counts[k]; } }
    UnknownWordLearner.counts = next;
  }

  // Record one committed conversion. Fragments accumulate into the current run;
  // the run is only judged once the NEXT commit (or an explicit boundary)
  // proves no further backspace is going to truncate its tail -- without that
  // delay the truncated case (翔ける, still hiragana-tailed at commit time)
  // would be rejected before its ⌫ ever arrived.
  static observe(reading: string, surface: string, isKnown: KnownWordFn): void {
    if (!UnknownWordLearner.learn) {
      UnknownWordLearner.clearRun();
      return;
    }
    if (reading.length === 0 || surface.length === 0) {
      UnknownWordLearner.flush(isKnown);
      return;
    }
    UnknownWordLearner.settleTail(isKnown);
    if (UnknownWordLearner.runSurfaces.length === 0) {
      UnknownWordLearner.runStarted = UnknownWordLearner.now();
      UnknownWordLearner.runCommit = UnknownWordLearner.commitSeq;
      UnknownWordLearner.runStartedOk = true;
    }
    UnknownWordLearner.runReadings.push(reading);
    UnknownWordLearner.runSurfaces.push(surface);
    if (UnknownWordLearner.runSurfaces.length > MAX_RUN_FRAGMENTS) {
      UnknownWordLearner.clearRun();
    }
  }

  // Judge the settled tail: a fragment that still carries hiragana is a word
  // boundary, so the run up to it is flushed and the tail itself discarded.
  private static settleTail(isKnown: KnownWordFn): void {
    if (!UnknownWordLearner.learn) {
      UnknownWordLearner.clearRun();
      return;
    }
    const surfaces = UnknownWordLearner.runSurfaces;
    if (surfaces.length === 0) { return; }
    if (UnknownWordLearner.isContentOnly(surfaces[surfaces.length - 1])) { return; }
    UnknownWordLearner.runSurfaces = surfaces.slice(0, -1);
    UnknownWordLearner.runReadings = UnknownWordLearner.runReadings.slice(0, -1);
    UnknownWordLearner.flush(isKnown);
  }

  // A backspace deleted one character of already-committed text. While that
  // text is still the tail of the current run, shorten the run's tail to match
  // -- this is what turns 翔ける into the 翔 the user actually wanted. Returns
  // false (and drops the run) once the deletion eats past the run itself, since
  // the text being edited is then no longer what was just built.
  static truncate(): boolean {
    if (!UnknownWordLearner.learn) {
      UnknownWordLearner.clearRun();
      return false;
    }
    const surfaces = UnknownWordLearner.runSurfaces;
    if (surfaces.length === 0) { return false; }
    const tail = surfaces[surfaces.length - 1];
    // 末尾が全部ひらがな (生のかな確定・助詞など、漢字の手がかりが一切無い)
    // なら、1回のbackspaceが表記の何文字に対応するか保証できない。実機で
    // 大量発生した「〜して」のバグはまさにこれで、読みは削られないまま
    // 表記だけ削れて対応が壊れていた。
    // 翔ける (漢字+送り仮名) のようにひらがなが混じっていても、漢字が
    // 1文字でも残っていれば手がかりがあるので安全に末尾から削れる --
    // まさにこの関数が存在する理由 (かける→翔ける→⌫⌫→翔)。危険なのは
    // 「全部ひらがな」の場合だけなので、そこだけ呼び出し側
    // (KeyboardController) が代わりに abandonRun() へ回せるよう false を
    // 返す (run はそのまま残す -- まだ捨てるべきと決まったわけではない)。
    if (UnknownWordLearner.isAllHiragana(tail)) { return false; }
    if (tail.length <= 1) {
      // The whole fragment is gone: the run can't describe the text any more.
      UnknownWordLearner.clearRun();
      return false;
    }
    UnknownWordLearner.runSurfaces = surfaces.slice(0, -1);
    UnknownWordLearner.runSurfaces.push(tail.slice(0, -1));
    UnknownWordLearner.runTruncated = true;
    return true;
  }

  // 組み立て途中の run を、学習せずに捨てる。
  //
  // 削除が入った時点で「打った読み」と「画面に残っている表記」の対応が失われる。
  // truncate() は表記の末尾を1文字削るだけで読みには触らないので、例えば
  // 「〜して」まで打って「して」を消すと、読みには して が残ったまま表記だけが
  // 漢字になり、読み=〜して 表記=漢字 という実在しない対応が学習されてしまう
  // (実機で大量に発生していた)。どこまでの読みが消えた表記に対応するかは
  // 復元できないため、推測せず run ごと捨てる。
  static abandonRun(): void {
    UnknownWordLearner.clearRun();
  }

  // Explicit run boundary (sentence end, field change, non-conversion commit).
  static endRun(isKnown: KnownWordFn): void {
    if (!UnknownWordLearner.learn) {
      UnknownWordLearner.clearRun();
      return;
    }
    UnknownWordLearner.settleTail(isKnown);
    UnknownWordLearner.flush(isKnown);
  }

  // Erase an assembled word. Used when the user deletes the candidate: without
  // this the assembly count would survive the deletion and re-offer the word
  // immediately. Rebuilds rather than using `delete`, matching the codebase.
  static forget(reading: string, surface: string): void {
    if (UnknownWordLearner.pending !== undefined && UnknownWordLearner.pending.reading === reading &&
        UnknownWordLearner.pending.surface === surface) {
      UnknownWordLearner.pending = undefined;
    }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined || entry[surface] === undefined) { return; }
    const next: Record<string, SurfaceState> = {};
    for (const s of Object.keys(entry)) {
      if (s !== surface) { next[s] = entry[s]; }
    }
    if (Object.keys(next).length > 0) {
      UnknownWordLearner.counts[reading] = next;
      return;
    }
    const remaining: Record<string, Record<string, SurfaceState>> = {};
    for (const r of Object.keys(UnknownWordLearner.counts)) {
      if (r !== reading) { remaining[r] = UnknownWordLearner.counts[r]; }
    }
    UnknownWordLearner.counts = remaining;
  }

  static count(reading: string, surface: string): number {
    if (!UnknownWordLearner.learn) { return 0; }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) { return 0; }
    const s = entry[surface];
    return s === undefined ? 0 : s.count;
  }

  static isQuasi(reading: string, surface: string): boolean {
    const c = UnknownWordLearner.count(reading, surface);
    return c > 0 && c < LEARN_THRESHOLD;
  }

  static isInferred(reading: string, surface: string): boolean {
    if (!UnknownWordLearner.learn) { return false; }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) { return false; }
    const s = entry[surface];
    return s !== undefined && s.inferred;
  }

  private static registerWord(reading: string, surface: string): void {
    if (!UnknownWordLearner.learn || UnknownWordLearner.onRegister === undefined) { return; }
    UnknownWordLearner.onRegister([{ reading: reading, surface: surface }]);
  }

  // すでに学習済みの語 (しきい値に届いたもの・推し量って確認したもの) を登録へ渡す (読み込み時の移行)
  static registerLearnedWords(): void {
    if (!UnknownWordLearner.learn || UnknownWordLearner.onRegister === undefined) { return; }
    const pairs: LearnedWordPair[] = [];
    for (const reading of Object.keys(UnknownWordLearner.counts)) {
      const entry = UnknownWordLearner.counts[reading];
      for (const surface of Object.keys(entry)) {
        const s = entry[surface];
        if (s.count >= LEARN_THRESHOLD || s.inferred) {
          pairs.push({ reading: reading, surface: surface });
        }
      }
    }
    if (pairs.length > 0) { UnknownWordLearner.onRegister(pairs); }
  }

  // 保存している確度 (推し量った読みで記録したもの。無ければ None)。
  static level(reading: string, surface: string): Confidence {
    if (!UnknownWordLearner.learn) { return Confidence.None; }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) { return Confidence.None; }
    const s = entry[surface];
    return s === undefined ? Confidence.None : s.level;
  }

  // 候補の並びに合わせて、推し量った読みで覚えた表記かを返す。
  static inferredFlags(reading: string, surfaces: string[]): boolean[] {
    const out: boolean[] = [];
    for (let i = 0; i < surfaces.length; i++) { out.push(false); }
    if (!UnknownWordLearner.learn) { return out; }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) { return out; }
    for (let i = 0; i < surfaces.length; i++) {
      const s = entry[surfaces[i]];
      if (s !== undefined) { out[i] = s.inferred; }
    }
    return out;
  }

  // Learned words for exactly this reading, most-assembled first. Empty until a
  // word has cleared LEARN_THRESHOLD.
  static candidates(reading: string): string[] {
    if (!UnknownWordLearner.learn) { return []; }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) { return []; }
    const ranked: Ranked[] = [];
    for (const s of Object.keys(entry)) {
      if (entry[s].count >= LEARN_THRESHOLD) { ranked.push({ surface: s, count: entry[s].count }); }
    }
    ranked.sort((a: Ranked, b: Ranked) => b.count - a.count);
    return ranked.map((r: Ranked) => r.surface);
  }

  // 準候補 (quasi-candidates): まだ LEARN_THRESHOLD に達していない、組み立て
  // 途中の語。candidates() と違い正式な変換候補には混ぜず、「これ、覚えかけて
  // ます」を見せるためだけに使う (呼び出し側でうっすら区別して表示する)。
  static quasiCandidates(reading: string): string[] {
    if (!UnknownWordLearner.learn) { return []; }
    const entry = UnknownWordLearner.counts[reading];
    if (entry === undefined) { return []; }
    const ranked: Ranked[] = [];
    for (const s of Object.keys(entry)) {
      const c = entry[s].count;
      if (c > 0 && c < LEARN_THRESHOLD) { ranked.push({ surface: s, count: c }); }
    }
    ranked.sort((a: Ranked, b: Ranked) => b.count - a.count);
    return ranked.map((r: Ranked) => r.surface);
  }
}

// 推し量った読みの確認に出す文言 (「X」を「よみ」で覚えますか)。
export function inferredNotice(surface: string, reading: string): string {
  return `「${surface}」を「${reading}」で覚えますか`;
}
