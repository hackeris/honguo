// SPDX-License-Identifier: GPL-3.0-or-later
import { DesktopWindow } from '../host/DesktopWindow';
import { Input, keyUsage } from '../host/DesktopInput';
import { fitPanel, PanelSize } from '../host/DesktopGeometry';
import { MacTools } from './MacTools';
import { MacKeyboard } from './MacKeyboard';
import mac from 'libhonguo.so';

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
  @Prop displayError: number = 0;
  @State private widthVp: number = 1;
  @State private heightVp: number = 1;
  @State private mode: Input = Input.Pointer;
  @State private keyboard: boolean = false;
  private readonly surface: MacSurface = new MacSurface();
  private readonly pressed: Set<number> = new Set<number>();
  private readonly contacts: number[] = new Array<number>(10).fill(-1);
  private buttons: number = 0;
  private pointerX: number = 0;
  private pointerY: number = 0;

  aboutToAppear(): void {
    DesktopWindow.show(true);
  }

  aboutToDisappear(): void {
    this.release();
    DesktopWindow.show(false);
  }

  private picture(): PanelSize {
    return fitPanel(this.widthVp, this.heightVp, this.panelHeight ? this.panelWidth / this.panelHeight : 1.6);
  }

  private resetInput(): void {
    // A disconnect releases the old HID source in ikernel. Never replay
    // stale button or key events into the next panel connection.
    this.pressed.clear();
    this.buttons = 0;
    this.contacts.fill(-1);
    this.keyboard = false;
  }

  private handleKey(event: KeyEvent): boolean {
    const usage = keyUsage(event.keyCode);
    if (!usage || !this.connected) return false;
    if (event.type === KeyType.Down) {
      if (!this.pressed.has(usage) && mac.input(Input.Keyboard, usage, 1, 0, 0) === 0) this.pressed.add(usage);
    } else if (this.pressed.delete(usage)) {
      mac.input(Input.Keyboard, usage, 0, 0, 0);
    }
    return true;
  }

  private mouse(event: MouseEvent): void {
    const bit: number = event.button === MouseButton.Left ? 1 : event.button === MouseButton.Right ? 2 :
      event.button === MouseButton.Middle ? 4 : 0;
    if (event.action === MouseAction.Press) this.buttons |= bit;
    if (event.action === MouseAction.Release) this.buttons &= ~bit;
    const picture = this.picture();
    this.pointerX = clamp(event.x / picture.width);
    this.pointerY = clamp(event.y / picture.height);
    mac.input(Input.Pointer, this.buttons, 1, this.pointerX, this.pointerY);
  }

  private touch(event: TouchEvent): void {
    if (event.source === SourceType.Mouse || !this.connected) return;
    if (event.type === TouchType.Cancel) {
      this.release();
      return;
    }
    const phase = event.type === TouchType.Down ? 0 : event.type === TouchType.Move ? 1 : 2;
    for (const point of event.changedTouches) {
      let slot = this.contacts.indexOf(point.id);
      if (phase === 0 && slot === -1) slot = this.contacts.indexOf(-1);
      if (slot < 0) continue;
      this.contacts[slot] = phase === 2 ? -1 : point.id;
      const picture = this.picture();
      const x = clamp(point.x / picture.width);
      const y = clamp(point.y / picture.height);
      if (this.mode === Input.Pointer) {
        if (slot !== 0) continue;
        this.pointerX = x;
        this.pointerY = y;
        this.buttons = phase === 2 ? 0 : 1;
        mac.input(Input.Pointer, this.buttons, 1, x, y);
      } else {
        mac.input(this.mode, slot, phase, x, y);
      }
    }
  }

  private release(): void {
    this.pressed.forEach((usage: number) => { mac.input(Input.Keyboard, usage, 0, 0, 0); });
    this.pressed.clear();
    if (this.buttons) mac.input(Input.Pointer, 0, 1, this.pointerX, this.pointerY);
    this.buttons = 0;
    for (let i = 0; i < this.contacts.length; ++i) {
      if (this.contacts[i] >= 0 && this.mode !== Input.Pointer) mac.input(this.mode, i, 3, 0, 0);
      this.contacts[i] = -1;
    }
  }

  private focusPanel(): void {
    try {
      this.getUIContext().getFocusController().requestFocus('macos-input');
    } catch {
      this.release();
    }
  }

  build() {
    Stack() {
      Stack() {
        XComponent({ id: 'macos-display', type: XComponentType.SURFACE, controller: this.surface })
          .width('100%').height('100%').hitTestBehavior(HitTestMode.None)
        Text('').width('100%').height('100%').id('macos-input')
          .focusable(true).defaultFocus(true).focusOnTouch(true)
          .onAppear(() => this.focusPanel())
          .onTouch((ev: TouchEvent) => {
            if (ev.type === TouchType.Down) this.focusPanel();
            this.touch(ev);
          })
          .onMouse((ev: MouseEvent) => {
            if (ev.action === MouseAction.Press) this.focusPanel();
            this.mouse(ev);
          })
          .onAxisEvent((ev: AxisEvent) => {
            mac.input(Input.Scroll, 0, 0, ev.getHorizontalAxisValue(), ev.getVerticalAxisValue());
          })
        if (!this.showing || !this.connected || this.displayError !== 0) {
          Column({ space: 16 }) {
            LoadingProgress().width(36).height(36).color('#95D9C9')
            Text(this.displayError ? '显示连接异常（' + this.displayError + '），正在重试' :
              this.connected ? '等待 macOS 的首帧画面' : '正在启动 macOS 系统服务')
              .fontColor(Color.White).fontSize(16)
          }.hitTestBehavior(HitTestMode.None)
        }
      }.width(this.picture().width).height(this.picture().height)

      if (this.keyboard && this.connected) {
        MacKeyboard({ areaWidth: this.widthVp, areaHeight: this.heightVp, onClose: () => {
          this.keyboard = false;
          this.focusPanel();
        } })
      }

      MacTools({
        areaWidth: this.widthVp, areaHeight: this.heightVp, mode: this.mode, keyboard: this.keyboard,
        onMode: (kind: Input) => {
          this.release();
          this.mode = kind;
          this.focusPanel();
        },
        onKeyboard: () => {
          this.keyboard = !this.keyboard;
          this.focusPanel();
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
    }
    .width('100%').height('100%').backgroundColor('#080D0C')
    .onAreaChange((_old: Area, area: Area) => {
      this.widthVp = Math.max(1, Number(area.width));
      this.heightVp = Math.max(1, Number(area.height));
    })
    .focusable(true).focusOnTouch(true)
    .onBlur(() => this.release())
    .onKeyEvent((ev: KeyEvent): boolean => this.handleKey(ev))
  }
}
