import { hilog } from '@kit.PerformanceAnalysisKit';
import { CocoaWindowHost } from '../host/CocoaWindowHost';

@Entry({ useSharedStorage: true })
@Component
struct CocoaWindow {
  @LocalStorageProp('title') private title: string = '';
  @LocalStorageProp('closable') private closable: boolean = false;
  @State private closing: boolean = false;

  private async close(): Promise<void> {
    this.closing = true;
    try {
      await CocoaWindowHost.close();
    } catch (error) {
      hilog.error(0x0, 'DarwinCore', 'Destroying Cocoa window failed %{public}s', String(error));
    } finally {
      this.closing = false;
    }
  }

  build() {
    Column() {
      Row({ space: 8 }) {
        Text(this.title)
          .fontSize(16)
          .fontWeight(FontWeight.Medium)
          .fontColor('#202731')
          .layoutWeight(1)
        if (this.closable) {
          Button({ type: ButtonType.Normal }) {
            Text('×')
              .fontSize(22)
              .fontColor('#333E4C')
          }
            .id('cocoa-window-close')
            .accessibilityText('关闭 macOS 窗口')
            .padding(0)
            .backgroundColor('#E0E6ED')
            .borderRadius(6)
            .width(38)
            .height(32)
            .enabled(!this.closing)
            .onClick(() => this.close())
        }
      }
      .width('100%')
      .height(42)
      .padding({ left: 14, right: 8 })
      .backgroundColor('#EBEFF4')
      Divider().color('#CCD5DF')
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#FFFFFF')
  }
}
