// 声の入力の画面 (2026-12-09)。声の入力をしている間はキーボードの場所に出す (Android 版 VoicePanel の移植)。
// - 録音中: 声に合わせて動くスペクトラムと、大きい「確定」(録音を止めて変換する)
// - 結果: Windows の声の窓と同じ文節ツリー。文節を押すと、その区間の候補と区切りの「短く」「長く」。
//   文節を選んでいない時は、ほかの文 (文全体の 2〜4 位)。大きい「確定」で今の文を入れる
import { InputHandler } from '../ime/KeyboardController';
import { VoiceTree } from '../ime/VoiceTree';
import { VoiceEngine, zeroVoiceLevels } from '../ime/VoiceEngine';
import { VoiceLearnSeg } from '../ime/VoiceLearn';
import { kbTheme } from './Theme';
import { JP_FONT_FAMILY } from './JpFont';

class VoiceSeg {
  s: number;
  e: number;
  text: string;
  top: string;
  picked: boolean;
  learned: boolean;

  constructor(s: number, e: number, text: string, top: string = text, picked: boolean = false, learned: boolean = false) {
    this.s = s;
    this.e = e;
    this.text = text;
    this.top = top;
    this.picked = picked;
    this.learned = learned;
  }

  copy(): VoiceSeg {
    return new VoiceSeg(this.s, this.e, this.text, this.top, this.picked, this.learned);
  }
}

@Component
export struct VoicePanel {
  @StorageLink('isDark') isDark: boolean = false;
  @StorageLink('voiceMode') @Watch('onModeChanged') voiceMode: string = 'recording';
  @StorageLink('voiceBusyLabel') busyLabel: string = '';
  @StorageLink('voiceSec') @Watch('onSecChanged') sec: number = 0;
  @StorageLink('voiceLevels') @Watch('onLevelsChanged') levels: number[] = [];
  @StorageLink('voiceResultSeq') @Watch('onResultChanged') resultSeq: number = 0;

  @State bars: number[] = zeroVoiceLevels();
  @State cands: string[] = [];
  @State segs: VoiceSeg[] = [];
  @State sel: number = -1;
  @State more: boolean = false;
  @State panelW: number = 360;
  @State panelH: number = 200;
  private tree: VoiceTree | undefined = undefined;

  aboutToAppear(): void {
    if (AppStorage.get<string>('voiceMode') === 'result') { this.loadResult(); }
  }

  private onModeChanged(): void {
    if (this.voiceMode === 'recording') {
      this.bars = zeroVoiceLevels();
    }
  }

  private onSecChanged(): void {
    if (this.sec === 0 && this.voiceMode === 'recording') { this.bars = zeroVoiceLevels(); }
  }

  private onLevelsChanged(): void {
    if (this.voiceMode !== 'recording') { return; }
    const lv = this.levels;
    const cur = this.bars;
    const next: number[] = [];
    for (let i = 0; i < VoiceEngine.BANDS; i++) {
      const v = i < lv.length ? lv[i] : 0;
      const c = i < cur.length ? cur[i] : 0;
      next.push(v > c ? c * 0.5 + v * 0.5 : c * 0.85 + v * 0.15);
    }
    this.bars = next;
  }

  private onResultChanged(): void {
    this.loadResult();
  }

  private loadResult(): void {
    const c = AppStorage.get<string[]>('voiceResultCands') ?? [];
    const lines = AppStorage.get<string[]>('voiceResultTree') ?? [];
    this.cands = c;
    this.tree = lines.length > 0 ? VoiceTree.parse(lines) : undefined;
    this.sel = -1;
    this.more = false;
    const filled = this.tree !== undefined ? this.fillFromInto([], 0) : undefined;
    let next: VoiceSeg[] = filled ?? [];
    const t = this.tree;
    if (t !== undefined && next.length > 0) {
      // 声の入力の学習 (設定でオフなら pick は undefined): 覚えた語で 1 位を置き換える
      const handler = InputHandler.getInstance();
      next = next.map((sg: VoiceSeg) => {
        const pick = handler.voiceLearnPick(sg.top, t.cands(sg.s, sg.e));
        if (pick !== undefined && pick !== sg.text) {
          return new VoiceSeg(sg.s, sg.e, pick, sg.top, sg.picked, true);
        }
        return sg;
      });
    }
    this.segs = next;
  }

