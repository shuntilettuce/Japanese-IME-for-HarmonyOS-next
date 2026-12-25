// 辞書の長い複合語 (自然言語処理・日本語入力システム) を、辞書の語の組み合わせで文節に分ける (ユーザー 2026-12-25)。
// PC 版 Composer::split_compounds・Android 版 BunsetsuExtras.splitCompound と同じ決まり:
// 表記はそのまま (つないだ表記が元と同じ分け方だけ)。対象は表記が漢字・カタカナだけで読みが 4 字以上の語。
// 欠片の表記はどれも 2 字以上、カタカナの続きの途中では切らない。その中で欠片が多いほどよい。分けられなければ undefined

export type HasWordFn = (reading: string, surface: string) => boolean;

function isKata(c: string): boolean {
  return (c >= 'ァ' && c <= 'ヺ') || c === 'ー';
}

function isKanji(c: string): boolean {
  return (c >= '\u4E00' && c <= '\u9FFF') || (c >= '\u3400' && c <= '\u4DBF');
}

export function splitCompound(reading: string, surface: string, hasWord: HasWordFn): [string, string][] | undefined {
  const rn = reading.length;
  const sn = surface.length;
  if (rn < 4 || rn > 24 || sn < 2 || sn > 16) {
    return undefined;
  }
  for (let k = 0; k < sn; k++) {
    if (!isKanji(surface[k]) && !isKata(surface[k])) {
      return undefined;
    }
  }
  const INF = 1 << 20;
  const best: number[][] = [];
  const fromI: number[][] = [];
  const fromJ: number[][] = [];
  for (let i = 0; i <= rn; i++) {
    best.push(new Array<number>(sn + 1).fill(INF));
    fromI.push(new Array<number>(sn + 1).fill(-1));
    fromJ.push(new Array<number>(sn + 1).fill(-1));
  }
  best[0][0] = 0;
  for (let i = 0; i < rn; i++) {
    for (let j = 0; j < sn; j++) {
      if (best[i][j] >= INF) {
        continue;
      }
      for (let i2 = i + 1; i2 <= Math.min(rn, i + 8); i2++) {
        for (let j2 = j + 2; j2 <= Math.min(sn, j + 6); j2++) {
          if (i === 0 && i2 === rn && j2 === sn) {
            continue;   // 分けない形 (元の語) は数えない
          }
          if (j2 < sn && isKata(surface[j2 - 1]) && isKata(surface[j2])) {
            continue;
          }
          if (!hasWord(reading.slice(i, i2), surface.slice(j, j2))) {
            continue;
          }
          const v = best[i][j] - 1;
          if (v < best[i2][j2]) {
            best[i2][j2] = v;
            fromI[i2][j2] = i;
            fromJ[i2][j2] = j;
          }
        }
      }
    }
  }
  if (best[rn][sn] >= INF) {
    return undefined;
  }
  const parts: [string, string][] = [];
  let i = rn;
  let j = sn;
  while (i > 0) {
    const fi = fromI[i][j];
    const fj = fromJ[i][j];
    parts.push([reading.slice(fi, i), surface.slice(fj, j)]);
    i = fi;
    j = fj;
  }
  parts.reverse();
  return parts;
}
