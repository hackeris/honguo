// SPDX-License-Identifier: GPL-3.0-or-later
import { DesktopWindow } from '../host/DesktopWindow';
import { DesktopIme } from '../host/DesktopIme';
import { image } from '@kit.ImageKit';
import { systemDateTime } from '@kit.BasicServicesKit';
import { keyUsage } from '../host/DesktopInput';
import { DesktopTouch, Input, Phase, restoreTouchMode, Sample, TouchMode } from '../host/DesktopTouch';
import { fitPanel, PanelSize } from '../host/DesktopGeometry';
import { MacTools } from './MacTools';
import { MacKeyboard } from './MacKeyboard';
import { MacClipboard } from './MacClipboard';
import mac from 'libhonguo.so';

PersistentStorage.persistProp<number>('macos-touch-mode', Input.Touch);

function nowNs(): number {
  return systemDateTime.getUptime(systemDateTime.TimeType.ACTIVE, true);
}

class MacSurface extends XComponentController {
  onSurfaceCreated(id: string): void {
    mac.surface(id, true);
  }

  onSurfaceChanged(id: string, _rect: SurfaceRect): void {
    mac.surface(id, true);
  }

  onSurfaceDestroyed(id: string): void {
    mac.surface(id, false);
  }
}

class MacGpuSurface extends XComponentController {
  onSurfaceCreated(id: string): void {
    mac.gpuSurface(id, true);
  }

  onSurfaceDestroyed(id: string): void {
    mac.gpuSurface(id, false);
  }
}

function clamp(v: number): number {
  return Math.max(0, Math.min(1, v));
}

@Component
export struct MacPanel {
  @Prop @Watch('resetInput') connected: boolean = false;
  @Prop @Watch('resetInput') connection: number = 0;
  @Prop panelWidth: number = 0;
  @Prop panelHeight: number = 0;
  @Prop showing: boolean = false;
  @Prop directCandidate: boolean = false;
  @Prop @Watch('syncCursor') directPresenting: boolean = false;
  @Prop recovering: boolean = false;
  @Prop displayError: number = 0;
  @Prop @Watch('downloadsChanged') downloadsVisible: boolean = false;
  onDownloads: () => void = () => {};
  @State private widthVp: number = 1;
  @State private heightVp: number = 1;
  @StorageLink('macos-touch-mode') private mode: TouchMode = Input.Touch;
  @State private keyboard: boolean = false;
  @State private clipboard: boolean = false;
  @State private composing: boolean = false;
  @State private cursorVisible: boolean = false;
  @State private cursorX: number = 0;
  @State private cursorY: number = 0;
  @State private cursorW: number = 0;
  @State private cursorH: number = 0;
  @State private cursorMap?: image.PixelMap = undefined;
  private cursorImgRev: number = 0;
  private cursorPosRev: number = -1;
  private cursorTimer: number = -1;
  private cursorActiveUntil: number = 0;
  private ime?: DesktopIme;
  private readonly surface: MacSurface = new MacSurface();
  private readonly gpuSurface: MacGpuSurface = new MacGpuSurface();
  private readonly pressed: Set<number> = new Set<number>();
  private touchOffset?: number;
  private readonly touchRouter: DesktopTouch = new DesktopTouch(
    (kind: Input, a: number, b: number, x: number, y: number, ns: number) => {
      this.send(kind, a, b, x, y, ns);
    }, () => mac.menuHeight(this.connection));
  private buttons: number = 0;

  aboutToAppear(): void {
    this.mode = restoreTouchMode(this.mode);
    DesktopWindow.show(true);
    this.syncCursor();
  }

  aboutToDisappear(): void {
    this.clearCursor();
    this.release();
    DesktopWindow.show(false);
  }

  private clearCursor(): void {
    if (this.cursorTimer >= 0) clearTimeout(this.cursorTimer);
    this.cursorTimer = -1;
    this.cursorMap?.release();
    this.cursorMap = undefined;
    this.cursorVisible = false;
    this.cursorImgRev = 0;
    this.cursorPosRev = -1;
  }

