import { KeyCode } from '@kit.InputKit';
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

enum Input {
  Touch = 1,
  Pointer,
  Keyboard,
  Scroll,
  Trackpad
}

// USB HID keyboard page 0x07, used by iDroid's IDKY records.
const specialKeys: Map<number, number> = new Map<number, number>([
  [KeyCode.KEYCODE_ENTER, 0x28], [KeyCode.KEYCODE_ESCAPE, 0x29], [KeyCode.KEYCODE_DEL, 0x2a],
  [KeyCode.KEYCODE_TAB, 0x2b], [KeyCode.KEYCODE_SPACE, 0x2c], [KeyCode.KEYCODE_MINUS, 0x2d],
  [KeyCode.KEYCODE_EQUALS, 0x2e], [KeyCode.KEYCODE_LEFT_BRACKET, 0x2f], [KeyCode.KEYCODE_RIGHT_BRACKET, 0x30],
  [KeyCode.KEYCODE_BACKSLASH, 0x31], [KeyCode.KEYCODE_SEMICOLON, 0x33], [KeyCode.KEYCODE_APOSTROPHE, 0x34],
  [KeyCode.KEYCODE_GRAVE, 0x35], [KeyCode.KEYCODE_COMMA, 0x36], [KeyCode.KEYCODE_PERIOD, 0x37],
  [KeyCode.KEYCODE_SLASH, 0x38], [KeyCode.KEYCODE_CAPS_LOCK, 0x39], [KeyCode.KEYCODE_INSERT, 0x49],
  [KeyCode.KEYCODE_MOVE_HOME, 0x4a], [KeyCode.KEYCODE_PAGE_UP, 0x4b], [KeyCode.KEYCODE_FORWARD_DEL, 0x4c],
  [KeyCode.KEYCODE_MOVE_END, 0x4d], [KeyCode.KEYCODE_PAGE_DOWN, 0x4e], [KeyCode.KEYCODE_DPAD_RIGHT, 0x4f],
  [KeyCode.KEYCODE_DPAD_LEFT, 0x50], [KeyCode.KEYCODE_DPAD_DOWN, 0x51], [KeyCode.KEYCODE_DPAD_UP, 0x52],
  [KeyCode.KEYCODE_CTRL_LEFT, 0xe0], [KeyCode.KEYCODE_SHIFT_LEFT, 0xe1], [KeyCode.KEYCODE_ALT_LEFT, 0xe2],
  [KeyCode.KEYCODE_META_LEFT, 0xe3], [KeyCode.KEYCODE_CTRL_RIGHT, 0xe4], [KeyCode.KEYCODE_SHIFT_RIGHT, 0xe5],
  [KeyCode.KEYCODE_ALT_RIGHT, 0xe6], [KeyCode.KEYCODE_META_RIGHT, 0xe7]
]);

function keyUsage(code: number): number {
  if (code >= KeyCode.KEYCODE_A && code <= KeyCode.KEYCODE_Z) return code - KeyCode.KEYCODE_A + 4;
  if (code === KeyCode.KEYCODE_0) return 0x27;
  if (code >= KeyCode.KEYCODE_1 && code <= KeyCode.KEYCODE_9) return code - KeyCode.KEYCODE_1 + 0x1e;
  if (code >= KeyCode.KEYCODE_F1 && code <= KeyCode.KEYCODE_F12) return code - KeyCode.KEYCODE_F1 + 0x3a;
  return specialKeys.get(code) ?? 0;
}

function clamp(v: number): number {
  return Math.max(0, Math.min(1, v));
}

@Component
export struct MacPanel {
  @Prop connected: boolean = false;
  @Prop showing: boolean = false;
  @Prop displayError: number = 0;
  @State private widthVp: number = 1;
  @State private heightVp: number = 1;
  @State private mode: Input = Input.Touch;
  private readonly surface: MacSurface = new MacSurface();
  private readonly pressed: Set<number> = new Set<number>();
  private readonly contacts: number[] = new Array<number>(10).fill(-1);
  private buttons: number = 0;
  private pointerX: number = 0;
  private pointerY: number = 0;

  aboutToDisappear(): void {
    this.release();
  }

  private pictureWidth(): number {
    return Math.min(this.widthVp, this.heightVp * 1.6);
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
    this.pointerX = clamp(event.x / this.pictureWidth());
    this.pointerY = clamp(event.y / (this.pictureWidth() / 1.6));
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
      const x = clamp(point.x / this.pictureWidth());
      const y = clamp(point.y / (this.pictureWidth() / 1.6));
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

  @Builder
  private ModeButton(label: string, kind: Input) {
    Button(label).focusable(false).fontSize(14).height(32).fontColor(Color.White)
      .backgroundColor(this.mode === kind ? '#267E69' : '#253833')
      .onClick(() => {
        this.release();
        this.mode = kind;
        this.focusPanel();
      })
  }

  build() {
    Column() {
      Row({ space: 8 }) {
        this.ModeButton('触屏', Input.Touch)
        this.ModeButton('触控板', Input.Trackpad)
        this.ModeButton('鼠标', Input.Pointer)
        Blank()
        Button('停止').id('stop-macos').focusable(false).height(32).fontSize(14).backgroundColor('#773C38')
          .onClick(() => {
            this.release();
            mac.stop();
          })
      }.width('100%').height(52).padding({ left: 14, right: 14 }).backgroundColor('#14211F')
      Stack() {
        Stack() {
          XComponent({ id: 'macos-display', type: XComponentType.SURFACE, controller: this.surface })
            .width('100%').height('100%').hitTestBehavior(HitTestMode.None)
          // A Row is a focus scope. With no focusable child, Tab skips it
          // and the toolbar can keep all subsequent keyboard events.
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
        }.width(this.pictureWidth()).height(this.pictureWidth() / 1.6)
      }
      .width('100%').layoutWeight(1)
      .onAreaChange((_old: Area, area: Area) => {
        this.widthVp = Math.max(1, Number(area.width));
        this.heightVp = Math.max(1, Number(area.height));
      })
    }
    .width('100%').height('100%').backgroundColor('#080D0C')
    .focusable(true).focusOnTouch(true)
    .onBlur(() => this.release())
    .onKeyEvent((ev: KeyEvent): boolean => this.handleKey(ev))
  }
}
