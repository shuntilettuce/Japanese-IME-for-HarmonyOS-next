import { InputHandler } from '../ime/KeyboardController';
import { kbTheme } from './Theme';
import { JP_FONT_FAMILY } from './JpFont';
import { promptAction } from '@kit.ArkUI';

// 「削除した候補」に手で足す欄。
// 設定パネルの中には入力欄を置けない (設定パネルはキーボードの代わりに全面を
// 占有するため) ので、辞書の登録欄 (DictEditBar) と同じく候補バーの位置に
// 出し、下のキーボードで打つ。打った文字は InputHandler.insertText 側の
// 差し替えでこの欄へ入る。
//
// 値は共通の @Builder にまとめず、直接 this.suppressEditReading /
// this.suppressEditWord を読む (DictEditBar 冒頭の注意書きと同じ)。
@Component
export struct SuppressedAddBar {
  @StorageLink('isDark') isDark: boolean = false;
  @StorageLink('suppressEditReading') suppressEditReading: string = '';
  @StorageLink('suppressEditWord') suppressEditWord: string = '';
  // いまどちらの欄に打鍵が入るか ('supRead' | 'supWord' | '')。
  @StorageLink('dictCaptureTarget') dictCaptureTarget: string = '';
  @StorageLink('composingText') composingText: string = '';
  @StorageLink('pendingRomaji') pendingRomaji: string = '';
  @State errorText: string = '';

  // 欄に出す文字。選択中は入力途中の文字も続けて見せる。
  private shownReading(): string {
    const v = this.dictCaptureTarget === 'supRead'
      ? this.suppressEditReading + this.composingText + this.pendingRomaji
      : this.suppressEditReading;
    return v.length > 0 ? v : '読み (空けるとすべての読み)';
  }

  private shownWord(): string {
    const v = this.dictCaptureTarget === 'supWord'
      ? this.suppressEditWord + this.composingText + this.pendingRomaji
      : this.suppressEditWord;
    return v.length > 0 ? v : '出さない表記';
  }

  build() {
    Column({ space: 4 }) {
      Row({ space: 6 }) {
        Column({ space: 2 }) {
          Text('読み')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(10)
            .fontColor(kbTheme(this.isDark).textSecondary)
            .width('100%')
          Row() {
            Text(this.shownReading())
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(14)
              .fontColor(this.suppressEditReading.length > 0
                ? kbTheme(this.isDark).textPrimary
                : kbTheme(this.isDark).textSecondary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          }
          .width('100%')
          .height(34)
          .padding({ left: 8, right: 8 })
          .alignItems(VerticalAlign.Center)
          .backgroundColor(kbTheme(this.isDark).keyBg)
          .borderRadius(8)
          .border({
            width: this.dictCaptureTarget === 'supRead' ? 2 : 0,
            color: kbTheme(this.isDark).accent,
          })
          .onClick(() => { InputHandler.getInstance().startCapture('supRead'); })
        }
        .layoutWeight(1)

        Column({ space: 2 }) {
          Text('出さない表記')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(10)
            .fontColor(kbTheme(this.isDark).textSecondary)
            .width('100%')
          Row() {
            Text(this.shownWord())
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(14)
              .fontColor(this.suppressEditWord.length > 0
                ? kbTheme(this.isDark).textPrimary
                : kbTheme(this.isDark).textSecondary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          }
          .width('100%')
          .height(34)
          .padding({ left: 8, right: 8 })
          .alignItems(VerticalAlign.Center)
          .backgroundColor(kbTheme(this.isDark).keyBg)
          .borderRadius(8)
          .border({
            width: this.dictCaptureTarget === 'supWord' ? 2 : 0,
            color: kbTheme(this.isDark).accent,
          })
          .onClick(() => { InputHandler.getInstance().startCapture('supWord'); })
        }
        .layoutWeight(1)

        Row() {
          SymbolGlyph($r('sys.symbol.delete_left'))
            .fontSize(14)
            .fontColor([kbTheme(this.isDark).textSecondary])
        }
        .width(34)
        .height(34)
        .justifyContent(FlexAlign.Center)
        .alignItems(VerticalAlign.Center)
        .backgroundColor(kbTheme(this.isDark).funcBg)
        .borderRadius(8)
        .onClick(() => { InputHandler.getInstance().clearSuppressedEdit(); })

        Text('足す')
          .fontFamily(JP_FONT_FAMILY)
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .height(34)
          .textAlign(TextAlign.Center)
          .fontColor(kbTheme(this.isDark).onAccent)
          .backgroundColor(kbTheme(this.isDark).accent)
          .borderRadius(8)
          .padding({ left: 12, right: 12 })
          .onClick(() => {
            const msg = InputHandler.getInstance().commitSuppressedEdit();
            this.errorText = msg;
            if (msg.length === 0) {
              promptAction.showToast({ message: '足しました' });
            }
          })

        Text('✕')
          .fontFamily(JP_FONT_FAMILY)
          .fontSize(14)
          .width(34)
          .height(34)
          .textAlign(TextAlign.Center)
          .fontColor(kbTheme(this.isDark).textSecondary)
          .backgroundColor(kbTheme(this.isDark).funcBg)
          .borderRadius(8)
          .onClick(() => { InputHandler.getInstance().endSuppressAdd(); })
      }
      .width('100%')
      .alignItems(VerticalAlign.Bottom)

      if (this.errorText.length > 0) {
        Text(this.errorText)
          .fontFamily(JP_FONT_FAMILY)
          .fontSize(11)
          .fontColor(kbTheme(this.isDark).deleteRed)
          .width('100%')
      }
    }
    .width('100%')
    .padding({ left: 8, right: 8, top: 6, bottom: 6 })
    .backgroundColor(kbTheme(this.isDark).panelBg)
    .borderWidth({ bottom: 1 })
    .borderColor(kbTheme(this.isDark).divider)
  }
}
