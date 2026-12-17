import { InputHandler, InputState } from '../ime/KeyboardController';
import { kbTheme } from './Theme';
import { JP_FONT_FAMILY } from './JpFont';

// GODAN のキーボード (Android 版 GodanKeyboardView の移植): 母音 5 つと子音を並べ、ローマ字で打つ。
// 5 列 × 5 段: [↶ ◀ 記 あa1] [A I U E O] [K S T N ゛゜] [H M Y R W] [⌫ ▶ ␣ 確定]。
// 子音の上下左右に Q・G・数字・記号 (K: 上 Q 右 G 下 2 など)。
// godanMirror で字の 3 列だけ左右を逆にする (機能キーの両端の列はそのまま)。
interface GodanKey {
  id: string;
  label: string;
  // [タップ, 左, 上, 右, 下]。無い向きは '' (側のキーはタップのみ)
  acts: string[];
  side: boolean;
  span: number;
  accent: boolean;
}

const KEY_RADIUS = 8;
// フリックの向きとみなす移動量 (vp)
const THRESHOLD = 22;

@Component
export struct GodanKeyboardView {
  @StorageLink('isDark') isDark: boolean = false;
  @StorageLink('keyChromeEnabled') keyChromeEnabled: boolean = true;
  @StorageLink('inputState') inputState: string = InputState.IDLE;
  @StorageLink('composingText') composingText: string = '';
  @StorageLink('godanMirror') godanMirror: boolean = false;
  @StorageLink('keyboardHeightVp') keyboardHeightVp: number = 260;

  // 押しているキー (表示用) と、指の向き
  @State activeKeyId: string = '';
  @State dirNow: number = 0;

  private activeKey: GodanKey | undefined = undefined;
  private activeId: number = -1;
  private downX: number = 0;
  private downY: number = 0;
  private lastX: number = 0;
  private lastY: number = 0;
  // キーボード本体の位置と大きさ (タッチの座標を本体基準にする)
  private boxX: number = 0;
  private boxY: number = 0;
  private boxW: number = 0;
  private boxH: number = 0;
  private repeatDelayTimer: number = -1;
  private repeatTimer: number = -1;

  private h(): InputHandler { return InputHandler.getInstance(); }

  private k(id: string, label: string, tap: string,
      l: string = '', u: string = '', r: string = '', d: string = ''): GodanKey {
    return { id: id, label: label, acts: [tap, l, u, r, d], side: false, span: 1, accent: false };
  }

  private s(id: string, label: string, act: string,
      span: number = 1, accent: boolean = false): GodanKey {
    return { id: id, label: label, acts: [act], side: true, span: span, accent: accent };
  }

  // 列 (左から、反転前)
  private columns(): GodanKey[][] {
    return [
      [
        this.s('undo', '↶', 'undo'),
        this.s('left', '◀', 'left'),
        this.s('symbol', '記', 'symbol'),
        this.s('mode', 'あa1', 'mode', 2),
      ],
      [
        this.k('A', 'A', 'r:a', '', '', '', 'p:1'),
        this.k('I', 'I', 'r:i', '', '', '', 'p:4'),
        this.k('U', 'U', 'r:u', '', '', '', 'p:7'),
        this.k('E', 'E', 'r:e'),
        this.k('O', 'O', 'r:o'),
      ],
      [
        this.k('K', 'K', 'r:k', '', 'r:q', 'r:g', 'p:2'),
        this.k('S', 'S', 'r:s', '', 'r:j', 'r:z', 'p:5'),
        this.k('T', 'T', 'r:t', '', 'r:c', 'r:d', 'p:8'),
        this.k('N', 'N', 'r:n', 'p::', '', 'p:・', 'p:0'),
        { id: 'variant', label: '゛゜\n大⇔小', acts: ['variant'], side: false, span: 1, accent: false },
      ],
      [
        this.k('H', 'H', 'r:h', 'r:p', 'r:f', 'r:b', 'p:3'),
        this.k('M', 'M', 'r:m', 'p:/', 'r:l', 'r:-', 'p:6'),
        this.k('Y', 'Y', 'r:y', 'p:（', 'r:x', 'p:）', 'p:9'),
        this.k('R', 'R', 'r:r', 'p:。', 'p:？', 'p:！', 'p:、'),
        this.k('W', 'W', 'r:w', 'p:「', 'r:v', 'p:」'),
      ],
      [
        this.s('bs', '⌫', 'bs'),
        this.s('right', '▶', 'right'),
        this.s('space', '', 'space'),
        this.s('enter', '', 'enter', 2, true),
      ],
    ];
  }

