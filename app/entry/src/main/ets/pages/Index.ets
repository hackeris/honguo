import fixture from 'libdarwin_fixture.so';
import { hilog } from '@kit.PerformanceAnalysisKit';

@Entry
@Component
struct Index {
  @State private status: string = '';
  @State private cliArgument: string = 'Honguo CLI';
  @State private machRunning: boolean = false;

  private runFixture(): void {
    const result = fixture.runBuiltInFixture();
    if (result.stage === 'ok') {
      this.status = `通过，Mach-O 返回 ${result.value}`;
      hilog.info(0x0, 'DarwinCore', 'Mach-O fixture returned %{public}d', result.value);
      return;
    }
    this.reportFailure('Mach-O fixture', result.stage, result.errno);
  }

  private runCounter(): void {
    const result = fixture.runBuiltInCounter();
    if (result.stage === 'ok') {
      this.status = `通过，数据段返回 ${result.value} → ${result.secondValue}，重新装载返回 ${result.reloadedValue}`;
      hilog.info(0x0, 'DarwinCore', 'Mach-O counter returned %{public}d, %{public}d, reload %{public}d',
        result.value, result.secondValue, result.reloadedValue);
      return;
    }
    this.reportFailure('Mach-O counter', result.stage, result.errno);
  }

  private runLinked(): void {
    const result = fixture.runBuiltInLinked();
    if (result.stage === 'ok') {
      this.status = `通过，dylib 返回 ${result.value}、${result.secondValue}`;
      hilog.info(0x0, 'DarwinCore', 'Mach-O dylib returned %{public}d, %{public}d',
        result.value, result.secondValue);
      return;
    }
    this.reportFailure('Mach-O dylib', result.stage, result.errno);
  }

  private runCli(): void {
    const result = fixture.runBuiltInCli(this.cliArgument);
    if (result.stage !== 'ok') {
      this.reportFailure('Darwin CLI', result.stage, result.errno);
      return;
    }
    this.status = `CLI 退出 ${result.exitCode}，stdout 为「${result.stdout}」`;
    hilog.info(0x0, 'DarwinCore', 'Darwin CLI exited %{public}d', result.exitCode);
  }

  private async runMach(): Promise<void> {
    this.machRunning = true;
    try {
      const result = await fixture.runBuiltInMach();
      if (result.stage !== 'ok') {
        this.status = `执行失败（${result.stage}，错误码 ${result.errorCode}）`;
        hilog.error(0x0, 'DarwinCore', 'Mach fixture failed at %{public}s (%{public}d)',
          result.stage, result.errorCode);
        return;
      }
      this.status = `通过，Mach 回包 ${result.value}，主进程 ${result.parentPid}，服务进程 ${result.childPid}`;
      hilog.info(0x0, 'DarwinCore', 'Mach fixture reply %{public}d, parent %{public}d, server %{public}d',
        result.value, result.parentPid, result.childPid);
    } catch {
      this.reportFailure('Mach fixture', 'Native 异步调用', 0);
    } finally {
      this.machRunning = false;
    }
  }

  private reportFailure(sample: string, stage: string, errno: number): void {
    const detail = errno === 0 ? stage : `${stage}，errno ${errno}`;
    this.status = `执行失败（${detail}）`;
    hilog.error(0x0, 'DarwinCore', '%{public}s failed at %{public}s (%{public}d)',
      sample, stage, errno);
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
      TextInput({ placeholder: 'CLI 参数', text: this.cliArgument })
        .width('80%')
        .constraintSize({ maxWidth: 420 })
        .maxLength(256)
        .onChange((value: string) => this.cliArgument = value)
      Button('运行 CLI 样例')
        .onClick(() => this.runCli())
      Button('运行 Mach 消息样例')
        .enabled(!this.machRunning)
        .onClick(() => this.runMach())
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
