import { InputHandler } from '../ime/KeyboardController';
import { kbTheme } from './Theme';
import { JP_FONT_FAMILY } from './JpFont';
import { promptAction } from '@kit.ArkUI';

// 声の入力のマイクのチップ (Android 版 KkcIme の候補バーの左端)。絵文字は使わず、ベクターのマイクの絵を描く。
// 録音中は「止める」、変換中は「変換中…」、読み込み中は「準備中…」の字に変わる
@Component
export struct VoiceChip {
  @StorageLink('isDark') isDark: boolean = false;
  @StorageLink('isLandscape') isLandscape: boolean = false;
  @StorageLink('voiceState') voiceState: string = 'idle';
  @Prop barHeightVp: number = 48;

  private chipHeightVp(): number {
    return Math.max(18, this.barHeightVp - 6);
  }

  private chipFontSize(): number {
    return Math.max(10, Math.min(16, this.chipHeightVp() * 0.42));
  }

  private label(): string {
    if (this.voiceState === 'recording') { return '止める'; }
    if (this.voiceState === 'busy') { return '変換中…'; }
    if (this.voiceState === 'loading') { return '準備中…'; }
    return '';
  }

  build() {
    Row() {
      if (this.label().length > 0) {
        Text(this.label())
          .fontFamily(JP_FONT_FAMILY)
          .fontSize(this.chipFontSize())
          .fontColor(kbTheme(this.isDark).accent)
      } else {
        SymbolGlyph($r('sys.symbol.mic'))
          .fontSize(Math.max(12, this.chipHeightVp() * 0.55))
          .fontColor([kbTheme(this.isDark).accent])
      }
    }
    .justifyContent(FlexAlign.Center)
    .alignItems(VerticalAlign.Center)
    .height(this.chipHeightVp())
    .padding({ left: this.isLandscape ? 10 : 14, right: this.isLandscape ? 10 : 14 })
    .borderRadius(this.chipHeightVp() / 2)
    .backgroundColor(kbTheme(this.isDark).candidateBg)
    .onClick(() => { InputHandler.getInstance().onMic(); })
  }
}

@Component
export struct CandidateBar {
  @Prop candidates: string[] = [];
  @Prop selectedIndex: number = 0;
  @Prop showExpand: boolean = false;
  // 呼び出し側 (KeyboardPage) が比率計算した実際のバー高さ (vp)。以前は
  // ここが isLandscape の2択固定 (34/22) だったため、外側のバーが比率で
  // 縮んだときにチップだけ元の固定サイズのままはみ出て潰れて見えた。
  // チップ・フォント・矢印ボタンをすべてこの値から逆算する。
  @Prop barHeightVp: number = 48;
  @StorageLink('isDark') isDark: boolean = false;
  @StorageLink('isLandscape') isLandscape: boolean = false;
  // まだ LEARN_THRESHOLD 未満の未知語(準候補)。通常候補と見分けが付くよう
  // 点線の縁取りだけ足す (UnknownWordLearner.quasiCandidates 参照)。
  @StorageLink('quasiCandidateSurfaces') quasiCandidateSurfaces: string[] = [];
  // 推し量った読みで覚えた候補。小さな点で示す (UnknownWordLearner.inferredFlags)。
  @StorageLink('inferredCandidateSurfaces') inferredCandidateSurfaces: string[] = [];
  // 提案 (打ち間違いの直し・日付・住所・絵文字…)。候補の帯の 1 位のすぐ後ろに、青枠で見分けられるようにして並べる
  // (ひらがなの帯の中に分けて出すのはやめた。ユーザー 2026-10-15)
  @StorageLink('suggestList') suggestList: string[] = [];
  @StorageLink('suggestKinds') suggestKinds: number[] = [];
  @StorageLink('suggestSplit') suggestSplit: number = -1;
  @StorageLink('suggestAfter') suggestAfter: number = -1;
  @StorageLink('typoTop') typoTop: string = '';   // 1 位にした打ち間違いの直し (“ ” で囲んで見せる)
  @StorageLink('suggestFrom') suggestFrom: string = '';
  // Which chip is showing its 削除 popup (-1 = none), and the text that chip
  // holds. Kept as state rather than passed into the popup builder because a
  // parameterised @Builder inside ForEach can capture a stale row -- the same
  // reason KeyboardView drives its one-handed hint popup from state.
  @State menuIndex: number = -1;
  @State menuCandidate: string = '';
  // 横スクロールの位置を入力ログに残すため (タップした候補がスクロールしないと
  // 見えない位置だったかの手がかり)。
  private scroller: Scroller = new Scroller();