  // 左右反転は字の 3 列だけ (母音を右に)。両端の機能キーの列はそのまま
  private layoutColumns(): GodanKey[][] {
    const cols = this.columns();
    if (!this.godanMirror) { return cols; }
    return [cols[0], cols[3], cols[2], cols[1], cols[4]];
  }

  private fontScale(): number {
    return Math.max(0.55, Math.min(1.15, this.keyboardHeightVp / 260));
  }

  private spaceText(): string {
    if (this.inputState === InputState.IDLE) { return '␣'; }
    if (this.inputState === InputState.COMPOSING && this.composingText.length >= 2) { return '文節'; }
    return '変換';
  }

  // 動作名から表示の字へ
  private labelFor(act: string): string {
    if (act === 'r:nn') { return 'ん'; }
    if (act === 'r:-') { return 'ー'; }
    if (act.startsWith('r:')) { return act.substring(2).toUpperCase(); }
    if (act.startsWith('p:')) { return act.substring(2); }
    return act;
  }

  private actAt(key: GodanKey, d: number): string {
    if (d > 0 && d < key.acts.length && key.acts[d] !== '') { return key.acts[d]; }
    return key.acts[0];
  }

  private isActive(key: GodanKey): boolean {
    return this.activeKeyId === key.id;
  }

  // 押している最中にフリックの向きがあれば、その向きの動作の字を大きく出す (Android 版と同じ)
  private mainText(key: GodanKey): string {
    if (key.acts[0] === 'space') { return this.spaceText(); }
    if (this.isActive(key) && this.dirNow !== 0 && key.acts.length > 1) {
      return this.labelFor(this.actAt(key, this.dirNow));
    }
    return key.label;
  }

  private hintText(key: GodanKey, d: number): string {
    if (d < key.acts.length && key.acts[d] !== '') { return this.labelFor(key.acts[d]); }
    return ' ';
  }

  private hintColor(key: GodanKey, d: number): ResourceColor {
    if (this.isActive(key) && this.dirNow === d) { return kbTheme(this.isDark).accentStrong; }
    return kbTheme(this.isDark).textSecondary;
  }

  private keyBg(key: GodanKey): ResourceColor {
    const t = kbTheme(this.isDark);
    if (this.isActive(key)) { return key.side ? t.funcBg : t.accentSoft; }
    if (key.accent && this.inputState !== InputState.IDLE) { return t.accent; }
    if (key.side) { return t.specialBg; }
    return this.keyChromeEnabled ? t.keyBg : 'transparent';
  }

  private keyShadow(key: GodanKey): ShadowOptions {
    const filled = key.side || this.keyChromeEnabled || key.accent || this.isActive(key);
    return filled
      ? { radius: 2, color: kbTheme(this.isDark).shadowColor, offsetY: 1 }
      : { radius: 0, color: 'transparent', offsetY: 0 };
  }

  private keyTextColor(key: GodanKey): ResourceColor {
    const t = kbTheme(this.isDark);
    if (key.accent && !this.isActive(key) && this.inputState !== InputState.IDLE) { return t.onAccent; }
    return t.textPrimary;
  }

  // 字のキーのタップ・向きの動作。記号の列のキーは指を離した位置のキーで決まる
  private keyAt(x: number, y: number): GodanKey | undefined {
    if (this.boxW <= 0 || this.boxH <= 0) { return undefined; }
    const colW = this.boxW / 5;
    const rowH = (this.boxH - 4) / 5;
    if (colW <= 0 || rowH <= 0) { return undefined; }
    const c = Math.min(4, Math.max(0, Math.floor(x / colW)));
    const r = Math.min(4, Math.max(0, Math.floor((y - 2) / rowH)));
    const cols = this.layoutColumns();
    if (c >= cols.length) { return undefined; }
    let r0 = 0;
    for (let i = 0; i < cols[c].length; i++) {
      const key = cols[c][i];
      if (r < r0 + key.span) { return key; }
      r0 += key.span;
    }
    return undefined;
  }

  private dir(dx: number, dy: number): number {
    if (Math.abs(dx) < THRESHOLD && Math.abs(dy) < THRESHOLD) { return 0; }
    if (Math.abs(dx) >= Math.abs(dy)) { return dx > 0 ? 3 : 1; }
    return dy < 0 ? 2 : 4;
  }

  private startRepeat(action: () => void): void {
    action();
    this.repeatDelayTimer = setTimeout(() => {
      this.repeatTimer = setInterval(() => { action(); }, 90);
    }, 450);
  }

  private stopRepeat(): void {
    clearTimeout(this.repeatDelayTimer);
    clearInterval(this.repeatTimer);
    this.repeatDelayTimer = -1;
    this.repeatTimer = -1;
  }

