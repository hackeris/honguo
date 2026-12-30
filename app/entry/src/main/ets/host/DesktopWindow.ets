// SPDX-License-Identifier: GPL-3.0-or-later
import { display, window } from '@kit.ArkUI';
import { deviceInfo } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { GuestPanel, guestSize, physicalDpi } from './DesktopGeometry';

// Scope changes to the main window showing the desktop. Requests are
// serialized so a rapid stop/start cannot restore the bars over a new boot.
enum WindowRequest {
  Enter,
  Leave,
  Toggle
}

export class DesktopWindow {
  private static main?: window.Window;
  private static transition: Promise<void> = Promise.resolve();
  private static active?: DesktopWindow;
  private target: window.Window;
  private priorLayout: boolean = false;
  private priorStatus: window.WindowStatusType = window.WindowStatusType.UNDEFINED;
  private priorFull: boolean = false;
  private maximized: boolean = false;
  private layoutChanged: boolean = false;
  private statusChanged: boolean = false;
  private navigationChanged: boolean = false;
  private indicatorChanged: boolean = false;
  private decorationChanged: boolean = false;
  private canReenter: boolean = false;
  private readonly statusChange = (status: window.WindowStatusType): void => {
    this.publish(status);
  };

  private constructor(target: window.Window) {
    this.target = target;
  }

  static isFocused(): boolean {
    try {
      return DesktopWindow.main?.isFocused() ?? false;
    } catch {
      return false;
    }
  }

  static attach(stage: window.WindowStage): void {
    try {
      const main = stage.getMainWindowSync();
      if (DesktopWindow.main && DesktopWindow.main !== main) DesktopWindow.detach();
      DesktopWindow.main = main;
    } catch {
      DesktopWindow.detach();
      hilog.warn(0x0, 'HonguoWindow', 'Main window is not available');
    }
  }

  static detach(): void {
    DesktopWindow.active?.listen(false);
    DesktopWindow.main = undefined;
    DesktopWindow.active = undefined;
  }

  static size(mode: string = 'auto'): GuestPanel {
    try {
      const main = DesktopWindow.main;
      const screen = main ? display.getDisplayByIdSync(main.getWindowProperties().displayId) :
        display.getDefaultDisplaySync();
      return guestSize(screen.width, screen.height, physicalDpi(screen.xDPI, screen.yDPI, screen.densityDPI), mode);
    } catch {
      return guestSize(0, 0);
    }
  }

  static show(visible: boolean): Promise<void> {
    return DesktopWindow.request(visible ? WindowRequest.Enter : WindowRequest.Leave);
  }

  static toggle(): Promise<void> {
    return DesktopWindow.request(WindowRequest.Toggle);
  }

  private static request(request: WindowRequest): Promise<void> {
    const target = DesktopWindow.main;
    if (!target) return Promise.resolve();
    DesktopWindow.transition = DesktopWindow.transition.then(async () => {
      if (target !== DesktopWindow.main) return;
      if (request === WindowRequest.Enter && !DesktopWindow.active) {
        const session = new DesktopWindow(target);
        DesktopWindow.active = session;
        session.listen(true);
        await session.enter();
        session.publish(session.status());
      } else if (request === WindowRequest.Leave && DesktopWindow.active) {
        const session = DesktopWindow.active;
        session.listen(false);
        DesktopWindow.active = undefined;
        await session.leave();
      } else if (request === WindowRequest.Toggle && DesktopWindow.active) {
        const session = DesktopWindow.active;
        const status = session.status();
        if (status === window.WindowStatusType.SPLIT_SCREEN) return;
        if (session.immersive(status)) {
          await session.leave();
        } else {
          await session.enter();
        }
        session.publish(session.status());
      }
    }).catch(() => {
      hilog.warn(0x0, 'HonguoWindow', 'Desktop window changed during a layout request');
    });
    return DesktopWindow.transition;
  }

  private listen(start: boolean): void {
    try {
      if (start) this.target.on('windowStatusChange', this.statusChange);
      else this.target.off('windowStatusChange', this.statusChange);
    } catch {
      // Some tablets only implement the system bar controls.
    }
    if (!start) {
      AppStorage.setOrCreate('mac-fullscreen-available', false);
      AppStorage.setOrCreate('mac-fullscreen', false);
    }
  }

  private status(): window.WindowStatusType {
    try {
      return this.target.getWindowStatus();
    } catch {
      return window.WindowStatusType.UNDEFINED;
    }
  }

  private immersive(status: window.WindowStatusType): boolean {
    if (this.maximized) return status === window.WindowStatusType.FULL_SCREEN;
    return this.layoutChanged || this.statusChanged || this.navigationChanged ||
      this.indicatorChanged || this.decorationChanged;
  }