  private sentence(): string {
    let s = '';
    for (const sg of this.segs) { s += sg.text; }
    return s;
  }

  /** 位置 p から最後までの最良の区切りを base の後ろに足す。最後まで届かなければ undefined (足さない) */
  private fillFromInto(base: VoiceSeg[], p: number): VoiceSeg[] | undefined {
    const t = this.tree;
    if (t === undefined) { return undefined; }
    const b = t.bestFrom(p);
    if (p < t.n && (b.length === 0 || b[b.length - 1][1] !== t.n)) { return undefined; }
    const out = base.slice();
    for (const se of b) {
      out.push(new VoiceSeg(se[0], se[1], t.textOf(se[0], se[1])));
    }
    return out;
  }

  private currentSeg(): VoiceSeg | undefined {
    if (this.sel < 0 || this.sel >= this.segs.length) { return undefined; }
    return this.segs[this.sel];
  }

  private currentText(): string {
    const sg = this.currentSeg();
    return sg !== undefined ? sg.text : '';
  }

  private candList(): string[] {
    const t = this.tree;
    const cur = this.currentSeg();
    if (t === undefined || cur === undefined) { return []; }
    return t.cands(cur.s, cur.e);
  }

  private candCount(): number {
    const n = this.candList().length;
    const cap = this.more ? 12 : 6;
    return Math.min(n, cap);
  }

  private shownCands(): string[] {
    return this.candList().slice(0, this.candCount());
  }

  private candWidth(): number {
    const avail = Math.max(120, this.panelW - 16);
    return (avail - 8) / 3;
  }

  private barMaxH(): number {
    return Math.max(4, (this.panelH - 64 - 8 - 8 - 28) / 2);
  }

  private confirmOk(): boolean {
    return this.voiceMode === 'recording' ||
      (this.voiceMode === 'result' && (this.segs.length > 0 || this.cands.length > 0));
  }

  private haptic(): void {
    InputHandler.getInstance().hapticTick();
  }

  private onSegTap(i: number): void {
    this.haptic();
    this.sel = this.sel === i ? -1 : i;
    this.more = false;
  }

  /** 選んでいる文節の区切りを動かす (dir = -1 短く・+1 長く)。後ろを最後まで並べられる一番近い終わりへ */
  private moveEnd(dir: number): void {
    const t = this.tree;
    const cur = this.currentSeg();
    if (t === undefined || cur === undefined) { return; }
    let ends = t.endsFrom(cur.s);
    if (dir < 0) { ends = ends.slice().reverse(); }
    for (const e of ends) {
      if ((dir < 0 && e >= cur.e) || (dir > 0 && e <= cur.e)) { continue; }
      const keep: VoiceSeg[] = this.segs.map((sg: VoiceSeg) => sg.copy());
      const base: VoiceSeg[] = keep.slice(0, this.sel);
      base.push(new VoiceSeg(cur.s, e, t.textOf(cur.s, e)));
      const filled = this.fillFromInto(base, e);
      if (filled !== undefined) {
        this.segs = filled;
        this.more = false;
        return;
      }
      this.segs = keep;
    }
  }

  private onCandTap(k: number): void {
    const list = this.candList();
    if (k < 0 || k >= list.length) { return; }
    this.haptic();
    const next: VoiceSeg[] = this.segs.map((sg: VoiceSeg, i: number) =>
      i === this.sel ? new VoiceSeg(sg.s, sg.e, list[k], sg.top, true, sg.learned) : sg);
    this.segs = next;
  }

  private onAltTap(s: string): void {
    this.haptic();
    InputHandler.getInstance().voiceCommit(s);
  }

  private onConfirm(): void {
    if (this.voiceMode === 'recording') {
      this.haptic();
      InputHandler.getInstance().voiceStop();
      return;
    }
    if (this.voiceMode !== 'result') { return; }
    const s = this.segs.length > 0 ? this.sentence() : (this.cands.length > 0 ? this.cands[0] : '');
    if (s.length === 0) { return; }
    this.haptic();
    const t = this.tree;
    if (t !== undefined && this.segs.length > 0) {
      const segs: VoiceLearnSeg[] = this.segs.map((sg: VoiceSeg) => {
        return {
          s: sg.s, e: sg.e, top: sg.top, text: sg.text, picked: sg.picked, learned: sg.learned,
        } as VoiceLearnSeg;
      });
      InputHandler.getInstance().voiceLearnSubmit(t, segs);
    }
    InputHandler.getInstance().voiceCommit(s);
  }

