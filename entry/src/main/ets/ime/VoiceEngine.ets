// 声の入力 (2026-12-09)。端末の中だけで認識する (ES4 の聞き取り + XS4L の変換、Windows の声の窓・Android 版と同じ部品)。
// 録音は 16 kHz・モノラル。押して話し、もう一度押すと認識する。最長 MAX_SEC 秒で自動で止まる。
// 初めて開くときは、普通の辞書から音素の辞書を作ってキャッシュに控えるので数十秒かかる (次からは読むだけ)
import { audio } from '@kit.AudioKit';
import fs from '@ohos.file.fs';
import kkc from 'libkkc.so';
import InputMethodExtensionContext from '@ohos.InputMethodExtensionContext';
import { VoiceTree } from './VoiceTree';

export enum VoiceState {
  IDLE,
  LOADING,
  RECORDING,
  BUSY,
}

export function voiceStateKey(s: VoiceState): string {
  if (s === VoiceState.LOADING) { return 'loading'; }
  if (s === VoiceState.RECORDING) { return 'recording'; }
  if (s === VoiceState.BUSY) { return 'busy'; }
  return 'idle';
}

export function zeroVoiceLevels(): number[] {
  const out: number[] = [];
  for (let i = 0; i < VoiceEngine.BANDS; i++) { out.push(0); }
  return out;
}

export class VoiceEngine {
  static readonly RATE: number = 16000;
  static readonly MAX_SEC: number = 20;
  static readonly BANDS: number = 28;

  state: VoiceState = VoiceState.IDLE;
  onChange: (() => void) | undefined = undefined;
  /** 認識の結果 (候補の文、1 位が先頭)。失敗・何も聞こえなければ空 */
  onResult: ((cands: string[]) => void) | undefined = undefined;
  lastMs: number = 0;
  /** 最後の認識の文節ツリー (onResult の前に入る。作れなかった時は undefined) */
  tree: VoiceTree | undefined = undefined;
  treeLines: string[] = [];
  /** 録音中の声の強さ (周波数の帯ごと 0〜1、[BANDS] 本) */
  onLevels: ((lv: number[], sec: number) => void) | undefined = undefined;

  private ctx: InputMethodExtensionContext;
  private opened: boolean = false;
  private preparing: boolean = false;
  private pendingDone: Array<() => void> = [];
  private recording: boolean = false;
  private gen: number = 0;
  private cap: audio.AudioCapturer | undefined = undefined;
  private pcm: Int16Array = new Int16Array(0);
  private n: number = 0;
  private spec: Spectrum = new Spectrum();

  constructor(ctx: InputMethodExtensionContext) {
    this.ctx = ctx;
  }

  /** 録音した長さ (秒) */
  get recordedSec(): number {
    return this.n / VoiceEngine.RATE;
  }

  private set(s: VoiceState): void {
    this.state = s;
    if (this.onChange !== undefined) { this.onChange(); }
  }

  /** 部品を開く (開いていれば何もしない)。初回は音素の辞書を作るので時間がかかる */
  prepare(done?: () => void): void {
    if (this.opened) {
      if (done !== undefined) { done(); }
      return;
    }
    if (done !== undefined) { this.pendingDone.push(done); }
    if (this.preparing) { return; }
    this.preparing = true;
    this.openNative().then((ok: boolean) => {
      this.opened = ok;
      this.preparing = false;
      const cbs = this.pendingDone;
      this.pendingDone = [];
      for (const cb of cbs) { cb(); }
    });
  }

  private async openNative(): Promise<boolean> {
    try {
      // 聞き間違いの表は native がファイルの道で読むので、rawfile からキャッシュに写す (Android 版と同じ)
      const hear = `${this.ctx.cacheDir}/voice_hear_ops.tsv`;
      const bytes = await this.ctx.resourceManager.getRawFileContent('voice_hear_ops.tsv');
      const buf = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength) as ArrayBuffer;
      const file = fs.openSync(hear, fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
      fs.writeSync(file.fd, buf);
      fs.closeSync(file);
      const r = await kkc.voiceOpenAsync(this.ctx.resourceManager, this.ctx.cacheDir, hear);
      console.info(`shuntiIME voice open result=${r}`);
      return r >= 0;
    } catch (e) {
      console.error('shuntiIME voice open error', JSON.stringify(e));
      return false;
    }
  }

  /** ボタンを押した: 止まっていれば録音を始め、録音中なら止めて認識する */
  toggle(): void {
    if (this.state === VoiceState.RECORDING) {
      this.stop();
      return;
    }
    if (this.state === VoiceState.IDLE) {
      if (!this.opened) {
        this.set(VoiceState.LOADING);
        const g = this.gen;
        this.prepare(() => {
          if (g !== this.gen) { return; }   // 準備中に閉じられた
          if (this.opened) {
            this.state = VoiceState.IDLE;
            this.start();
          } else {
            this.set(VoiceState.IDLE);
          }
        });
      } else {
        this.start();
      }
    }
  }

