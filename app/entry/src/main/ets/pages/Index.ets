import { common } from '@kit.AbilityKit';
import { preferences } from '@kit.ArkData';
import { DEFAULT_PANEL_MODE, PANEL_MODES } from '../host/DesktopGeometry';
import { fileIo, picker } from '@kit.CoreFileKit';
import { request } from '@kit.BasicServicesKit';
import mac, { DesktopOptions, SessionReport } from 'libhonguo.so';
import { DEBUG_CONTROL_ENABLED } from '../host/DebugControl';
import {
  failureText, installMac, installPhase, isActive, MACOS_IMAGE_BYTES, MACOS_IMAGE_NAME, MACOS_IMAGE_URL, MacOperation
} from '../host/MacSession';
import { MacPanel } from './MacPanel';
import { MacDownloads } from './MacDownloads';
import { DesktopWindow } from '../host/DesktopWindow';

const INK: string = '#132E2A';
const SECONDARY: string = '#546B65';
const PINE: string = '#105D50';
const PAPER: string = '#F3F6F4';
const IMAGE_GIB: string = (MACOS_IMAGE_BYTES / 1073741824).toFixed(2);
const PANEL_NAMES: string[] = ['自动', '原生', '1920', '1600', '1440', '1280'];
const DEFAULT_RESOLUTION_INDEX: number = PANEL_MODES.indexOf(DEFAULT_PANEL_MODE);

@Entry
@Component
struct Index {
  @State private state: SessionReport = mac.status();
  @State private ready: boolean = false;
  @State private picking: boolean = false;
  @State private choosingDownload: boolean = false;
  @State private downloading: boolean = false;
  @State private downloadBytes: number = 0;
  @State private downloadResult: string = '';
  private imageTask?: request.agent.Task;
  @State private error: string = '';
  @State private downloads: boolean = false;
  @State private backAction: number = 0;
  @State private leanServices: boolean = DEBUG_CONTROL_ENABLED;
  @State private resolution: number = DEFAULT_RESOLUTION_INDEX;
  private settings?: preferences.Preferences;
  private timer: number = -1;
  private filesDir: string = '';

  aboutToAppear(): void {
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    this.filesDir = context.filesDir;
    try {
      this.settings = preferences.getPreferencesSync(context, { name: 'desktop' });
      const saved = this.settings.getSync('resolution', DEFAULT_PANEL_MODE);
      const index = typeof saved === 'string' ? PANEL_MODES.indexOf(saved) : -1;
      this.resolution = index >= 0 ? index : DEFAULT_RESOLUTION_INDEX;
    } catch {
      this.settings = undefined;
    }
    this.ready = mac.installed(this.filesDir);
    this.refresh();
    this.timer = setInterval(() => this.refresh(), 400);
  }

  aboutToDisappear(): void {
    clearInterval(this.timer);
  }

  onBackPress(): boolean {
    if (this.downloads) {
      ++this.backAction;
      return true;
    }
    return false;
  }

  private refresh(): void {
    const s = mac.status();
    if (s.generation === this.state.generation && s.stage === this.state.stage &&
      s.connected === this.state.connected && (s.frames > 0) === (this.state.frames > 0) &&
      s.panelWidth === this.state.panelWidth && s.panelHeight === this.state.panelHeight &&
      s.panelConnection === this.state.panelConnection &&
      s.directCandidate === this.state.directCandidate && s.directPresenting === this.state.directPresenting &&
      s.displayError === this.state.displayError &&
      s.bytes === this.state.bytes && s.files === this.state.files && s.phase === this.state.phase) return;
    this.error = '';
    this.state = s;
    if (!isActive(s)) this.ready = mac.installed(this.filesDir);
    if (s.stage === 'failed' && s.status !== -125) this.error = failureText(s.status, s.phase, s.signal);
  }

  private async selectImage(): Promise<void> {
    if (isActive(this.state) || this.picking || this.choosingDownload) return;
    this.picking = true;
    this.error = '';
    try {
      const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const options = new picker.DocumentSelectOptions();
      options.selectMode = picker.DocumentSelectMode.FILE;
      options.fileSuffixFilters = ['.ipsw'];
      options.maxSelectNumber = 1;
      const files = await new picker.DocumentViewPicker(context).select(options);
      if (files.length !== 1) return;
      this.downloadResult = '';
      const id = await installMac(this.filesDir, files[0]);
      if (id < 0) this.error = failureText(id);
      else this.refresh();
    } catch {
      this.error = '无法打开恢复镜像。请确认文件已下载到本机，并允许应用读取。';
    } finally {
      this.picking = false;
    }
  }