  private publish(status: window.WindowStatusType): void {
    if (DesktopWindow.active !== this || this.target !== DesktopWindow.main) return;
    const full = this.immersive(status) && status !== window.WindowStatusType.SPLIT_SCREEN;
    const windowed = status === window.WindowStatusType.FLOATING || status === window.WindowStatusType.MAXIMIZE;
    AppStorage.setOrCreate('mac-fullscreen-available',
      status !== window.WindowStatusType.SPLIT_SCREEN && (full || windowed || this.canReenter));
    AppStorage.setOrCreate('mac-fullscreen', full);
  }

  private async bars(name: window.SpecificSystemBar, show: boolean): Promise<boolean> {
    if (this.target !== DesktopWindow.main) return false;
    if (deviceInfo.deviceType === deviceInfo.DeviceTypes.TYPE_TABLET &&
      canIUse('SystemCapability.Window.SessionManager')) {
      try {
        await this.target.setSpecificSystemBarEnabled(name, show, false);
        return true;
      } catch {
        return false;
      }
    }
    return false;
  }

  private async enter(): Promise<void> {
    let indicatorVisible = true;
    let navigationVisible = false;
    this.maximized = false;
    try {
      const props = this.target.getWindowProperties();
      this.priorLayout = props.isLayoutFullScreen;
      this.priorFull = props.isFullScreen;
    } catch {
      return;
    }
    try {
      this.priorStatus = this.status();
      if (this.priorStatus === window.WindowStatusType.FLOATING ||
        this.priorStatus === window.WindowStatusType.MAXIMIZE) {
        await this.target.maximize(window.MaximizePresentation.ENTER_IMMERSIVE_DISABLE_TITLE_AND_DOCK_HOVER);
        this.maximized = true;
        return;
      }
    } catch {
      // Tablets can expose only layout and system bar controls.
    }
    if (deviceInfo.deviceType === deviceInfo.DeviceTypes.TYPE_2IN1 ||
      this.priorStatus === window.WindowStatusType.SPLIT_SCREEN || this.target !== DesktopWindow.main) return;
    try {
      const area = this.target.getWindowAvoidArea(window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR);
      indicatorVisible = area.bottomRect.height > 0 || area.leftRect.width > 0 || area.rightRect.width > 0;
    } catch {
      // The launcher's standard window normally has the navigation indicator.
    }
    try {
      const area = this.target.getWindowAvoidArea(window.AvoidAreaType.TYPE_SYSTEM);
      navigationVisible = !indicatorVisible &&
        (area.bottomRect.height > 0 || area.leftRect.width > 0 || area.rightRect.width > 0);
    } catch {
      // No separate three-button navigation bar.
    }
    try {
      if (this.target.getWindowDecorVisible()) {
        this.target.setWindowDecorVisible(false);
        this.decorationChanged = true;
      }
    } catch {
      // No independently configurable caption.
    }
    if (!this.priorLayout) {
      try {
        await this.target.setWindowLayoutFullScreen(true);
        this.layoutChanged = true;
      } catch {
        hilog.warn(0x0, 'HonguoWindow', 'Full-screen layout is unavailable');
      }
    }
    if (!this.priorFull) this.statusChanged = await this.bars('status', false);
    if (navigationVisible) this.navigationChanged = await this.bars('navigation', false);
    if (indicatorVisible) this.indicatorChanged = await this.bars('navigationIndicator', false);
    this.canReenter = this.immersive(this.status());
  }

  private async leave(): Promise<void> {
    if (this.target !== DesktopWindow.main) return;
    if (this.maximized) {
      try {
        // The user may have already left full screen from the system menu.
        if (this.target.getWindowStatus() !== window.WindowStatusType.FULL_SCREEN) return;
        if (this.priorStatus === window.WindowStatusType.MAXIMIZE) {
          await this.target.maximize(window.MaximizePresentation.EXIT_IMMERSIVE);
        } else {
          await this.target.recover();
        }
        this.maximized = false;
      } catch {
        hilog.warn(0x0, 'HonguoWindow', 'Unable to restore window mode');
      }
      return;
    }
    if (this.indicatorChanged && await this.bars('navigationIndicator', true)) this.indicatorChanged = false;
    if (this.navigationChanged && await this.bars('navigation', true)) this.navigationChanged = false;
    if (this.statusChanged && await this.bars('status', true)) this.statusChanged = false;
    if (this.layoutChanged && this.target === DesktopWindow.main) {
      try {
        await this.target.setWindowLayoutFullScreen(this.priorLayout);
        this.layoutChanged = false;
      } catch {
        hilog.warn(0x0, 'HonguoWindow', 'Unable to restore window layout');
      }
    }
    if (this.decorationChanged && this.target === DesktopWindow.main) {
      try {
        this.target.setWindowDecorVisible(true);
        this.decorationChanged = false;
      } catch {
        hilog.warn(0x0, 'HonguoWindow', 'Unable to restore window decoration');
      }
    }
  }
}
