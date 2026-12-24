// 声の入力の学習 (β、2026-12-09。設定「声の入力の学習」、既定はオフ)。PC の声の窓 (voice_app.cpp)・Android 版と同じ決まり。
// 学ぶのは、文節の候補から選び直した時だけ (打ち直した文は、言ったことと別の事かもしれないので学ばない)。
// 1. 語: 「認識の 1 位が X の区間で Y を選んだ」を数え、2 回から X が 1 位の区間の候補に Y があれば Y を 1 位にする。
//    4 音素以上で、両方に漢字・カタカナ・英数字がある時だけ (助詞・同音の語を文脈なしで覚えると壊れる)
// 2. 聞き間違いの癖: 選んだ候補を作った聞き間違いの型を +1、選ばれなかった 1 位の型を -1。3 回から、1 回 100・最大 500 だけ
//    その型で作る候補のコストを動かす。学びすぎないよう控えめに
// 記録は filesDir/voice_learn.tsv (W TAB X TAB Y TAB 回数 / O TAB 種類 TAB 正解 TAB 聞いた TAB 回数)
import fs from '@ohos.file.fs';
import kkc from 'libkkc.so';
import { VoiceTree } from './VoiceTree';

export interface VoiceLearnSeg {
  s: number;
  e: number;
  top: string;
  text: string;
  picked: boolean;
  learned: boolean;
}

export class VoiceLearn {
  static readonly WORD_MIN: number = 2;
  static readonly OP_MIN: number = 3;
  static readonly OP_STEP: number = 100;
  static readonly OP_MAX: number = 500;

  private file: string;
  private words: Map<string, number> = new Map<string, number>();
  private ops: Map<string, number> = new Map<string, number>();
  enabled: boolean = false;

  constructor(filesDir: string) {
    this.file = filesDir + '/voice_learn.tsv';
  }

  /** 設定と記録を読み直して、聞き間違いの型のコストをエンジンに当てる (録音を始める前・部品を開いた後に呼ぶ) */
  reload(on: boolean): void {
    this.enabled = on;
    this.words.clear();
    this.ops.clear();
    if (on) {
      try {
        if (fs.accessSync(this.file)) {
          const text = fs.readTextSync(this.file);
          const lines = text.split('\n');
          for (const l of lines) {
            if (l.length === 0) { continue; }
            const f = l.split('\t');
            if (f.length === 4 && f[0] === 'W') {
              this.words.set(f[1] + '\u0001' + f[2], VoiceLearn.intOr(f[3], 0));
            } else if (f.length === 5 && f[0] === 'O') {
              this.ops.set(`${f[1]}\t${f[2]}\t${f[3]}`, VoiceLearn.intOr(f[4], 0));
            }
          }
        }
      } catch (e) {
        console.error('shuntiIME voiceLearn read error', JSON.stringify(e));
      }
    }
    this.applyOpBias();
  }

  reset(): void {
    try {
      if (fs.accessSync(this.file)) { fs.unlinkSync(this.file); }
    } catch (e) {
      console.error('shuntiIME voiceLearn reset error', JSON.stringify(e));
    }
    this.reload(this.enabled);
  }

  private static intOr(s: string, def: number): number {
    if (!/^-?\d+$/.test(s)) { return def; }
    const v = Number.parseInt(s, 10);
    return Number.isNaN(v) ? def : v;
  }

  private static opBias(n: number): number {
    const a = Math.abs(n);
    if (a < VoiceLearn.OP_MIN) { return 0; }
    const v = Math.min(VoiceLearn.OP_MAX, VoiceLearn.OP_STEP * (a - VoiceLearn.OP_MIN + 1));
    return n > 0 ? -v : v;
  }

  private applyOpBias(): void {
    let t = '';
    if (this.enabled) {
      this.ops.forEach((n: number, k: string) => {
        const b = VoiceLearn.opBias(n);
        if (b !== 0) { t += `${k}\t${b}\n`; }
      });
    }
    try {
      kkc.voiceOpBias(t);
    } catch (e) {
      console.error('shuntiIME voiceLearn opBias error', JSON.stringify(e));
    }
  }