  private closeMenu(): void {
    this.menuIndex = -1;
    this.menuCandidate = '';
  }

  private chipHeightVp(): number {
    return Math.max(18, this.barHeightVp - 6);
  }

  private chipFontSize(): number {
    return Math.max(10, Math.min(16, this.chipHeightVp() * 0.42));
  }

  @Builder DeleteMenu() {
    Row({ space: 6 }) {
      SymbolGlyph($r('sys.symbol.trash'))
        .fontSize(14)
        .fontColor([kbTheme(this.isDark).textPrimary])
      Text(`「${this.menuCandidate}」を候補から削除`)
        .fontFamily(JP_FONT_FAMILY)
        .fontSize(14)
        .fontWeight(FontWeight.Medium)
        .fontColor(kbTheme(this.isDark).textPrimary)
    }
    .padding({ left: 14, right: 14, top: 10, bottom: 10 })
    .onClick(() => {
      const removed = InputHandler.getInstance().suppressCandidate(this.menuIndex, this.menuCandidate);
      this.closeMenu();
      if (removed.length > 0) {
        promptAction.showToast({ message: `「${removed}」を候補から削除しました（アプリの「削除した候補」から元に戻せます）` });
      }
    })
  }

  private suggestInBar(): boolean {
    return this.suggestList.length > 0 && this.candidates.length > 0;
  }

  private frontSplit(): number {
    return this.suggestSplit < 0 ? this.suggestList.length : Math.min(this.suggestSplit, this.suggestList.length);
  }

  private hasExtraSuggs(): boolean {
    return this.suggestInBar() && this.frontSplit() < this.suggestList.length && this.suggestAfter > 0;
  }

  private extraAfterIndex(): number {
    return Math.min(Math.max(this.suggestAfter, 1), this.candidates.length);
  }

  private extraSuggs(): string[] {
    return this.suggestList.slice(this.frontSplit());
  }

  private frontSuggAt(index: number): string {
    const j = index - 2;
    return this.suggestInBar() && index >= 2 && j < this.frontSplit() ? (this.suggestList[j] ?? '') : '';
  }

  private extraSuggKey(index: number): string {
    return this.hasExtraSuggs() && index === this.extraAfterIndex() - 1 ? this.extraSuggs().join('\u0001') : '';
  }

  private isTypoSugg(i: number): boolean {
    return i < this.suggestKinds.length && this.suggestKinds[i] === 1;
  }

  private suggestLabel(t: string, i: number): string {
    const k = i < this.suggestKinds.length ? this.suggestKinds[i] : 0;
    if (k === 1) { return `${this.suggestFrom}→${t}`; }
    if (k === 6 && t.startsWith(this.suggestFrom)) { return t.slice(this.suggestFrom.length); }
    return t;
  }

  // 帯の地の色を透明にした形 (もっと出すボタンの左のぼかし用)
  private clearOf(c: ResourceColor): string {
    const t = String(c);
    return /^#[0-9A-Fa-f]{6}$/.test(t) ? '#00' + t.slice(1) : 'rgba(0,0,0,0)';
  }