  // 録音を始める (音声入力のボタンを押した時だけ呼ぶ)
  private start(): void {
    const g = this.gen;
    this.pcm = new Int16Array(VoiceEngine.RATE * VoiceEngine.MAX_SEC);
    this.n = 0;
    this.recording = true;
    this.set(VoiceState.RECORDING);
    const options: audio.AudioCapturerOptions = {
      streamInfo: {
        samplingRate: audio.AudioSamplingRate.SAMPLE_RATE_16000,
        channels: audio.AudioChannel.CHANNEL_1,
        sampleFormat: audio.AudioSampleFormat.SAMPLE_FORMAT_S16LE,
        encodingType: audio.AudioEncodingType.ENCODING_TYPE_RAW,
      },
      capturerInfo: { source: audio.SourceType.SOURCE_TYPE_MIC, capturerFlags: 0 },
    };
    audio.createAudioCapturer(options).then((cap: audio.AudioCapturer) => {
      if (!this.recording || g !== this.gen) {
        cap.release().catch((_e: Error) => {});
        return;
      }
      this.cap = cap;
      cap.on('readData', (buf: ArrayBuffer) => {
        this.onData(buf);
      });
      cap.start().then(() => {
        if (!this.recording || g !== this.gen || this.cap !== cap) {
          this.stopCap(cap);
        }
      }).catch((e: Error) => {
        console.error('shuntiIME voice start error', JSON.stringify(e));
        this.failStart(cap, g);
      });
    }).catch((e: Error) => {
      console.error('shuntiIME voice create error', JSON.stringify(e));
      this.failStart(undefined, g);
    });
  }

  private onData(buf: ArrayBuffer): void {
    if (!this.recording) { return; }
    if (buf.byteLength < 2) { return; }
    const v = new Int16Array(buf, 0, Math.floor(buf.byteLength / 2));
    const room = this.pcm.length - this.n;
    if (room <= 0) { return; }
    const k = Math.min(v.length, room);
    this.pcm.set(v.subarray(0, k), this.n);
    this.n += k;
    const lv = this.spec.levels(this.pcm, this.n);
    if (this.onLevels !== undefined) { this.onLevels(lv, this.recordedSec); }
    if (this.n >= this.pcm.length) { this.stop(); }   // 最長の長さに届いた
  }

  private stopCap(cap: audio.AudioCapturer): void {
    try {
      cap.stop().then(() => {
        cap.release().catch((_e: Error) => {});
      }).catch((_e: Error) => {
        cap.release().catch((_e2: Error) => {});
      });
    } catch (_e) {
      try { cap.release().catch((_e2: Error) => {}); } catch (_e3) {}
    }
  }

  private failStart(cap: audio.AudioCapturer | undefined, g: number): void {
    if (g !== this.gen) { return; }   // 取り消した後の失敗は捨てる
    this.recording = false;
    this.cap = undefined;
    if (cap !== undefined) {
      try { cap.release().catch((_e: Error) => {}); } catch (_e2) {}
    }
    this.set(VoiceState.IDLE);
    if (this.onResult !== undefined) { this.onResult([]); }
  }

  private stop(): void {
    this.recording = false;
    const cap = this.cap;
    if (cap === undefined) {
      this.set(VoiceState.IDLE);
      return;
    }
    this.cap = undefined;
    this.stopCap(cap);
    this.set(VoiceState.BUSY);
    const g = this.gen;
    const len = this.n;
    const x = new Float32Array(len);
    for (let i = 0; i < len; i++) { x[i] = this.pcm[i] / 32768; }
    this.recognize(x, len, g);
  }

  private recognize(x: Float32Array, len: number, g: number): void {
    const t0 = Date.now();
    if (len < VoiceEngine.RATE / 4) {
      this.lastMs = Date.now() - t0;
      this.finishRecognize([], g);
      return;
    }
    const buf = x.buffer.slice(0, x.byteLength) as ArrayBuffer;
    kkc.voiceRecognizeAsync(buf).then((out: string[]) => {
      this.lastMs = Date.now() - t0;
      const cands = out.length > 2 ? out.slice(2).filter((s: string) => s.length > 0) : [];
      const lines = cands.length > 0 ? kkc.voiceTree() : [];
      const t = cands.length > 0 ? VoiceTree.parse(lines) : undefined;
      this.finishRecognize(cands, g, t, t !== undefined ? lines : []);
    }).catch((e: Error) => {
      console.error('shuntiIME voice recognize error', JSON.stringify(e));
      this.lastMs = Date.now() - t0;
      this.finishRecognize([], g);
    });
  }

  private finishRecognize(cands: string[], g: number, t?: VoiceTree, lines?: string[]): void {
    if (g !== this.gen) { return; }   // 取り消した後の結果は捨てる (知らせも出さない)
    this.state = VoiceState.IDLE;
    this.tree = t;
    this.treeLines = lines ?? [];
    if (this.onChange !== undefined) { this.onChange(); }
    if (this.onResult !== undefined) { this.onResult(cands); }
  }