  private async downloadImage(): Promise<void> {
    if (this.downloading || this.choosingDownload || this.picking) return;
    this.choosingDownload = true;
    this.downloadResult = '';
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    let task: request.agent.Task | undefined;
    try {
      const options = new picker.DocumentSaveOptions();
      options.newFileNames = [MACOS_IMAGE_NAME];
      const selections = await new picker.DocumentViewPicker(context).save(options);
      if (selections.length !== 1) return;
      const uri = selections[0];
      const target = await fileIo.open(uri, fileIo.OpenMode.READ_ONLY);
      try {
        if ((await fileIo.stat(target.fd)).size !== 0) {
          this.downloadResult = '目标文件已有内容，请选择一个新文件。';
          return;
        }
      } finally {
        await fileIo.close(target);
      }
      // HarmonyOS requires a foreground task for user-file URIs. The file
      // picker grants access to this one file in the chosen shared folder.
      const transfer = await request.agent.create(context, {
        action: request.agent.Action.DOWNLOAD,
        mode: request.agent.Mode.FOREGROUND,
        url: MACOS_IMAGE_URL,
        saveas: uri,
        overwrite: true,
        title: 'macOS 恢复镜像'
      });
      task = transfer;
      this.imageTask = transfer;
      this.downloadBytes = 0;
      this.downloading = true;
      transfer.on('progress', (progress: request.agent.Progress) => {
        if (this.imageTask === transfer) this.downloadBytes = progress.processed;
      });
      transfer.on('completed', (progress: request.agent.Progress) => {
        this.finishDownload(transfer, progress.processed === MACOS_IMAGE_BYTES ?
          '下载完成，可选择该 IPSW 安装。' : '文件大小不符，请重新下载。');
      });
      transfer.on('failed', () => {
        this.finishDownload(transfer, '下载失败。请检查连接和可用空间后重试。');
      });
      await transfer.start();
    } catch {
      if (task) this.finishDownload(task, '无法启动下载，请检查连接和保存位置。');
      else this.downloadResult = '无法保存镜像，请选择有写入权限的文件夹。';
    } finally {
      this.choosingDownload = false;
    }
  }

  private finishDownload(task: request.agent.Task, result: string): void {
    if (this.imageTask !== task) return;
    this.imageTask = undefined;
    this.downloading = false;
    this.downloadResult = result;
    request.agent.remove(task.tid).catch(() => {});
  }

  private async cancelDownload(): Promise<void> {
    const task = this.imageTask;
    if (!task) return;
    try {
      await request.agent.remove(task.tid);
      if (this.imageTask !== task) return;
      this.imageTask = undefined;
      this.downloading = false;
      this.downloadResult = '下载已取消，未完成的文件无法安装。';
    } catch {
      if (this.imageTask === task) this.downloadResult = '暂时无法取消下载，请重试。';
    }
  }

  private run(mode: MacOperation): void {
    this.error = '';
    const panel = DesktopWindow.size(PANEL_MODES[this.resolution]);
    const options: DesktopOptions = { leanServices: this.leanServices };
    const id = DEBUG_CONTROL_ENABLED && mode === MacOperation.Desktop ?
      mac.start(this.filesDir, mode, panel.width, panel.height, panel.ppi, options) :
      mac.start(this.filesDir, mode, panel.width, panel.height, panel.ppi);
    if (id < 0) this.error = failureText(id);
    else this.refresh();
  }

  private stop(): void {
    const id = mac.stop();
    if (id < 0) this.error = failureText(id);
    else this.refresh();
  }

  private taskName(): string {
    if (this.state.stage === 'stopping') return '正在停止';
    if (this.state.mode === MacOperation.Install) return installPhase(this.state.phase);
    if (this.state.mode === MacOperation.Desktop) return '正在运行 macOS';
    return '正在运行 macOS 系统自检';
  }

  private progressDetail(): string {
    const done = (this.state.bytes / 1073741824).toFixed(2);
    if (this.state.phase === 'verify' && this.state.files > 0) {
      return done + ' / ' + (this.state.files / 1073741824).toFixed(2) + ' GiB';
    }
    if (this.state.bytes > 0) return '已写入 ' + done + ' GiB，共 ' + this.state.files + ' 个文件';
    return '请保持应用在前台';
  }

  @Builder
  private Header() {
    Row({ space: 10 }) {
      Image($r('app.media.fruit_computer')).width(36).height(36).borderRadius(10)
      Text($r('app.string.app_name')).fontSize(22).fontWeight(FontWeight.Bold).fontColor(INK)
    }
    .width('100%').padding({ left: 28, right: 28, top: 16, bottom: 16 })
  }