  private syncCursor(): void {
    if (this.directPresenting) this.scheduleCursor(0);
    else this.clearCursor();
  }

  private scheduleCursor(delayMs: number): void {
    if (!this.directPresenting) return;
    if (this.cursorTimer >= 0) clearTimeout(this.cursorTimer);
    this.cursorTimer = setTimeout(() => {
      this.cursorTimer = -1;
      const changed = this.pollCursor();
      const now = Date.now();
      if (changed) this.cursorActiveUntil = now + 500;
      this.scheduleCursor(now < this.cursorActiveUntil ? 16 : 250);
    }, delayMs);
  }

  private wakeCursor(): void {
    this.cursorActiveUntil = Date.now() + 500;
    if (this.directPresenting) this.scheduleCursor(8);
  }

  private pollCursor(): boolean {
    if (!this.connected || !this.showing) {
      if (this.cursorVisible) this.cursorVisible = false;
      return false;
    }
    const c = mac.cursor(this.cursorImgRev);
    if (!c.direct || !c.visible || c.pw <= 0 || c.ph <= 0 || c.w <= 0 || c.h <= 0) {
      if (this.cursorVisible) this.cursorVisible = false;
      return false;
    }
    let changed = false;
    if (c.pixels && c.imgW > 0 && c.imgH > 0) {
      try {
        const next = image.createPixelMapSync(c.pixels, {
          size: { width: c.imgW, height: c.imgH },
          pixelFormat: image.PixelMapFormat.RGBA_8888,
          editable: false
        });
        this.cursorMap?.release();
        this.cursorMap = next;
        this.cursorImgRev = c.imageRev;
        changed = true;
      } catch {
        // Ignore transient invalid cursor frames
      }
    }
    if (!this.cursorMap) return changed;
    if (c.posRev !== this.cursorPosRev || !this.cursorVisible) {
      const pic = this.picture();
      this.cursorX = c.x * pic.width / c.pw;
      this.cursorY = c.y * pic.height / c.ph;
      this.cursorW = Math.max(1, c.w * pic.width / c.pw);
      this.cursorH = Math.max(1, c.h * pic.height / c.ph);
      this.cursorPosRev = c.posRev;
      this.cursorVisible = true;
      changed = true;
    }
    return changed;
  }

  private picture(): PanelSize {
    return fitPanel(this.widthVp, this.heightVp, this.panelHeight ? this.panelWidth / this.panelHeight : 1.6);
  }

  private resetInput(): void {
    // A disconnect releases the old HID source in ikernel. Never replay
    // stale button or key events into the next panel connection.
    this.clearCursor();
    this.syncCursor();
    this.ime?.cancel();
    this.pressed.clear();
    this.buttons = 0;
    this.touchRouter.reset();
    this.touchOffset = undefined;
    this.keyboard = false;
    this.clipboard = false;
  }

  private toggleIme(): void {
    if (this.ime) {
      this.ime.finish();
      return;
    }
    if (!this.connected || !this.showing) return;
    this.release();
    this.keyboard = false;
    this.focusPanel();
    const expected = this.connection;
    this.ime = new DesktopIme(expected, this.getUIContext(), () => {
      for (let usage = 0xe0; usage <= 0xe7; ++usage) {
        if (this.pressed.has(usage)) return true;
      }
      return false;
    }, (drained: boolean) => {
      this.ime = undefined;
      this.composing = false;
      if (!drained) this.clearInput(expected);
    });
    this.composing = true;
    this.ime.start();
  }

  private send(kind: Input, a: number, b: number, x: number, y: number, ns: number): boolean {
    if (!this.ime) return mac.input(kind, a, b, x, y, ns, this.connection) === 0;
    const expected = this.connection;
    return this.ime.normal(() => mac.input(kind, a, b, x, y, ns, expected) === 0);
  }

  private downloadsChanged(): void {
    if (!this.downloadsVisible) this.focusPanel();
  }