  // 押している指のキーを、その指のいまの位置の向きで確定する
  private releaseActive(): void {
    this.stopRepeat();
    const key = this.activeKey;
    this.activeKey = undefined;
    this.activeKeyId = '';
    this.activeId = -1;
    this.dirNow = 0;
    if (key === undefined) { return; }
    const tap = key.acts[0];
    if (tap === 'bs' || tap === 'left' || tap === 'right') { return; }
    this.fire(this.actAt(key, this.dir(this.lastX - this.downX, this.lastY - this.downY)));
  }

  private fire(act: string): void {
    if (act.startsWith('r:')) {
      const s = act.substring(2);
      for (let i = 0; i < s.length; i++) {
        this.h().handleKeyPress(s.charAt(i));
      }
      return;
    }
    if (act.startsWith('p:')) {
      const p = act.substring(2);
      const state = AppStorage.get<string>('inputState') ?? InputState.IDLE;
      if (state === InputState.IDLE) {
        this.h().insertText(p);
      } else {
        this.h().handleDirectKana(p);
      }
      return;
    }
    if (act === 'space') {
      this.h().handleSpaceKey();
    } else if (act === 'enter') {
      this.h().handleEnterKey();
    } else if (act === 'mode') {
      this.h().cycleInputMode();
    } else if (act === 'undo') {
      this.h().undoLastDeletion();
    } else if (act === 'variant') {
      this.h().handleVariantCycle();
    } else if (act === 'symbol') {
      this.h().commitTopCandidate();
      AppStorage.setOrCreate('keyboardSubMode', 'symbol');
    }
  }

  private onTouchEvent(event: TouchEvent): void {
    if (event.type === TouchType.Down) {
      // 2 本目の指が触れたら、前の指のキーをその時点で確定して、新しい指に移る (速く打つと指が重なる)
      for (let i = 0; i < event.changedTouches.length; i++) {
        const t = event.changedTouches[i];
        if (this.activeKey !== undefined) { this.releaseActive(); }
        this.activeId = t.id;
        const lx = t.windowX - this.boxX;
        const ly = t.windowY - this.boxY;
        this.downX = lx;
        this.downY = ly;
        this.lastX = lx;
        this.lastY = ly;
        this.dirNow = 0;
        const key = this.keyAt(lx, ly);
        this.activeKey = key;
        this.activeKeyId = key !== undefined ? key.id : '';
        this.h().hapticTick();
        if (key !== undefined) {
          const tap = key.acts[0];
          if (tap === 'bs') {
            this.startRepeat(() => { this.h().handleBackspace(); });
          } else if (tap === 'left') {
            this.startRepeat(() => { this.h().handleCursorLeft(); });
          } else if (tap === 'right') {
            this.startRepeat(() => { this.h().handleCursorRight(); });
          }
        }
      }
      return;
    }
    if (event.type === TouchType.Move) {
      for (let i = 0; i < event.touches.length; i++) {
        const t = event.touches[i];
        if (t.id === this.activeId) {
          this.lastX = t.windowX - this.boxX;
          this.lastY = t.windowY - this.boxY;
          const d = this.dir(this.lastX - this.downX, this.lastY - this.downY);
          if (d !== this.dirNow) { this.dirNow = d; }
          break;
        }
      }
      return;
    }
    if (event.type === TouchType.Up) {
      for (let i = 0; i < event.changedTouches.length; i++) {
        const t = event.changedTouches[i];
        if (t.id === this.activeId) {
          this.lastX = t.windowX - this.boxX;
          this.lastY = t.windowY - this.boxY;
          this.releaseActive();
          break;
        }
      }
      return;
    }
    if (event.type === TouchType.Cancel) {
      this.stopRepeat();
      this.activeKey = undefined;
      this.activeKeyId = '';
      this.activeId = -1;
      this.dirNow = 0;
    }
  }

  private colKey(col: GodanKey[]): string {
    let s = '';
    for (let i = 0; i < col.length; i++) { s += col[i].id + ','; }
    return s;
  }