  private onCancel(): void {
    this.haptic();
    InputHandler.getInstance().voiceCancel();
  }

  @Builder ResultView() {
    Column() {
      if (this.segs.length === 0) {
        // ツリーが無い: 文の候補を縦に (押すと入れる)
        Column({ space: 4 }) {
          ForEach(this.cands, (s: string, i: number) => {
            Row() {
              Text(s)
                .fontFamily(JP_FONT_FAMILY)
                .fontSize(17)
                .fontColor(kbTheme(this.isDark).textPrimary)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .width('100%')
            .height(40)
            .padding({ left: 10, right: 10 })
            .alignItems(VerticalAlign.Center)
            .borderRadius(8)
            .backgroundColor(i === 0 ? kbTheme(this.isDark).accentSoft : kbTheme(this.isDark).keyBg)
            .onClick(() => { this.onAltTap(s); })
          }, (s: string, i: number) => `vc${i}-${s}`)
        }
        .width('100%')
      } else {
        // 文節 (折り返して並べる)
        Flex({ wrap: FlexWrap.Wrap, alignItems: ItemAlign.Start }) {
          ForEach(this.segs, (sg: VoiceSeg, i: number) => {
            Row() {
              Text(sg.text)
                .fontFamily(JP_FONT_FAMILY)
                .fontSize(19)
                .fontColor(i === this.sel ? kbTheme(this.isDark).onAccent : kbTheme(this.isDark).textPrimary)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .height(42)
            .padding({ left: 11, right: 11 })
            .margin({ right: 4, bottom: 4 })
            .constraintSize({ maxWidth: '100%' })
            .justifyContent(FlexAlign.Center)
            .alignItems(VerticalAlign.Center)
            .borderRadius(8)
            .backgroundColor(i === this.sel ? kbTheme(this.isDark).accent : kbTheme(this.isDark).keyBg)
            .onClick(() => { this.onSegTap(i); })
          }, (sg: VoiceSeg, i: number) => `seg${i}-${sg.text}-${this.sel}`)
        }
        .width('100%')

        if (this.currentSeg() !== undefined && this.tree !== undefined) {
          Row({ space: 4 }) {
            Row() {
              Text('短く')
                .fontFamily(JP_FONT_FAMILY)
                .fontSize(14)
                .fontColor(kbTheme(this.isDark).textPrimary)
            }
            .width(76)
            .height(32)
            .justifyContent(FlexAlign.Center)
            .alignItems(VerticalAlign.Center)
            .borderRadius(8)
            .backgroundColor(kbTheme(this.isDark).specialBg)
            .onClick(() => { this.haptic(); this.moveEnd(-1); })

            Row() {
              Text('長く')
                .fontFamily(JP_FONT_FAMILY)
                .fontSize(14)
                .fontColor(kbTheme(this.isDark).textPrimary)
            }
            .width(76)
            .height(32)
            .justifyContent(FlexAlign.Center)
            .alignItems(VerticalAlign.Center)
            .borderRadius(8)
            .backgroundColor(kbTheme(this.isDark).specialBg)
            .onClick(() => { this.haptic(); this.moveEnd(1); })

            if (!this.more && this.candList().length > 6) {
              Blank()
              Row() {
                Text('もっと')
                  .fontFamily(JP_FONT_FAMILY)
                  .fontSize(14)
                  .fontColor(kbTheme(this.isDark).textPrimary)
              }
              .width(76)
              .height(32)
              .justifyContent(FlexAlign.Center)
              .alignItems(VerticalAlign.Center)
              .borderRadius(8)
              .backgroundColor(kbTheme(this.isDark).specialBg)
              .onClick(() => { this.haptic(); this.more = true; })
            }
          }
          .width('100%')
          .margin({ top: 4, bottom: 6 })

          // 区間の候補 (3 列)
          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(this.shownCands(), (c: string, k: number) => {
              Row() {
                Text(c)
                  .fontFamily(JP_FONT_FAMILY)
                  .fontSize(16)
                  .fontColor(kbTheme(this.isDark).textPrimary)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              .width(this.candWidth())
              .height(38)
              .margin({ right: k % 3 === 2 ? 0 : 4, bottom: 4 })
              .justifyContent(FlexAlign.Center)
              .alignItems(VerticalAlign.Center)
              .borderRadius(8)
              .backgroundColor(c === this.currentText() ? kbTheme(this.isDark).accentSoft : kbTheme(this.isDark).keyBg)
              .onClick(() => { this.onCandTap(k); })
            }, (c: string, k: number) => `cc${k}-${c}-${this.currentText()}`)
          }
          .width('100%')
        } else if (this.cands.length > 1) {
          // ほかの文 (文全体の候補の 2 位から)
          Text('ほかの文')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(12)
            .fontColor(kbTheme(this.isDark).textSecondary)
            .width('100%')
            .margin({ top: 2, bottom: 4 })
          Column({ space: 4 }) {
            ForEach(this.cands.slice(1, Math.min(this.cands.length, 4)), (s: string, i: number) => {
              Row() {
                Text(s)
                  .fontFamily(JP_FONT_FAMILY)
                  .fontSize(15)
                  .fontColor(kbTheme(this.isDark).textPrimary)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
              }
              .width('100%')
              .height(36)
              .padding({ left: 10, right: 10 })
              .alignItems(VerticalAlign.Center)
              .borderRadius(8)
              .backgroundColor(kbTheme(this.isDark).keyBg)
              .onClick(() => { this.onAltTap(s); })
            }, (s: string, i: number) => `va${i}-${s}`)
          }
          .width('100%')
        }
      }
    }
    .width('100%')
    .layoutWeight(1)
    .padding({ left: 8, right: 8, top: 8 })
    .alignItems(HorizontalAlign.Start)
    .clip(true)
  }

  build() {
    Column() {
      if (this.voiceMode === 'recording') {
        // スペクトラム: 中央から上下に伸びる棒
        Column() {
          Text(`話してください  ${this.sec.toFixed(1)} 秒`)
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(13)
            .fontColor(kbTheme(this.isDark).textSecondary)
            .width('100%')
            .textAlign(TextAlign.Start)
          Row({ space: 3 }) {
            ForEach(this.bars, (lv: number, i: number) => {
              Row()
                .layoutWeight(1)
                .height(Math.max(2, lv * this.barMaxH()) * 2)
                .borderRadius(20)
                .backgroundColor(kbTheme(this.isDark).accent)
            }, (lv: number, i: number) => `bar${i}-${lv.toFixed(3)}`)
          }
          .width('100%')
          .layoutWeight(1)
          .alignItems(VerticalAlign.Center)
        }
        .width('100%')
        .layoutWeight(1)
        .padding({ left: 8, right: 8, top: 8 })
      } else if (this.voiceMode === 'busy') {
        Column() {
          Text(this.busyLabel)
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(18)
            .fontColor(kbTheme(this.isDark).textSecondary)
            .textAlign(TextAlign.Center)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        this.ResultView()
      }

      // 下の行: 取り消し (小) と確定 (大)
      Row({ space: 8 }) {
        Row() {
          Text('取り消し')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(16)
            .fontColor(kbTheme(this.isDark).textPrimary)
        }
        .layoutWeight(3)
        .height(56)
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .borderRadius(8)
        .backgroundColor(kbTheme(this.isDark).specialBg)
        .onClick(() => { this.onCancel(); })

        Row() {
          Text('確定')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(20)
            .fontColor(this.confirmOk() ? kbTheme(this.isDark).onAccent : kbTheme(this.isDark).textSecondary)
        }
        .layoutWeight(7)
        .height(56)
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .borderRadius(8)
        .backgroundColor(this.confirmOk() ? kbTheme(this.isDark).accent : kbTheme(this.isDark).specialBg)
        .onClick(() => { this.onConfirm(); })
      }
      .width('100%')
      .height(64)
      .padding({ left: 8, right: 8, bottom: 8 })
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .height('100%')
    .backgroundColor(kbTheme(this.isDark).panelBg)
    .onAreaChange((_old: Area, now: Area) => {
      const w = Number(now.width);
      const h = Number(now.height);
      if (w > 0) { this.panelW = w; }
      if (h > 0) { this.panelH = h; }
    })
  }
}
