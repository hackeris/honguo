import fixture, { FixtureResult } from 'libdarwin_fixture.so';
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
    this.reportFailure('Mach-O fixture', result);
  }

  private runCounter(): void {
    const result = fixture.runBuiltInCounter();
    if (result.stage === 'ok') {
      this.status = `通过，数据段返回 ${result.value} → ${result.secondValue}，重新装载返回 ${result.reloadedValue}`;
      hilog.info(0x0, 'DarwinCore', 'Mach-O counter returned %{public}d, %{public}d, reload %{public}d',
        result.value, result.secondValue, result.reloadedValue);
      return;
    }
    this.reportFailure('Mach-O counter', result);
  }

  private runLinked(): void {
    const result = fixture.runBuiltInLinked();
    if (result.stage === 'ok') {
      this.status = `通过，dylib 返回 ${result.value}、${result.secondValue}`;
      hilog.info(0x0, 'DarwinCore', 'Mach-O dylib returned %{public}d, %{public}d',
        result.value, result.secondValue);
      return;
    }
    this.reportFailure('Mach-O dylib', result);
  }

  private reportFailure(sample: string, result: FixtureResult): void {
    const detail = result.errno === 0 ? result.stage : `${result.stage}，errno ${result.errno}`;
    this.status = `执行失败（${detail}）`;
    hilog.error(0x0, 'DarwinCore', '%{public}s failed at %{public}s (%{public}d)',
      sample, result.stage, result.errno);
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
      Button('运行数据段样例')
        .onClick(() => this.runCounter())
      Button('运行动态库样例')
        .onClick(() => this.runLinked())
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