  @Builder
  private CurrentTask() {
    Column({ space: 10 }) {
      Row({ space: 12 }) {
        LoadingProgress().color(PINE).width(22).height(22)
        Text(this.taskName()).fontColor(INK).fontSize(18).fontWeight(FontWeight.Medium).layoutWeight(1)
        Button(this.state.mode === MacOperation.Install ? '取消安装' : '停止')
          .id('stop-session').fontColor('#9E352D').backgroundColor('#FDECE8').fontSize(14)
          .enabled(this.state.stage !== 'stopping').onClick(() => this.stop())
      }.width('100%')
      if (this.state.mode === MacOperation.Install) {
        if (this.state.phase === 'verify' && this.state.files > 0) {
          Progress({ value: this.state.bytes / this.state.files * 100, total: 100, type: ProgressType.Linear })
            .width('100%').color(PINE).backgroundColor('#DFEAE5')
        }
        Text(this.progressDetail()).id('install-progress').fontSize(14).fontColor(SECONDARY)
        Text('安装期间请保持应用在前台。取消后再次安装将从头开始。')
          .fontSize(14).fontColor(SECONDARY).lineHeight(22)
      }
    }
    .width('100%').alignItems(HorizontalAlign.Start)
  }

  private screenDescription(index: number): string {
    const panel = DesktopWindow.size(PANEL_MODES[index]);
    const hint = index === 0 ? '适配屏幕，长边最高 2560' :
      index === 1 ? '优先清晰度，内存占用较高' : '单倍显示，较低分辨率更省内存';
    return `${panel.width} × ${panel.height}  ·  ${hint}`;
  }

  private async selectResolution(index: number): Promise<void> {
    if (index < 0 || index >= PANEL_MODES.length) return;
    this.resolution = index;
    try {
      if (!this.settings) throw new Error('No preferences');
      this.settings.putSync('resolution', PANEL_MODES[index]);
      await this.settings.flush();
    } catch {
      this.error = '分辨率选择仅在本次有效。';
    }
  }

  @Builder
  private DisplayProfile() {
    Row({ space: 14 }) {
      Column({ space: 4 }) {
        Text('桌面分辨率').fontColor(INK).fontSize(17).fontWeight(FontWeight.Medium)
        Text(this.screenDescription(this.resolution)).id('mac-resolution-size')
          .fontSize(14).lineHeight(21).fontColor(SECONDARY)
      }.alignItems(HorizontalAlign.Start).layoutWeight(1)
      Select(PANEL_NAMES.map((name: string): SelectOption => { return { value: name }; }))
        .id('mac-resolution').selected(this.resolution).value(PANEL_NAMES[this.resolution])
        .fontColor(INK).selectedOptionFontColor(PINE)
        .onSelect((index: number) => { this.selectResolution(index); })
    }.width('100%')
  }

  @Builder
  private DesktopProfile() {
    Row({ space: 14 }) {
      Column({ space: 4 }) {
        Text('精简后台服务').fontColor(INK).fontSize(17).fontWeight(FontWeight.Medium)
        Text(this.leanServices ? '适合本地桌面测试。会关闭通知、日历和部分音频、定位、同步及下载服务。' :
          '使用标准服务。安装软件或测试系统设置时建议保持关闭。')
          .fontSize(14).lineHeight(21).fontColor(SECONDARY)
      }.alignItems(HorizontalAlign.Start).layoutWeight(1)
      Toggle({ type: ToggleType.Switch, isOn: this.leanServices })
        .id('macos-lean-services').selectedColor(PINE).accessibilityText('精简后台服务')
        .onChange((value: boolean) => { this.leanServices = value; })
    }.width('100%')
  }