  @Builder
  KeyCell(key: GodanKey) {
    Stack() {
      if (key.acts[0] === 'enter') {
        if (this.inputState !== InputState.IDLE) {
          Text('確定')
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(Math.round(21 * this.fontScale()))
            .fontWeight(FontWeight.Medium)
            .fontColor(this.keyTextColor(key))
        } else {
          SymbolGlyph($r('sys.symbol.arrow_right'))
            .fontSize(Math.round(20 * this.fontScale()))
            .fontColor([this.keyTextColor(key)])
        }
      } else if (key.id === 'undo') {
        Text('↶')
          .fontFamily(JP_FONT_FAMILY)
          .fontSize(Math.round(21 * this.fontScale()))
          .fontColor(this.keyTextColor(key))
      } else if (key.id === 'left') {
        SymbolGlyph($r('sys.symbol.chevron_left'))
          .fontSize(Math.round(18 * this.fontScale()))
          .fontColor([this.keyTextColor(key)])
      } else if (key.id === 'right') {
        SymbolGlyph($r('sys.symbol.chevron_right'))
          .fontSize(Math.round(18 * this.fontScale()))
          .fontColor([this.keyTextColor(key)])
      } else if (key.id === 'bs') {
        SymbolGlyph($r('sys.symbol.delete_left'))
          .fontSize(Math.round(18 * this.fontScale()))
          .fontColor([this.keyTextColor(key)])
      } else if (key.label.indexOf('\n') >= 0) {
        // ゛゜ / 大⇔小 の 2 行
        Column() {
          Text(key.label.split('\n')[0])
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(Math.round(21 * this.fontScale()))
            .fontWeight(FontWeight.Medium)
            .fontColor(this.keyTextColor(key))
            .includeFontPadding(false)
          Text(key.label.split('\n')[1])
            .fontFamily(JP_FONT_FAMILY)
            .fontSize(Math.max(7, Math.round(10 * this.fontScale())))
            .fontColor(kbTheme(this.isDark).textPrimary)
            .includeFontPadding(false)
        }
        .justifyContent(FlexAlign.Center)
      } else if (key.acts.length > 1) {
        // 字のキー: 上・中 (左・字・右)・下の 3 帯に小さいヒントを置く
        Column() {
          Row() {
            Text(this.hintText(key, 2))
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(Math.max(7, Math.round(10 * this.fontScale())))
              .fontColor(this.hintColor(key, 2))
              .textAlign(TextAlign.Center)
          }
          .width('100%').height('26%')
          .justifyContent(FlexAlign.Center)
          .alignItems(VerticalAlign.Center)

          Row() {
            Text(this.hintText(key, 1))
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(Math.max(7, Math.round(10 * this.fontScale())))
              .fontColor(this.hintColor(key, 1))
              .width('25%').textAlign(TextAlign.Center)
            Text(this.mainText(key))
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(Math.round((this.mainText(key).length > 2 ? 13 : 21) * this.fontScale()))
              .fontWeight(FontWeight.Medium)
              .fontColor(this.keyTextColor(key))
              .width('50%').textAlign(TextAlign.Center)
            Text(this.hintText(key, 3))
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(Math.max(7, Math.round(10 * this.fontScale())))
              .fontColor(this.hintColor(key, 3))
              .width('25%').textAlign(TextAlign.Center)
          }
          .width('100%').height('44%')
          .alignItems(VerticalAlign.Center)

          Row() {
            Text(this.hintText(key, 4))
              .fontFamily(JP_FONT_FAMILY)
              .fontSize(Math.max(7, Math.round(10 * this.fontScale())))
              .fontColor(this.hintColor(key, 4))
              .textAlign(TextAlign.Center)
          }
          .width('100%').height('30%')
          .justifyContent(FlexAlign.Center)
          .alignItems(VerticalAlign.Center)
        }
        .width('100%').height('100%')
      } else {
        Text(this.mainText(key))
          .fontFamily(JP_FONT_FAMILY)
          .fontSize(Math.round((this.mainText(key).length > 2 ? 13 : 21) * this.fontScale()))
          .fontWeight(FontWeight.Medium)
          .fontColor(this.keyTextColor(key))
          .textAlign(TextAlign.Center)
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.keyBg(key))
    .borderRadius(KEY_RADIUS)
    .shadow(this.keyShadow(key))
  }

  build() {
    Stack() {
      Row() {
        ForEach(this.layoutColumns(), (col: GodanKey[], c: number) => {
          Column() {
            ForEach(col, (key: GodanKey) => {
              Column() {
                this.KeyCell(key)
              }
              .width('100%')
              .layoutWeight(key.span)
              .padding({ left: 3, right: 3, top: 3, bottom: 3 })
            }, (key: GodanKey) => key.id)
          }
          .width('20%')
          .height('100%')
        }, (col: GodanKey[], c: number) => this.colKey(col))
      }
      .width('100%')
      .height('100%')
      .padding({ top: 2, bottom: 2 })
    }
    .width('100%')
    .height('100%')
    .onAreaChange((_old: Area, now: Area) => {
      this.boxX = Number(now.globalPosition.x);
      this.boxY = Number(now.globalPosition.y);
      this.boxW = Number(now.width);
      this.boxH = Number(now.height);
    })
    .onTouch((event: TouchEvent) => { this.onTouchEvent(event); })
  }
}
