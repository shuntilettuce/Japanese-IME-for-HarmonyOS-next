// HarmonyOS 版の入力の決まり (ime/KeyboardController.ets の InputHandler) を、実機なしの Node で動かす試験。
//
//   node --experimental-transform-types tools/test_hmos_ime.mjs
//
// ArkTS のファイルを .ts として一時フォルダに写し、端末の機能 (@ohos.*・libkkc.so) は何もしない代わりに差し替える。
// 変換の結果は試験ごとに決めた表から返す (モデルの良し悪しは見ない。候補の並べ方・選び方・確定だけを見る)。
import { readFileSync, writeFileSync, mkdtempSync, readdirSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { tmpdir } from 'node:os';
import { fileURLToPath, pathToFileURL } from 'node:url';
import assert from 'node:assert/strict';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const src = join(root, 'entry/src/main/ets/ime');
const tmp = mkdtempSync(join(tmpdir(), 'shunti-hmos-'));
const stubNames = new Set(['DEBUG']);
for (const f of readdirSync(src).filter((n) => n.endsWith('.ets'))) {
  let s = readFileSync(join(src, f), 'utf8');
  s = s.replace(/^import ([^;]*?) from '([^']+)';/gm, (_all, what, from) => {
    if (from.startsWith('./')) return `import ${what} from '${from}.ts';`;
    for (const n of (/\{([^}]*)\}/.exec(what)?.[1] ?? '').split(',')) if (n.trim()) stubNames.add(n.trim());
    return `import ${what} from './stub.mjs';`;
  });
  s = s.replace(/const enum/g, 'enum');
  // 型だけの名前も普通の import で読まれるので、値として空の物を出しておく
  for (const m of [...s.matchAll(/^export (?:interface|type) (\w+)/gm)]) s += `\nexport const ${m[1]} = undefined;`;
  writeFileSync(join(tmp, f.replace('.ets', '.ts')), s);
}
stubNames.delete('DEBUG');
writeFileSync(join(tmp, 'stub.mjs'), `const p = new Proxy(function () {}, {
  get: (_t, k) => k === 'then' || k === 'DEBUG' ? undefined : k === Symbol.toPrimitive ? () => '' : p, apply: () => p, construct: () => p });
export default p;
${[...stubNames].map((n) => `export const ${n} = p;`).join('\n')}`);

const store = new Map();
globalThis.AppStorage = {
  get: (k) => store.get(k), has: (k) => store.has(k), set: (k, v) => store.set(k, v), setOrCreate: (k, v) => { store.set(k, v); },
};
const load = (n) => import(pathToFileURL(join(tmp, `${n}.ts`)).href);
const { InputHandler } = await load('KeyboardController');
const { AiConverter } = await load('AiConverter');
const { SuppressedCandidates } = await load('SuppressedCandidates');
const { KanaKanjiConverter } = await load('KanaKanjiConverter');
const { DateTimePredictor } = await load('DateTimePredictor');

// words: 読み -> { cands: 候補, ends: 語の読みの終わり, lens: 語の表記の長さ }
function begin(words, live = false) {
  store.clear();
  store.set('inputMode', 'HIRAGANA');
  store.set('liveDisplay', live);
  SuppressedCandidates.clear();
  KanaKanjiConverter.setLearned({});   // 前の試験の確定で覚えた物を残さない
  KanaKanjiConverter.setLearnedCtx({});
  AiConverter.isReady = () => true;
  AiConverter.candidates = (_ctx, r) => words[r]?.cands ?? [r];
  AiConverter.convertNow = (_ctx, r) => ({ cands: words[r]?.cands ?? [r], ends: words[r]?.ends ?? [], lens: words[r]?.lens ?? [], sugg: [], suggKinds: [] });
  AiConverter.complete = () => [];
  AiConverter.changedWords = () => undefined;
  AiConverter.pathPos = () => [];
  AiConverter.hasWord = () => false;
  AiConverter.canProduce = () => true;
  AiConverter.takeAfterEmoji = () => [];
  const h = new InputHandler();
  h.refreshClipboardPreview = () => {};
  let out = '';
  h.insertText = (t) => { out += t; };
  return {
    h, text: () => out, cands: () => store.get('candidates'), shown: () => (store.get('bunsetsuTexts') ?? []).join(''),
    type: (s) => { for (const c of s) h.handleDirectKana(c); },
  };
}

const tests = {
  '入力中の確定で、打っていない決まり文句の続きを付けない': () => {
    const words = { おつかれさま: { cands: ['お疲れ様', 'お疲れさま'] } };
    const a = begin(words);
    a.type('おつかれさま');
    assert.equal(a.cands()[0], 'お疲れ様でした');   // 予測としては先頭に出る
    a.h.commitTopWithPending();                     // 続けて絵文字・記号を押した
    assert.equal(a.text(), 'お疲れ様');
    const b = begin(words, true);                   // ライブ変換
    b.type('おつかれさま');
    assert.equal(store.get('liveTopText'), 'お疲れ様');
    b.h.handleEnterKey();
    assert.equal(b.text(), 'お疲れ様');
    const c = begin(words);
    c.type('おつかれさま');
    c.h.commitCandidate(0);                         // 押して選べば決まり文句で確定
    assert.equal(c.text(), 'お疲れ様でした');
  },
  '削除した候補が、次に文節に分けたときに戻らない': () => {
    const words = {
      はしをわたる: { cands: ['橋を渡る'], ends: [3, 6], lens: [2, 2] },
      はしを: { cands: ['橋を', '端を', '箸を'] }, わたる: { cands: ['渡る', '亘る'] },
    };
    const a = begin(words);
    SuppressedCandidates.suppress('はしを', '橋を');
    a.type('はしをわたる');
    a.h.handleSpaceKey();
    assert.equal(a.shown(), '端を渡る');
    a.h.handleEnterKey();
    assert.equal(a.text(), '端を渡る');
  },
  '文節の候補で、日付の形は決めた順に、ほかの表記と 1 つおきに並ぶ': () => {
    const words = { きょうの: { cands: ['今日の', '京の', '教の', '強の', '響の'], ends: [3, 4], lens: [2, 1] } };
    const a = begin(words);
    a.type('きょうの');
    a.h.handleSpaceKey();
    const dates = DateTimePredictor.predict('きょう', new Date()).map((d) => `${d}の`);
    const shown = a.cands();
    assert.equal(shown[0], '今日の');
    assert.equal(shown[1], '京の');
    assert.deepEqual(shown.filter((c) => dates.includes(c)), dates);
  },
};

let bad = 0;
for (const [name, run] of Object.entries(tests)) {
  try { run(); console.log(`ok   ${name}`); } catch (e) { bad++; console.log(`FAIL ${name}\n     ${e.message.split('\n').slice(0, 8).join('\n     ')}`); }
}
console.log(bad ? `${bad} failed` : 'all ok');
process.exit(bad ? 1 : 0);
