import { InputHandler } from '../ime/KeyboardController';
import { inferredNotice } from '../ime/UnknownWordLearner';
import { kbTheme } from './Theme';
import { JP_FONT_FAMILY } from './JpFont';

// 新語追加の確認。推し量った読みで覚える前に、読みと表記を確かめる。
// 候補バーの行に、見出し・本文・キャンセル/追加/編集を並べる。編集は
// 既存のユーザー辞書の編集欄 (DictEditBar) に読みと表記を入れて開く。
@Component
export struct NewWordConfirmBar {
  @StorageLink('pendingInferredActive') active: boolean = false;
  @StorageLink('pendingInferredReading') reading: string = '';
  @StorageLink('pendingInferredSurface') surface: string = '';
  @StorageLink('isDark') isDark: boolean = false;
  @StorageLink('isLandscape') isLandscape: boolean = false;
  @StorageLink('keyboardContentVp') contentVp: number = 360;
  @Prop barHeightVp: number = 48;

  private chipHeightVp(): number {
    return Math.max(18, this.barHeightVp - 6);
  }

  private chipFontSize(): number {
    return Math.max(10, Math.min(15, this.chipHeightVp() * 0.40));
  }

  private body(): string {
    return inferredNotice(this.surface, this.reading);
  }

  build() {
    Scroll() {
      Row({ space: 6 }) {
        Row() {
          Text('新語追加')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(Math.max(10, this.chipFontSize() - 2))
            .fontColor(kbTheme(this.isDark).accent)
            .maxLines(1)
        }
        .height(this.chipHeightVp())
        .padding({ left: this.isLandscape ? 6 : 10, right: 2 })
        .alignItems(VerticalAlign.Center)

        Row() {
          Text(this.body())
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(Math.max(10, this.chipFontSize() - 1))
            .fontColor(kbTheme(this.isDark).textPrimary)
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Clip })
            .constraintSize({ maxWidth: Math.max(160, this.contentVp * 0.8) })
        }
        .height(this.chipHeightVp())
        .padding({ left: 4, right: 4 })
        .alignItems(VerticalAlign.Center)

        Row() {
          Text('キャンセル')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(this.chipFontSize())
            .fontColor(kbTheme(this.isDark).textPrimary)
        }
        .height(this.chipHeightVp())
        .padding({ left: this.isLandscape ? 8 : 12, right: this.isLandscape ? 8 : 12 })
        .backgroundColor(kbTheme(this.isDark).candidateBg)
        .borderRadius(this.chipHeightVp() / 2)
        .border({ width: 1, color: kbTheme(this.isDark).textSecondary })
        .alignItems(VerticalAlign.Center)
        .onClick(() => { InputHandler.getInstance().cancelPendingInferred(); })

        Row() {
          Text('追加')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(this.chipFontSize())
            .fontColor(kbTheme(this.isDark).onAccent)
        }
        .height(this.chipHeightVp())
        .padding({ left: this.isLandscape ? 8 : 12, right: this.isLandscape ? 8 : 12 })
        .backgroundColor(kbTheme(this.isDark).accent)
        .borderRadius(this.chipHeightVp() / 2)
        .alignItems(VerticalAlign.Center)
        .onClick(() => { InputHandler.getInstance().confirmPendingInferred(); })

        Row() {
          Text('編集')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(this.chipFontSize())
            .fontColor(kbTheme(this.isDark).accent)
        }
        .height(this.chipHeightVp())
        .padding({ left: this.isLandscape ? 8 : 12, right: this.isLandscape ? 8 : 12 })
        .backgroundColor(kbTheme(this.isDark).candidateBg)
        .borderRadius(this.chipHeightVp() / 2)
        .border({ width: 1, color: kbTheme(this.isDark).accent })
        .alignItems(VerticalAlign.Center)
        .onClick(() => { InputHandler.getInstance().beginPendingInferredEdit(); })
      }
      .padding({ left: 4, right: 4 })
      .alignItems(VerticalAlign.Center)
    }
    .scrollable(ScrollDirection.Horizontal)
    .scrollBar(BarState.Off)
    .width('100%')
    .height(this.barHeightVp)
    .backgroundColor(kbTheme(this.isDark).previewBg)
  }
}
