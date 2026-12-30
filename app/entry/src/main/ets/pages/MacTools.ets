// SPDX-License-Identifier: GPL-3.0-or-later
import { dockOffset, movedCenter } from '../host/DesktopGeometry';
import { Input } from '../host/DesktopTouch';

interface Action {
  icon?: Resource;
  label: string;
  id: string;
  active: boolean;
  tap: () => void;
}

@Component
export struct MacTools {
  @Prop areaWidth: number = 1;
  @Prop areaHeight: number = 1;
  @Prop mode: Input = Input.Touch;
  @Prop keyboard: boolean = false;
  @Prop composing: boolean = false;
  onIme: () => void = () => {};
  onMode: (mode: Input) => void = () => {};
  onKeyboard: () => void = () => {};
  onClipboard: () => void = () => {};
  onDownloads: () => void = () => {};
  onStop: () => void = () => {};

  @StorageProp('mac-fullscreen-available') private canToggle: boolean = false;
  @StorageProp('mac-fullscreen') private fullscreen: boolean = false;
  onToggle: () => void = () => {};
  @State private open: boolean = false;
  @State private x: number = AppStorage.get<number>('mac-tools-x') ?? 1;
  @State private y: number = AppStorage.get<number>('mac-tools-y') ?? 0.43;
  private startX: number = 0;
  private startY: number = 0;

  private count(): number {
    return this.canToggle ? 10 : 9;
  }

  private diameter(): number {
    return Math.max(24, Math.min(40, (this.areaWidth - 28) / this.count() - 4));
  }

  private barWidth(): number {
    return this.open ? this.count() * (this.diameter() + 4) + 8 : 44;
  }

  private barHeight(): number {
    return this.open ? this.diameter() + 12 : 44;
  }

  private left(): number {
    return dockOffset(this.x, this.areaWidth, this.barWidth());
  }

  private top(): number {
    return dockOffset(this.y, this.areaHeight, this.barHeight());
  }

  private rememberPosition(): void {
    AppStorage.setOrCreate('mac-tools-x', this.x);
    AppStorage.setOrCreate('mac-tools-y', this.y);
  }

  private select(mode: Input): void {
    this.onMode(mode);
    this.open = false;
  }

  @Builder
  private Tool(action: Action) {
    Button({ type: ButtonType.Circle }) {
      if (action.icon) {
        SymbolGlyph(action.icon).fontSize(21)
          .fontColor([action.active ? '#15272A' : (action.id === 'stop-macos' ? '#FFB9AD' : Color.White)])
      } else {
        Text('文').fontSize(19).fontWeight(FontWeight.Medium).fontColor(action.active ? '#15272A' : Color.White)
      }
    }
    .width(this.diameter()).height(this.diameter()).id(action.id)
    .focusable(false).accessibilityText(action.label)
    .backgroundColor(action.active ? '#8EE3CC' : Color.Transparent)
    .onClick(() => action.tap())
  }

  @Builder
  private Expanded() {
    Row({ space: 4 }) {
      this.Tool({ id: 'mac-touch', icon: $r('sys.symbol.hand_point_up_tap'), label: '触屏',
        active: this.mode === Input.Touch, tap: () => this.select(Input.Touch) })
      this.Tool({ id: 'mac-trackpad', icon: $r('sys.symbol.hand_draw'), label: '触控板',
        active: this.mode === Input.Trackpad, tap: () => this.select(Input.Trackpad) })
      this.Tool({ id: 'mac-pointer', icon: $r('sys.symbol.mouse'), label: '鼠标',
        active: this.mode === Input.Pointer, tap: () => this.select(Input.Pointer) })
      this.Tool({ id: 'mac-keyboard-toggle', icon: $r('sys.symbol.keyboard'),
        label: this.keyboard ? '隐藏键盘' : '显示键盘', active: this.keyboard, tap: () => {
          this.open = false;
          this.onKeyboard();
        } })
      this.Tool({ id: 'mac-ime', label: this.composing ? '关闭本机输入法' : '使用本机输入法',
        active: this.composing, tap: () => {
          this.open = false;
          this.onIme();
        } })
      this.Tool({ id: 'mac-clipboard', icon: $r('sys.symbol.text_clipboard'), label: '共享剪贴板',
        active: false, tap: () => {
          this.open = false;
          this.onClipboard();
        } })
      this.Tool({ id: 'mac-downloads', icon: $r('sys.symbol.folder'), label: '下载文件夹',
        active: false, tap: () => {
          this.open = false;
          this.onDownloads();
        } })
      if (this.canToggle) {
        this.Tool({ id: 'mac-fullscreen-toggle',
          icon: this.fullscreen ? $r('sys.symbol.exit_full_screen') : $r('sys.symbol.full_screen'),
          label: this.fullscreen ? '退出全屏' : '全屏', active: this.fullscreen, tap: () => {
            this.open = false;
            this.onToggle();
          } })
      }
      this.Tool({ id: 'stop-macos', icon: $r('sys.symbol.power'), label: '停止 macOS',
        active: false, tap: () => this.onStop() })
      this.Tool({ id: 'mac-tools-hide', icon: $r('sys.symbol.chevron_right'), label: '收起桌面工具',
        active: false, tap: () => { this.open = false; } })
    }.padding(6)
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Stack() {
        if (this.open) {
          this.Expanded()
        } else {
          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.chevron_left')).fontSize(23).fontColor([Color.White])
          }.id('mac-tools-show').accessibilityText('展开桌面工具').focusable(false)
          .width(44).height(44).backgroundColor(Color.Transparent)
          .onClick(() => { this.open = true; })
        }
      }
      .width(this.barWidth()).height(this.barHeight()).borderRadius(this.barHeight() / 2)
      .backgroundColor(this.open ? '#B321292C' : '#73000000')
      .shadow({ radius: 8, color: '#40000000', offsetY: 2 })
      .position({ x: this.left(), y: this.top() })
      .hitTestBehavior(HitTestMode.BLOCK_HIERARCHY).focusable(false)
      .gesture(PanGesture({ distance: 5 })
        .onActionStart(() => {
          this.startX = this.left() + this.barWidth() / 2;
          this.startY = this.top() + this.barHeight() / 2;
        })
        .onActionUpdate((e: GestureEvent) => {
          this.x = movedCenter(this.startX, e.offsetX, this.areaWidth, this.barWidth());
          this.y = movedCenter(this.startY, e.offsetY, this.areaHeight, this.barHeight());
        })
        .onActionEnd(() => this.rememberPosition())
        .onActionCancel(() => this.rememberPosition()))
    }
    .width('100%').height('100%').hitTestBehavior(HitTestMode.Transparent)
  }
}
