// SPDX-License-Identifier: GPL-3.0-or-later
import mac from 'libhonguo.so';
import { Input } from '../host/DesktopTouch';
import { dockOffset, movedCenter } from '../host/DesktopGeometry';

interface Cap {
  label: string;
  code: number;
  shifted?: string;
  weight?: number;
}

// USB keyboard usages. Text composition and the active keyboard layout
// stay in macOS. No input text is accumulated on the HarmonyOS side.
function characters(labels: string, shifted: string, codes: number[]): Cap[] {
  const result: Cap[] = [];
  for (let i = 0; i < codes.length; ++i) {
    result.push({ label: labels.charAt(i), shifted: shifted.charAt(i), code: codes[i] });
  }
  return result;
}

function letters(row: string): Cap[] {
  const result: Cap[] = [];
  for (let i = 0; i < row.length; ++i) {
    const letter = row.charAt(i);
    result.push({ label: letter, shifted: letter.toUpperCase(), code: letter.charCodeAt(0) - 'a'.charCodeAt(0) + 4 });
  }
  return result;
}

const rows: Cap[][] = [
  new Array<Cap>({ label: 'esc', code: 41, weight: 1.25 }).concat(
    characters('1234567890-=', '!@#$%^&*()_+', [30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 45, 46]),
    [{ label: '⌫', code: 42, weight: 1.5 }]),
  new Array<Cap>({ label: 'tab', code: 43, weight: 1.5 }).concat(letters('qwertyuiop'),
    characters('[]\\', '{}|', [47, 48, 49])),
  new Array<Cap>({ label: '⇪', code: 57, weight: 1.75 }).concat(letters('asdfghjkl'),
    characters(";'",":\"", [51, 52]), [{ label: 'return', code: 40, weight: 2 }]),
  new Array<Cap>({ label: '⇧', code: 225, weight: 2.25 }).concat(letters('zxcvbnm'),
    characters(',./', '<>?', [54, 55, 56]), [{ label: '↑', code: 82 }, { label: '⇧', code: 225, weight: 1.5 }]),
  [{ label: '`', shifted: '~', code: 53 }, { label: '⌃', code: 224 }, { label: '⌥', code: 226 },
    { label: '⌘', code: 227, weight: 1.5 }, { label: 'space', code: 44, weight: 5.5 },
    { label: '⌘', code: 227, weight: 1.5 }, { label: '←', code: 80 }, { label: '↓', code: 81 },
    { label: '→', code: 79 }]
];

@Component
export struct MacKeyboard {
  @Prop connection: number = 0;
  @Prop areaWidth: number = 1;
  @Prop areaHeight: number = 1;
  onClose: () => void = () => {};
  @State private modifiers: number = 0;
  @State private x: number = 0.5;
  @State private y: number = 1;
  private startX: number = 0;
  private startY: number = 0;

  private panelWidth(): number {
    return Math.max(1, Math.min(820, this.areaWidth - 20));
  }

  private keyHeight(): number {
    return Math.max(22, Math.min(42, (this.areaHeight - 82) / 5, this.panelWidth() / 15));
  }

  private panelHeight(): number {
    return 62 + 5 * this.keyHeight();
  }

  private left(): number {
    return dockOffset(this.x, this.areaWidth, this.panelWidth());
  }

  private top(): number {
    return dockOffset(this.y, this.areaHeight, this.panelHeight());
  }

  private selected(code: number): boolean {
    return code >= 224 && (this.modifiers & (1 << (code - 224))) !== 0;
  }

  private tap(code: number): void {
    if (code >= 224) {
      this.modifiers ^= 1 << (code - 224);
    } else {
      mac.input(Input.Stroke, code, this.modifiers, 0, 0, 0, this.connection);
      this.modifiers = 0;
    }
  }

  @Builder
  private Key(cap: Cap) {
    Button({ type: ButtonType.Normal }) {
      Text(this.selected(225) && cap.shifted ? cap.shifted : cap.label)
        .fontSize(cap.label.length > 1 ? 14 : 18).minFontSize(9).maxFontSize(18).maxLines(1)
        .fontColor(this.selected(cap.code) ? '#13292B' : Color.White)
    }.borderRadius(7).layoutWeight(cap.weight ?? 1).height(this.keyHeight())
    .padding(1).focusable(false).accessibilityText(cap.label)
    .backgroundColor(this.selected(cap.code) ? '#8EE3CC' : cap.label.length > 1 || cap.code >= 224 ?
      '#465054' : '#626B70')
    .onClick(() => this.tap(cap.code))
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column({ space: 4 }) {
        Row() {
          Blank().width(32)
          Blank()
          Row().width(44).height(4).borderRadius(2).backgroundColor('#95ACB1')
          Blank()
          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.xmark')).fontSize(16).fontColor([Color.White])
          }.width(30).height(30).backgroundColor(Color.Transparent).focusable(false)
          .id('mac-keyboard-hide').accessibilityText('隐藏键盘').onClick(() => this.onClose())
        }.width('100%').height(30)
        .gesture(PanGesture({ distance: 5 }).onActionStart(() => {
          this.startX = this.left() + this.panelWidth() / 2;
          this.startY = this.top() + this.panelHeight() / 2;
        }).onActionUpdate((ev: GestureEvent) => {
          this.x = movedCenter(this.startX, ev.offsetX, this.areaWidth, this.panelWidth());
          this.y = movedCenter(this.startY, ev.offsetY, this.areaHeight, this.panelHeight());
        }))
        ForEach(rows, (row: Cap[], line: number) => {
          Row({ space: 4 }) {
            ForEach(row, (key: Cap) => {
              this.Key(key)
            }, (_key: Cap, index: number) => line.toString() + '-' + index.toString())
          }.width('100%')
        }, (_row: Cap[], index: number) => index.toString())
      }.padding({ left: 8, right: 8, top: 4, bottom: 8 }).borderRadius(16)
      .id('mac-keyboard').focusable(false).backgroundColor('#EF20292E')
      .width(this.panelWidth()).height(this.panelHeight())
      .position({ x: this.left(), y: this.top() })
      .hitTestBehavior(HitTestMode.BLOCK_HIERARCHY)
    }.width('100%').height('100%').hitTestBehavior(HitTestMode.Transparent)
  }
}