  private handleKey(event: KeyEvent): boolean {
    if (this.downloadsVisible) return false;
    const usage = keyUsage(event.keyCode);
    if (this.clipboard) {
      if (usage !== 0x29) return false;
      if (event.type === KeyType.Down) this.closeClipboard();
      return true;
    }
    if (!usage || !this.connected) return false;
    if (event.type === KeyType.Down) {
      if (!this.pressed.has(usage) && this.send(Input.Keyboard, usage, 1, 0, 0, 0)) this.pressed.add(usage);
    } else if (this.pressed.delete(usage)) {
      this.send(Input.Keyboard, usage, 0, 0, 0, 0);
    }
    return true;
  }

  private mouse(event: MouseEvent): void {
    if (!this.connected) return;
    this.wakeCursor();
    const time = nowNs();
    this.touchRouter.pointerActivity();
    const bit: number = event.button === MouseButton.Left ? 1 : event.button === MouseButton.Right ? 2 :
      event.button === MouseButton.Middle ? 4 : event.button === MouseButton.Back ? 8 :
        event.button === MouseButton.Forward ? 16 : 0;
    if (event.action === MouseAction.Press) this.buttons |= bit;
    if (event.action === MouseAction.Release) this.buttons &= ~bit;
    const picture = this.picture();
    this.send(Input.Pointer, this.buttons, 1, clamp(event.x / picture.width), clamp(event.y / picture.height), time);
  }

  private point(phase: Phase, point: TouchObject, stamp: number, size: PanelSize): void {
    if (phase === Phase.Down && (point.x < 0 || point.y < 0 || point.x >= size.width || point.y >= size.height)) return;
    const sample: Sample = {
      id: point.id, time: Math.max(0, stamp + (this.touchOffset ?? 0)), x: point.x, y: point.y,
      u: clamp(point.x / size.width), v: clamp(point.y / size.height)
    };
    this.touchRouter.send(this.mode, phase, sample, this.buttons === 0);
  }

  private touch(event: TouchEvent): void {
    if (event.source === SourceType.Mouse || !this.connected) return;
    this.wakeCursor();
    if (event.type === TouchType.Cancel) {
      this.touchRouter.cancel(nowNs());
      return;
    }
    const size = this.picture();
    const phase = event.type === TouchType.Down ? Phase.Down : event.type === TouchType.Move ? Phase.Move : Phase.Up;
    if (!canIUse('SystemCapability.ArkUI.ArkUI.Full')) {
      // A reduced input API has no history or original sample clock.
      this.touchOffset = 0;
      const now = nowNs();
      for (const point of event.changedTouches) this.point(phase, point, now, size);
      return;
    }
    // Keep one clock offset across taps. Reanchoring each down would add
    // changes in UI dispatch delay to the guest's double-tap interval.
    if (this.touchOffset === undefined) {
      this.touchOffset = nowNs() - event.timestamp;
    }
    if (phase !== Phase.Down) {
      for (const old of event.getHistoricalPoints()) {
        this.point(Phase.Move, old.touchObject, old.timestamp, size);
      }
    }
    for (const point of event.changedTouches) this.point(phase, point, event.timestamp, size);
  }

  private clearInput(expected: number): void {
    this.pressed.clear();
    this.buttons = 0;
    this.touchRouter.reset();
    this.touchOffset = undefined;
    mac.input(Input.Release, 0, 0, 0, 0, nowNs(), expected);
  }

  private release(): void {
    if (this.ime) this.ime.cancel();
    else this.clearInput(this.connection);
  }

  private focusPanel(): void {
    try {
      this.getUIContext().getFocusController().requestFocus('macos-input');
    } catch {
      this.release();
    }
  }

  private closeClipboard(): void {
    this.clipboard = false;
    this.focusPanel();
  }