  @Builder
  private SystemCard() {
    Column() {
      Column({ space: 8 }) {
        Row() {
          Text('MacBook Air  ·  M1').fontColor('#C2DFD7').fontWeight(FontWeight.Medium).fontSize(15)
          Blank()
          Text(this.ready ? '已安装' : '待安装').fontSize(13).fontColor('#EDFFF9')
            .backgroundColor('#28FFFFFF').borderRadius(20).padding({ left: 13, right: 13, top: 6, bottom: 6 })
        }.width('100%')
        Text('macOS 27.2.1').fontColor(Color.White).fontWeight(FontWeight.Bold)
          .fontSize(40).minFontSize(25).maxFontSize(40).maxLines(1).width('100%')
        Text('26B131   /   arm64e').fontColor('#C2DFD7').fontSize(15).fontFamily('monospace')
      }
      .width('100%').alignItems(HorizontalAlign.Start).padding(28)
      .linearGradient({ angle: 112, colors: [['#123F3A', 0], ['#1D6455', 0.72], ['#287964', 1]] })

      Column({ space: 16 }) {
        if (!this.state.available) {
          Text(failureText(-38)).fontColor(SECONDARY).fontSize(16)
        } else if (isActive(this.state)) {
          this.CurrentTask()
        } else if (!this.ready) {
          Text('从本机安装系统').fontColor(INK).fontSize(20).fontWeight(FontWeight.Medium)
          Text('可将镜像下载到本机，再选择下载完成的 IPSW 安装。')
            .fontColor(SECONDARY).fontSize(16).lineHeight(25)
          Text(`镜像约 ${IMAGE_GIB} GiB，安装另需至少 35 GiB 可用空间。`)
            .fontColor(SECONDARY).fontSize(14).lineHeight(22)
          Button(this.picking ? '正在打开文件…' : '选择 IPSW 安装')
            .id('install-macos').fontSize(17).height(48).width('100%')
            .backgroundColor(PINE).fontColor(Color.White)
            .enabled(!this.picking && !this.choosingDownload).onClick(() => this.selectImage())
        } else {
          this.DisplayProfile()
          if (DEBUG_CONTROL_ENABLED) {
            this.DesktopProfile()
          }
          Button('启动 macOS 桌面').id('start-macos').height(48).width('100%')
            .fontSize(17).backgroundColor(PINE)
            .onClick(() => this.run(MacOperation.Desktop))
          Button('下载文件夹').id('mac-downloads').height(48).width('100%')
            .fontSize(17).fontColor(PINE).backgroundColor('#E3EFE9')
            .onClick(() => { this.downloads = true; })
          Text('桌面功能处于实验阶段。可先运行自检，检查命令解释器、系统版本和子进程。')
            .fontSize(16).lineHeight(25).fontColor(SECONDARY)
          Button('运行系统自检').id('check-macos').height(44).width('100%')
            .fontSize(16).fontColor(PINE).backgroundColor('#F1F5F3')
            .onClick(() => this.run(MacOperation.Shell))
          if (this.state.stage === 'exited' && this.state.generation > 0 && this.state.mode === MacOperation.Shell) {
            Text('自检通过\n' + this.state.output.trim()).id('macos-output').fontFamily('monospace')
              .fontColor('#C3F6DF').backgroundColor(INK).fontSize(15).lineHeight(24)
              .width('100%').padding(18).borderRadius(14)
          }
        }
        if (this.downloading) {
          Progress({ value: Math.min(this.downloadBytes / MACOS_IMAGE_BYTES * 100, 100),
            total: 100, type: ProgressType.Linear })
            .width('100%').color(PINE).backgroundColor('#DFEAE5')
          Text(`下载镜像 ${(this.downloadBytes / 1073741824).toFixed(2)} / ${IMAGE_GIB} GiB，请保持鸿果在前台。`)
            .id('macos-download-progress').fontSize(14).fontColor(SECONDARY)
          Button('取消下载').id('cancel-macos-download').height(44).width('100%')
            .fontColor(PINE).backgroundColor('#E3EFE9').onClick(() => this.cancelDownload())
        } else if (this.state.available && !isActive(this.state)) {
          Button(this.choosingDownload ? '正在选择保存位置…' : '下载 macOS 镜像')
            .id('download-macos').height(44).width('100%').fontSize(16)
            .fontColor(PINE).backgroundColor('#E3EFE9')
            .enabled(!this.picking && !this.choosingDownload).onClick(() => this.downloadImage())
        }
        if (this.downloadResult.length > 0) {
          Text(this.downloadResult).id('macos-download-result').fontSize(14).fontColor(SECONDARY)
        }
        if (this.error.length > 0) {
          Text(this.error).id('session-error').fontColor('#932B23').fontSize(15)
            .lineHeight(24).padding(14).width('100%').backgroundColor('#FFF1EC').borderRadius(12)
        } else if (this.state.status === -125) {
          Text('任务已停止').fontSize(15).fontColor(SECONDARY)
        }
      }.alignItems(HorizontalAlign.Start).padding(28).width('100%')
    }
    .constraintSize({ maxWidth: 590 }).width('100%').clip(true).borderRadius(24).backgroundColor(Color.White)
  }

  @Builder
  private Content() {
    Column() {
      if (this.state.mode === MacOperation.Desktop && isActive(this.state)) {
        MacPanel({ connected: this.state.connected, showing: this.state.frames > 0 || this.state.directPresenting,
          directCandidate: this.state.directCandidate, directPresenting: this.state.directPresenting,
          recovering: this.state.phase === 'gpu-restarting',
          connection: this.state.panelConnection, panelWidth: this.state.panelWidth,
          panelHeight: this.state.panelHeight, displayError: this.state.displayError,
          downloadsVisible: this.downloads, onDownloads: () => { this.downloads = true; } })
      } else {
        this.Header()
        Scroll() {
          Column() {
            this.SystemCard()
          }
          .width('100%').padding({ left: 18, right: 18, top: 20, bottom: 52 })
        }
        .layoutWeight(1).width('100%').align(Alignment.Center)
      }
    }
    .width('100%').height('100%').backgroundColor(PAPER)
  }

  build() {
    Stack() {
      this.Content()
      if (this.downloads) {
        MacDownloads({ backAction: this.backAction, onClose: () => { this.downloads = false; } })
      }
    }.width('100%').height('100%')
  }
}