  build() {
    Stack({ alignContent: Alignment.End }) {
      Scroll(this.scroller) {
        Row({ space: 6 }) {
          ForEach(this.candidates, (candidate: string, index: number) => {
            if (index >= 2 && index - 2 < this.frontSplit() && this.suggestInBar()) {
              // 提案: 候補と交互に 1 つずつ (1 位・2 位の後ろから)。ひと固めにすると惜しい 2 位以降が遠くなった (ユーザー 2026-10-14)。
              // 縁と字を強調色に (✦ は青枠で足りるので外した、2026-10-14)。押すとその提案で確定 (学習はしない)
              Row({ space: 3 }) {
                // 地味に (派手すぎると指摘、2026-10-14): 打ち間違いの直しは普通の字を “ ” で囲む、ほか (日付など) は強調色の字だけ
                Text(this.isTypoSugg(index - 2) ? `“${this.suggestList[index - 2]}”` : this.suggestLabel(this.suggestList[index - 2], index - 2))
                  .fontFamily(JP_FONT_FAMILY)
                  .fontSize(this.chipFontSize())
                  .fontColor(kbTheme(this.isDark).textPrimary)   // 字は普通の候補と同じ、青枠だけで提案と分かる (2026-10-14)
              }
              .justifyContent(FlexAlign.Center)
              .alignItems(VerticalAlign.Center)
              .height(this.chipHeightVp())
              .padding({ left: this.isLandscape ? 10 : 18, right: this.isLandscape ? 10 : 18 })
              .backgroundColor(kbTheme(this.isDark).candidateBg)   // 地も普通の候補と同じ (2026-10-14)
              // 枠は残す (消すと余計に浮いた。ユーザー 2026-10-14)
              .borderRadius(this.chipHeightVp() / 2)
              .border({ width: 1, color: kbTheme(this.isDark).accent })
              .onClick(() => { InputHandler.getInstance().commitSuggestion(index - 2); })
            }
            Row({ space: 4 }) {
              if (this.inferredCandidateSurfaces.includes(candidate)) {
                Circle({ width: 4, height: 4 })
                  .fill(index === this.selectedIndex ? kbTheme(this.isDark).onAccent : kbTheme(this.isDark).accent)
              }
              Text(this.typoTop.length > 0 && candidate === this.typoTop ? `“${candidate}”` : candidate)
                .fontFamily(JP_FONT_FAMILY)
                .fontSize(this.chipFontSize())
                .fontColor(index === this.selectedIndex ? kbTheme(this.isDark).onAccent : kbTheme(this.isDark).textPrimary)
            }
            .justifyContent(FlexAlign.Center)
            .alignItems(VerticalAlign.Center)
            .height(this.chipHeightVp())
            .padding({ left: this.isLandscape ? 10 : 18, right: this.isLandscape ? 10 : 18 })
            .borderRadius(this.chipHeightVp() / 2)
            .backgroundColor(index === this.selectedIndex ? kbTheme(this.isDark).accent : kbTheme(this.isDark).candidateBg)
            .border(this.quasiCandidateSurfaces.includes(candidate) ? {
              width: 1, color: kbTheme(this.isDark).textSecondary, style: BorderStyle.Dotted,
            } : { width: 0 })
            .bindPopup(this.menuIndex === index, {
              builder: this.DeleteMenu,
              placement: Placement.Top,
              enableArrow: true,
              popupColor: kbTheme(this.isDark).cardBg,
              backgroundBlurStyle: BlurStyle.NONE,
              radius: 20,
              // Masked: deleting is destructive enough to deserve a deliberate
              // second tap, and tapping the mask dismisses without deleting.
              mask: true,
              onStateChange: (e: PopupStateChangeParam) => {
                if (!e.isVisible && this.menuIndex === index) {
                  // 削除を押した場合は先に closeMenu 済みで menuIndex が -1 になって
                  // いるので、ここに来るのは削除せずに閉じたときだけ。
                  InputHandler.getInstance().noteCandidateMenu('cancel', index);
                  this.closeMenu();
                }
              },
            })
            // Long-press to offer deletion; a plain tap still commits via
            // onClick below, the same tap/hold split the space and shift keys use.
            .gesture(
              LongPressGesture({ duration: 400 })
                .onAction(() => {
                  this.menuCandidate = candidate;
                  this.menuIndex = index;
                  InputHandler.getInstance().noteCandidateMenu('open', index);
                })
            )
            .onClick(() => {
              InputHandler.getInstance().commitCandidate(index);
            })
            if (this.hasExtraSuggs() && index === this.extraAfterIndex() - 1) {
              Row({ space: 6 }) {
                ForEach(this.extraSuggs(), (t: string, k: number) => {
                  Row({ space: 3 }) {
                    Text(this.isTypoSugg(this.frontSplit() + k) ? `“${t}”` : this.suggestLabel(t, this.frontSplit() + k))
                      .fontFamily(JP_FONT_FAMILY)
                      .fontSize(this.chipFontSize())
                      .fontColor(kbTheme(this.isDark).textPrimary)
                  }
                  .justifyContent(FlexAlign.Center)
                  .alignItems(VerticalAlign.Center)
                  .height(this.chipHeightVp())
                  .padding({ left: this.isLandscape ? 10 : 18, right: this.isLandscape ? 10 : 18 })
                  .backgroundColor(kbTheme(this.isDark).candidateBg)
                  .borderRadius(this.chipHeightVp() / 2)
                  .border({ width: 1, color: kbTheme(this.isDark).accent })
                  .onClick(() => { InputHandler.getInstance().commitSuggestion(this.frontSplit() + k); })
                }, (t: string, k: number) => `${this.frontSplit() + k}-${t}`)
              }
            }
          }, (candidate: string, index: number) => `${index}-${candidate}-${candidate === this.typoTop ? 'T' : ''}-${this.frontSuggAt(index)}-${this.extraSuggKey(index)}`)
        }
        .padding({ left: 4, right: 4 })
      }
      .scrollable(ScrollDirection.Horizontal)
      .onScrollStop(() => {
        InputHandler.getInstance().noteCandidateScroll(this.scroller.currentOffset().xOffset);
      })
      .scrollBar(BarState.Off)
      .width('100%')
      .height(this.barHeightVp)
      // もっと出すボタンの下に隠れる分、右に余白 (最後の候補もボタンの左まで送れる)
      .padding({ right: this.showExpand && this.candidates.length > 0 ? this.chipHeightVp() + 20 : 0 })

      if (this.showExpand && this.candidates.length > 0) {
        // 自前の「▼」ではなく HarmonyOS Symbol を使う (PR #58)。高さと
        // グリフサイズは固定値ではなく実際のバー高さから逆算する。
        // 候補の上に重ねて、左をぼかして帯に溶け込ませる (ボタンの所で候補がぷつっと切れて見えた。ユーザー 2026-10-14)
        Row() {
        Row() {
          SymbolGlyph($r('sys.symbol.chevron_down'))
            .fontSize(Math.max(9, Math.min(14, this.chipHeightVp() * 0.36)))
            .fontColor([kbTheme(this.isDark).textSecondary])
        }
        // 候補の札と同じ丸い札にして帯に馴染ませる (四角い濃い地で浮いていた。ユーザー 2026-10-14)
        .width(this.chipHeightVp())
        .height(this.chipHeightVp())
        .margin({ left: 2, right: 6 })
        .borderRadius(this.chipHeightVp() / 2)
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .backgroundColor(kbTheme(this.isDark).candidateBg)
          .onClick(() => {
            InputHandler.getInstance().noteCandidateListToggle(true);
            AppStorage.setOrCreate('candidateExpanded', true);
          })
        }
        .height(this.barHeightVp)
        .padding({ left: 18 })
        .justifyContent(FlexAlign.End)
        .alignItems(VerticalAlign.Center)
        .linearGradient({
          angle: 90,
          colors: [[this.clearOf(kbTheme(this.isDark).previewBg), 0.0], [kbTheme(this.isDark).previewBg, 0.45]],
        })
        .hitTestBehavior(HitTestMode.Transparent)
      }
    }
    .width('100%')
    .height(this.barHeightVp)
    .backgroundColor(kbTheme(this.isDark).previewBg)
  }
}
