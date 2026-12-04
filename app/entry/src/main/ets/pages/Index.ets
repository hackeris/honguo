import fixture from 'libdarwin_fixture.so';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { CocoaWindowHost } from '../host/CocoaWindowHost';
import { DEBUG_CONTROL_ENABLED } from '../host/DebugControl';

@Entry
@Component
struct Index {
  @State private status: string = '';
  @State private cliArgument: string = 'Honguo CLI';
  @State private machRunning: boolean = false;
  @State private cocoaLaunching: boolean = false;
  @State private memoryProbeRunning: boolean = false;
  private readonly memoryProbeEnabled: boolean = DEBUG_CONTROL_ENABLED && fixture.isDarlingMemoryProbeEnabled();
  private readonly guiWidth: number = 240;
  private readonly guiHeight: number = 128;
  private readonly canvas: CanvasRenderingContext2D = new CanvasRenderingContext2D(new RenderingContextSettings(true));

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

  private async runDarlingMemoryProbe(): Promise<void> {
    this.memoryProbeRunning = true;
    try {
      const result = await fixture.runDarlingMemoryProbe();
      hilog.info(0x0, 'DarwinCore',
        'Darling memory probe stage=%{public}s status=%{public}d checks=%{public}d server=%{public}d target=%{public}d',
        result.stage, result.status, result.checks, result.serverPid, result.targetPid);
      if (result.stage === 'ok') {
        this.status = '通过，路径回填、Mach 回包及内存错误处理';
      } else {
        this.reportFailure('Darling memory probe', result.stage, result.status);
      }
    } catch {
      this.reportFailure('Darling memory probe', 'Native 异步调用', 0);
    } finally {
      this.memoryProbeRunning = false;
    }
  }

  private paintCanvasBackground(): void {
    this.canvas.fillStyle = '#E7EDF2';
    this.canvas.fillRect(0, 0, this.guiWidth, this.guiHeight);
  }

  private runGui(x: number, y: number): void {
    const result = fixture.runBuiltInGui(x, y);
    if (result.stage !== 'ok') {
      this.reportFailure('Core Graphics fixture', result.stage, result.errno);
      return;
    }
    this.paintCanvasBackground();
    this.canvas.fillStyle = '#226F63';
    this.canvas.fillRect(result.x, this.guiHeight - result.y - result.height, result.width, result.height);
    this.status = `通过，图形矩形 ${result.x},${result.y} ${result.width}×${result.height}`;
    hilog.info(0x0, 'DarwinCore', 'Core Graphics draw %{public}d,%{public}d %{public}dx%{public}d',
      result.x, result.y, result.width, result.height);
  }

  private async openMacApp(): Promise<void> {
    this.cocoaLaunching = true;
    try {
      const context = this.getUIContext().getHostContext();
      if (context === undefined) {
        throw new Error('应用上下文未就绪');
      }
      const bytes = await context.resourceManager.getRawFileContent('minimal-app.macho');
      const guest = await CocoaWindowHost.open(bytes, this.getUIContext().vp2px(1));
      if (guest.stage !== 'ok') {
        this.reportFailure('Cocoa App', guest.detail ? `${guest.stage} / ${guest.detail}` : guest.stage,
          guest.errno);
        return;
      }
      this.status = `已打开 ${guest.title}（${guest.width}×${guest.height}）`;
    } catch (error) {
      this.status = `macOS 应用启动失败（${error}）`;
      hilog.error(0x0, 'DarwinCore', 'Cocoa launch failed %{public}s', String(error));
    } finally {
      this.cocoaLaunching = false;
    }
  }

  private reportFailure(sample: string, stage: string, errno: number): void {
    const detail = errno === 0 ? stage : `${stage}，errno ${errno}`;
    this.status = `执行失败（${detail}）`;
    hilog.error(0x0, 'DarwinCore', '%{public}s failed at %{public}s (%{public}d)',
      sample, stage, errno);
  }

  build() {
    Scroll() {
      Column({ space: 12 }) {
        Text('Darwin Core')
          .fontSize(32)
          .fontWeight(FontWeight.Bold)
        Text('运行内置的 macOS ARM64 Mach-O 样例。')
          .fontSize(16)
        Button('打开 macOS 应用')
          .id('open-macos-app')
          .enabled(!this.cocoaLaunching)
          .onClick(() => this.openMacApp())
        Row({ space: 8 }) {
          Button('运行样例').onClick(() => this.runFixture())
          Button('运行数据段样例').onClick(() => this.runCounter())
          Button('运行动态库样例').onClick(() => this.runLinked())
        }
        TextInput({ placeholder: 'CLI 参数', text: this.cliArgument })
          .width('80%')
          .constraintSize({ maxWidth: 420 })
          .maxLength(256)
          .onChange((value: string) => this.cliArgument = value)
        Row({ space: 8 }) {
          Button('运行 CLI 样例').onClick(() => this.runCli())
          Button('运行 Mach 消息样例')
            .enabled(!this.machRunning)
            .onClick(() => this.runMach())
        }
        if (this.memoryProbeEnabled) {
          Button('运行跨进程内存探针')
            .id('darling-memory-probe')
            .enabled(!this.memoryProbeRunning)
            .onClick(() => this.runDarlingMemoryProbe())
        }
        Button('运行图形样例').onClick(() => this.runGui(16, 18))
        Canvas(this.canvas)
          .id('guest-canvas')
          .accessibilityText('Mach-O 绘图区')
          .width(this.guiWidth)
          .height(this.guiHeight)
          .onReady(() => this.paintCanvasBackground())
          .onClick((event: ClickEvent) => {
            const x = Math.min(this.guiWidth - 1, Math.max(0, Math.floor(event.x)));
            const y = Math.min(this.guiHeight - 1, Math.max(0, Math.floor(this.guiHeight - event.y)));
            this.runGui(x, y);
          })
        if (this.status.length > 0) {
          Text(this.status)
            .fontSize(18)
            .textAlign(TextAlign.Center)
        }
      }
      .width('100%')
      .padding(24)
    }
    .width('100%')
    .height('100%')
  }
}