  /** 録音を捨てて止める (キーボードを閉じた時) */
  cancel(): void {
    this.gen++;
    if (this.state === VoiceState.RECORDING) {
      this.recording = false;
      const cap = this.cap;
      this.cap = undefined;
      if (cap !== undefined) { this.stopCap(cap); }
      this.set(VoiceState.IDLE);
      return;
    }
    if (this.state === VoiceState.LOADING || this.state === VoiceState.BUSY) {
      this.recording = false;
      this.set(VoiceState.IDLE);
    }
  }
}

/** 録音の最後の 512 サンプル (32 ms) の FFT を、80 Hz〜7 kHz の対数の間隔の帯にまとめる */
class Spectrum {
  private readonly N: number = 512;
  private re: Float32Array = new Float32Array(512);
  private im: Float32Array = new Float32Array(512);
  private win: Float32Array = new Float32Array(512);
  private edges: number[] = [];
  private db: number[] = [];
  private floor: number = 0;      // 0 から始めて、最初の小さい値ですぐ下がる
  private peak: number = -100;

  constructor() {
    for (let i = 0; i < this.N; i++) {
      this.win[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / (this.N - 1));
    }
    for (let i = 0; i <= VoiceEngine.BANDS; i++) {
      const f = 80.0 * Math.pow(7000.0 / 80.0, i / VoiceEngine.BANDS);
      let e = Math.floor(f * this.N / VoiceEngine.RATE);
      if (e < 1) { e = 1; }
      if (e > this.N / 2) { e = this.N / 2; }
      this.edges.push(e);
    }
    for (let i = 0; i < VoiceEngine.BANDS; i++) { this.db.push(0); }
  }

  levels(pcm: Int16Array, n: number): number[] {
    const out = zeroVoiceLevels();
    if (n < this.N) { return out; }
    for (let i = 0; i < this.N; i++) {
      this.re[i] = (pcm[n - this.N + i] / 32768) * this.win[i];
      this.im[i] = 0;
    }
    this.fft();
    for (let b = 0; b < VoiceEngine.BANDS; b++) {
      const lo = this.edges[b];
      const hi = Math.max(this.edges[b + 1], lo + 1);
      let e = 0;
      for (let k = lo; k < hi; k++) {
        const v = this.re[k] * this.re[k] + this.im[k] * this.im[k];
        if (v > e) { e = v; }
      }
      this.db[b] = 10 * Math.log10(e + 1e-12);
    }
    // 12/09 デッドゾーンを自動で: 帯の中の値で、静かな時の底 (floor) と声の山 (peak) を追い、その間を 0〜1 にする。
    // 底は帯の平均の低い所で追う (1 本の帯の揺れで底が下がりすぎないように)。底から 12 dB は 0 (デッドゾーン)、
    // 幅は少なくとも 45 dB。山はゆっくり下げる (大声の後も棒が大きく動き続けないように)
    let hi = this.db[0];
    let sum = 0;
    for (let b = 0; b < VoiceEngine.BANDS; b++) {
      if (this.db[b] > hi) { hi = this.db[b]; }
      sum += this.db[b];
    }
    const avg = sum / VoiceEngine.BANDS;
    this.floor = avg < this.floor ? avg : this.floor + (avg - this.floor) * 0.005;
    this.peak = hi > this.peak ? hi : this.peak + (hi - this.peak) * 0.005;
    // 12/09 起動直後がほぼ無音 (端末によってはデジタルの 0 に近い) だと、底が下がりすぎて小さな雑音でも棒が振り切れた。
    // 底は -40 dB より下げない (小さい雑音の大きさ)。上も声の目安 (10 dB、0.1 の振幅の声で約 20 dB) より下げない
    const bottom = Math.max(this.floor, -40) + 12;
    const top = Math.max(this.peak, bottom + 45, 10);
    for (let b = 0; b < VoiceEngine.BANDS; b++) {
      const v = (this.db[b] - bottom) / (top - bottom);
      out[b] = v < 0 ? 0 : (v > 1 ? 1 : v);
    }
    return out;
  }

  private fft(): void {
    let j = 0;
    for (let i = 1; i < this.N; i++) {
      let bit = this.N >> 1;
      while ((j & bit) !== 0) {
        j ^= bit;
        bit >>= 1;
      }
      j ^= bit;
      if (i < j) {
        const t = this.re[i];
        this.re[i] = this.re[j];
        this.re[j] = t;
      }
    }
    let len = 2;
    while (len <= this.N) {
      const ang = -2 * Math.PI / len;
      for (let i = 0; i < this.N; i += len) {
        for (let k = 0; k < len / 2; k++) {
          const c = Math.cos(ang * k);
          const s = Math.sin(ang * k);
          const a = i + k;
          const b = a + len / 2;
          const tr = this.re[b] * c - this.im[b] * s;
          const ti = this.re[b] * s + this.im[b] * c;
          this.re[b] = this.re[a] - tr;
          this.im[b] = this.im[a] - ti;
          this.re[a] += tr;
          this.im[a] += ti;
        }
      }
      len = len << 1;
    }
  }
}
