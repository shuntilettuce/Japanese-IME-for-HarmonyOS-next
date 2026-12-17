// 声の入力の文節ツリー (2026-12-09)。Windows の声の窓 (voice_heard_core.h の Tree)・Android 版と同じ形。
// 位置は聞いた音素の位置。span = 区間ごとの候補 (よい順)、suf = その区間のエッジから最後までの最良のコスト、sufText = そのエッジの表記
export class VoiceTree {
  n: number;
  private span: Map<string, string[]>;
  private ops: Map<string, number[][]>;   // 候補ごとの聞き間違いの操作 (12/09 声の学習)
  private suf: Map<string, number>;
  private sufText: Map<string, string>;

  constructor(n: number, span: Map<string, string[]>, ops: Map<string, number[][]>, suf: Map<string, number>, sufText: Map<string, string>) {
    this.n = n;
    this.span = span;
    this.ops = ops;
    this.suf = suf;
    this.sufText = sufText;
  }

  private static key(s: number, e: number): string {
    return `${s},${e}`;
  }

  cands(s: number, e: number): string[] {
    return this.span.get(VoiceTree.key(s, e)) ?? [];
  }

  opsOf(s: number, e: number, text: string): number[] {
    const list = this.cands(s, e);
    const i = list.indexOf(text);
    if (i < 0) { return [-1, -1]; }
    const o = this.ops.get(VoiceTree.key(s, e));
    if (o === undefined || i >= o.length) { return [-1, -1]; }
    return o[i];
  }

  textOf(s: number, e: number): string {
    return this.sufText.get(VoiceTree.key(s, e)) ?? '';
  }

  /** 位置 p から最後までの最良の区切り。1 位の文の区切りは bestFrom(0) */
  bestFrom(start: number): number[][] {
    const out: number[][] = [];
    let p = start;
    while (p < this.n) {
      let be = -1;
      let bc = Number.MAX_VALUE;
      this.suf.forEach((c: number, k: string) => {
        const parts = k.split(',');
        if (parts.length < 2 || Number(parts[0]) !== p) { return; }
        const e = Number(parts[1]);
        if (c < bc || (c === bc && e > be)) {
          bc = c;
          be = e;
        }
      });
      if (be < 0) { break; }
      out.push([p, be]);
      p = be;
    }
    return out;
  }

  /** 位置 s から始まる候補のある区間の終わり (小さい順) */
  endsFrom(s: number): number[] {
    const out: number[] = [];
    this.span.forEach((_v: string[], k: string) => {
      const parts = k.split(',');
      if (parts.length >= 2 && Number(parts[0]) === s) { out.push(Number(parts[1])); }
    });
    out.sort((a: number, b: number) => a - b);
    return out;
  }

  private static intOr(s: string, def: number): number {
    if (!/^-?\d+$/.test(s)) { return def; }
    const v = Number.parseInt(s, 10);
    return Number.isNaN(v) ? def : v;
  }

  static parse(a: string[]): VoiceTree | undefined {
    if (a.length === 0) { return undefined; }
    const n = VoiceTree.intOr(a[0], Number.NaN);
    if (Number.isNaN(n)) { return undefined; }
    const span = new Map<string, string[]>();
    const ops = new Map<string, number[][]>();
    const suf = new Map<string, number>();
    const st = new Map<string, string>();
    for (let i = 1; i < a.length; i++) {
      const f = a[i].split('\t');
      if (f.length < 4) { continue; }
      const s = VoiceTree.intOr(f[0], Number.NaN);
      const e = VoiceTree.intOr(f[1], Number.NaN);
      if (Number.isNaN(s) || Number.isNaN(e)) { continue; }
      const k = VoiceTree.key(s, e);
      if (f[2].trim().length > 0) {
        const d = Number(f[2]);
        if (!Number.isNaN(d)) { suf.set(k, d); }
      }
      if (f[3].length > 0) { st.set(k, f[3]); }
      if (f.length > 4) {
        const c: string[] = [];
        const o: number[][] = [];
        for (let j = 4; j < f.length; j++) {
          const p = f[j].split('\u0001');
          c.push(p.length > 0 ? p[0] : '');
          o.push([
            p.length > 1 ? VoiceTree.intOr(p[1], -1) : -1,
            p.length > 2 ? VoiceTree.intOr(p[2], -1) : -1,
          ]);
        }
        span.set(k, c);
        ops.set(k, o);
      }
    }
    return new VoiceTree(n, span, ops, suf, st);
  }
}