  /** 認識の 1 位が top の区間で、覚えた語があれば返す (無ければ undefined) */
  pick(top: string, cands: string[]): string | undefined {
    if (!this.enabled) { return undefined; }
    let best = 0;
    let out: string | undefined = undefined;
    for (const c of cands) {
      const n = this.words.get(top + '\u0001' + c) ?? 0;
      if (n >= VoiceLearn.WORD_MIN && n > best) {
        best = n;
        out = c;
      }
    }
    return out;
  }

  private static wordOk(w: string): boolean {
    for (let i = 0; i < w.length; i++) {
      const ch = w[i];
      const c = w.charCodeAt(i);
      const inKanji = c >= 0x4E00 && c <= 0x9FFF;
      const inKana = c >= 0x30A0 && c <= 0x30FF;
      const isLetter = ch.toUpperCase() !== ch.toLowerCase();
      const isAlphaNum = (c >= 0x30 && c <= 0x39) || (c >= 0x41 && c <= 0x5A) || (c >= 0x61 && c <= 0x7A) ||
        (isLetter && c < 0x3000);
      if (inKanji || inKana || isAlphaNum || (c >= 0xFF10 && c <= 0xFF5A)) { return true; }
    }
    return false;
  }

  /** 送る時に、選び直した文節から学ぶ。segs = (始め, 終わり, 1 位, 送る表記, 選び直したか, 覚えた語を当てたか) */
  learn(tree: VoiceTree, segs: VoiceLearnSeg[]): void {
    if (!this.enabled) { return; }
    let changed = false;
    for (const sg of segs) {
      if (sg.s < 0) { continue; }
      if (sg.learned && sg.picked) {   // 覚えた語を当てた所を、別の候補に替えた: 当てた語を 1 回引く
        const keys: string[] = [];
        this.words.forEach((_n: number, k: string) => { keys.push(k); });
        for (const k of keys) {
          const i = k.indexOf('\u0001');
          if (i < 0) { continue; }
          const a = k.slice(0, i);
          const b = k.slice(i + 1);
          const cur = this.words.get(k) ?? 0;
          if (a === sg.top && b !== sg.text && cur > 0) {
            this.words.set(k, cur - 1);
            changed = true;
          }
        }
      }
      if (!sg.picked || sg.text === sg.top) { continue; }
      if (sg.e - sg.s >= 4 && VoiceLearn.wordOk(sg.top) && VoiceLearn.wordOk(sg.text)) {
        const key = sg.top + '\u0001' + sg.text;
        this.words.set(key, (this.words.get(key) ?? 0) + 1);
        changed = true;
      }
      const c = tree.opsOf(sg.s, sg.e, sg.text);
      const t = tree.opsOf(sg.s, sg.e, sg.top);
      for (const o of [c[0], c[1]]) {
        if (o >= 0) {
          const n = this.opName(o);
          if (n.length > 0) {
            this.ops.set(n, (this.ops.get(n) ?? 0) + 1);
            changed = true;
          }
        }
      }
      for (const o of [t[0], t[1]]) {
        if (o >= 0) {
          const n = this.opName(o);
          if (n.length > 0) {
            this.ops.set(n, (this.ops.get(n) ?? 0) - 1);
            changed = true;
          }
        }
      }
    }
    if (!changed) { return; }
    this.applyOpBias();
    let out = '';
    this.words.forEach((n: number, k: string) => {
      if (n === 0) { return; }
      const i = k.indexOf('\u0001');
      if (i < 0) { return; }
      out += `W\t${k.slice(0, i)}\t${k.slice(i + 1)}\t${n}\n`;
    });
    this.ops.forEach((n: number, k: string) => {
      if (n !== 0) { out += `O\t${k}\t${n}\n`; }
    });
    try {
      const file = fs.openSync(this.file, fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
      fs.writeSync(file.fd, out);
      fs.closeSync(file);
    } catch (e) {
      console.error('shuntiIME voiceLearn write error', JSON.stringify(e));
    }
  }

  private opName(o: number): string {
    try {
      return kkc.voiceOpName(o);
    } catch (_e) {
      return '';
    }
  }
}
