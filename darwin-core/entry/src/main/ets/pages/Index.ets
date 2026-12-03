import fixture from 'libdarwin_fixture.so';
import { hilog } from '@kit.PerformanceAnalysisKit';

@Entry
@Component
struct Index {
  @State private status: string = '';

  private runFixture(): void {
    const result = fixture.runBuiltInFixture();
    if (result.stage === 'ok') {
      this.status = `通过，Mach-O 返回 ${result.value}`;
      hilog.info(0x0, 'DarwinCore', 'Mach-O fixture returned %{public}d', result.value);
      return;
    }

    const detail = result.errno === 0 ? result.stage : `${result.stage}，errno ${result.errno}`;
    this.status = `执行失败（${detail}）`;
    hilog.error(0x0, 'DarwinCore', 'Mach-O fixture failed at %{public}s (%{public}d)',
      result.stage, result.errno);
  }

  build() {
    Column({ space: 20 }) {
      Text('Darwin Core')
        .fontSize(32)
        .fontWeight(FontWeight.Bold)
      Text('运行内置的 macOS ARM64 Mach-O 样例。')
        .fontSize(16)
      Button('运行样例')
        .onClick(() => this.runFixture())
      if (this.status.length > 0) {
        Text(this.status)
          .fontSize(18)
          .textAlign(TextAlign.Center)
      }
    }
    .width('100%')
    .height('100%')
    .justifyContent(FlexAlign.Center)
    .padding(24)
  }
}
