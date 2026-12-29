// SPDX-License-Identifier: GPL-3.0-or-later
import { CopyResult, DesktopClipboard } from '../host/DesktopClipboard';

@Component
export struct MacClipboard {
  @Prop connection: number = 0;
  @Prop panelWidth: number = 1;
  @Prop panelHeight: number = 1;
  onClose: () => void = () => {};
  @State private busy: boolean = false;
  @State private note: string = '仅传输纯文本。每次操作会替换目标剪贴板。';
  private visible: boolean = true;

  aboutToDisappear(): void {
    this.visible = false;
  }

  private dismiss(): void {
    this.visible = false;
    this.onClose();
  }

  private async copy(toGuest: boolean): Promise<void> {
    if (this.busy) return;
    this.busy = true;
    const expected = this.connection;
    const active = (): boolean => this.visible && this.connection === expected;
    const result = await DesktopClipboard.transfer(toGuest, expected, active);
    if (!active()) return;
    this.busy = false;
    switch (result) {
      case CopyResult.Done:
        this.note = toGuest ? '已传到 macOS，按 ⌘V 粘贴。' : '已复制到本机剪贴板。';
        break;
      case CopyResult.NoText:
        this.note = toGuest ? '本机剪贴板中没有纯文本。' : '未从 macOS 剪贴板读到纯文本。';
        break;
      case CopyResult.NoAgent:
        this.note = 'macOS 输入服务未响应，请在登录后稍候再试。';
        break;
      case CopyResult.TooLong:
        this.note = '文字过长，最多可传 65,534 个 UTF-8 字节。';
        break;
      case CopyResult.Cancelled:
        this.note = '桌面连接或窗口焦点已变化，请重试。';
        break;
      default:
        this.note = '未能传输，请重新复制纯文本再试。';
    }
  }

  build() {
    Stack() {
      Row().width('100%').height('100%').backgroundColor('#55071211')
        .onClick(() => this.dismiss())
      Scroll() {
        Column({ space: 18 }) {
          Row() {
            Text('共享剪贴板').fontWeight(FontWeight.Bold).fontSize(20).fontColor('#162E2B')
            Blank()
            Button({ type: ButtonType.Circle }) {
              SymbolGlyph($r('sys.symbol.xmark')).fontSize(16).fontColor(['#37574F'])
            }.id('mac-clipboard-close').accessibilityText('关闭剪贴板')
            .width(36).height(36).backgroundColor('#E6F0EC').onClick(() => this.dismiss())
          }.width('100%')
          Row() {
            Text('本机 → macOS').fontSize(16).fontColor('#162E2B').layoutWeight(1)
            PasteButton({ icon: PasteIconStyle.LINES, text: PasteDescription.PASTE, buttonType: ButtonType.Capsule })
              .id('mac-clipboard-put').height(42).width(100).fontSize(16).backgroundColor('#126155')
              .onClick((_event: ClickEvent, result: PasteButtonOnClickResult) => {
                if (result === PasteButtonOnClickResult.SUCCESS) this.copy(true);
                else this.note = '未获得本次粘贴授权。';
              })
          }.width('100%')
          Row() {
            Text('macOS → 本机').fontSize(16).fontColor('#162E2B').layoutWeight(1)
            Button('复制').fontSize(16).width(100).height(42).id('mac-clipboard-get')
              .fontColor('#12594D').backgroundColor('#D9EFE7').enabled(!this.busy)
              .onClick(() => this.copy(false))
          }.width('100%')
          Text(this.busy ? '正在传输…' : this.note).id('mac-clipboard-note')
            .width('100%').fontSize(14).lineHeight(21).fontColor('#425D56')
        }.padding(22).width('100%')
      }.width(Math.max(1, Math.min(384, this.panelWidth - 32)))
      .constraintSize({ maxHeight: Math.max(1, this.panelHeight - 24) })
      .backgroundColor('#FAFCFB').borderRadius(24)
    }.width('100%').height('100%').hitTestBehavior(HitTestMode.BLOCK_HIERARCHY)
  }
}