  build() {
    Stack() {
      Stack() {
        XComponent({ id: 'macos-display', type: XComponentType.SURFACE, controller: this.surface })
          .width('100%').height('100%').hitTestBehavior(HitTestMode.None)
        if (this.directCandidate) {
          XComponent({ id: 'macos-gpu-display', type: XComponentType.SURFACE, controller: this.gpuSurface })
            .width('100%').height('100%').hitTestBehavior(HitTestMode.None)
            .opacity(this.directPresenting ? 1 : 0)
        }
        if (this.cursorVisible && this.cursorMap && this.cursorW > 0 && this.cursorH > 0) {
          Image(this.cursorMap)
            .width(this.cursorW)
            .height(this.cursorH)
            .position({ x: this.cursorX, y: this.cursorY })
            .objectFit(ImageFit.Fill)
            .hitTestBehavior(HitTestMode.None)
        }
        Text('').width('100%').height('100%').id('macos-input')
          .focusable(true).defaultFocus(true)
          .onAppear(() => this.focusPanel())
          .onTouch((ev: TouchEvent) => {
            this.touch(ev);
            // Moving focus while a finger is down can cancel its gesture.
            if (ev.type === TouchType.Up && ev.source !== SourceType.Mouse) this.focusPanel();
          })
          .onMouse((ev: MouseEvent) => {
            this.mouse(ev);
            if (ev.action === MouseAction.Release) this.focusPanel();
          })
          .onAxisEvent((ev: AxisEvent) => {
            if (this.connected) {
              this.send(Input.Scroll, 0, 0, ev.getHorizontalAxisValue(), ev.getVerticalAxisValue(), nowNs());
            }
          })
        if (this.recovering || !this.showing || !this.connected || this.displayError !== 0) {
          Column({ space: 16 }) {
            LoadingProgress().width(36).height(36).color('#95D9C9')
            Text(this.recovering ? '图形服务已退出，正在重新启动桌面' :
              this.displayError ? '显示连接异常（' + this.displayError + '），正在重试' :
              this.connected ? '等待 macOS 的首帧画面' : '正在启动 macOS 系统服务')
              .fontColor(Color.White).fontSize(16)
          }.hitTestBehavior(HitTestMode.None)
        }
      }.width(this.picture().width).height(this.picture().height)

      if (this.keyboard && this.connected) {
        MacKeyboard({ connection: this.connection, areaWidth: this.widthVp, areaHeight: this.heightVp, onClose: () => {
          this.keyboard = false;
          this.focusPanel();
        } })
      }

      MacTools({
        areaWidth: this.widthVp, areaHeight: this.heightVp, mode: this.mode, keyboard: this.keyboard,
        composing: this.composing, onIme: () => this.toggleIme(),
        onMode: (kind: TouchMode) => {
          this.release();
          this.mode = kind;
          this.focusPanel();
        },
        onKeyboard: () => {
          const toggle = (): void => {
            this.keyboard = !this.keyboard;
            this.focusPanel();
          };
          if (this.ime) this.ime.finish(toggle);
          else toggle();
        },
        onClipboard: () => {
          this.release();
          this.keyboard = false;
          this.clipboard = this.connected;
        },
        onDownloads: () => {
          this.release();
          this.keyboard = false;
          this.onDownloads();
        },
        onToggle: () => {
          this.release();
          DesktopWindow.toggle().then(() => this.focusPanel());
        },
        onStop: () => {
          this.release();
          mac.stop();
        }
      })
      if (this.clipboard && this.connected) {
        MacClipboard({ connection: this.connection, panelWidth: this.widthVp, panelHeight: this.heightVp,
          onClose: () => this.closeClipboard() })
      }
    }
    .width('100%').height('100%').backgroundColor('#080D0C')
    .onAreaChange((_old: Area, area: Area) => {
      this.widthVp = Math.max(1, Number(area.width));
      this.heightVp = Math.max(1, Number(area.height));
    })
    .focusable(true)
    .onBlur(() => this.release())
    .onKeyEvent((ev: KeyEvent): boolean => this.handleKey(ev))
  }
}
