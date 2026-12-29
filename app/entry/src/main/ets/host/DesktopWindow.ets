// SPDX-License-Identifier: GPL-3.0-or-later
import { display, window } from '@kit.ArkUI';
import { deviceInfo } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { guestSize, PanelSize } from './DesktopGeometry';

// Scope changes to the main window showing the desktop. Requests are
// serialized so a rapid stop/start cannot restore the bars over a new boot.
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

  private constructor(target: window.Window) {
    this.target = target;
  }

  static attach(stage: window.WindowStage): void {
    try {
      DesktopWindow.main = stage.getMainWindowSync();
    } catch {
      DesktopWindow.detach();
      hilog.warn(0x0, 'HonguoWindow', 'Main window is not available');
    }
  }

  static detach(): void {
    DesktopWindow.main = undefined;
    DesktopWindow.active = undefined;
  }

  static size(): PanelSize {
    try {
      const main = DesktopWindow.main;
      const screen = main ? display.getDisplayByIdSync(main.getWindowProperties().displayId) :
        display.getDefaultDisplaySync();
      return guestSize(screen.width, screen.height);
    } catch {
      return guestSize(0, 0);
    }
  }

  static show(visible: boolean): Promise<void> {
    const target = DesktopWindow.main;
    if (!target) return Promise.resolve();
    DesktopWindow.transition = DesktopWindow.transition.then(async () => {
      if (target !== DesktopWindow.main) return;
      if (visible && !DesktopWindow.active) {
        const session = new DesktopWindow(target);
        DesktopWindow.active = session;
        await session.enter();
      } else if (!visible && DesktopWindow.active) {
        const session = DesktopWindow.active;
        DesktopWindow.active = undefined;
        await session.leave();
      }
    }).catch(() => {
      hilog.warn(0x0, 'HonguoWindow', 'Desktop window changed during a layout request');
    });
    return DesktopWindow.transition;
  }

  private async bars(name: window.SpecificSystemBar, show: boolean): Promise<boolean> {
    if (this.target !== DesktopWindow.main) return false;
    if (deviceInfo.deviceType === 'tablet') {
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
    let navigationVisible = true;
    try {
      const props = this.target.getWindowProperties();
      this.priorLayout = props.isLayoutFullScreen;
      this.priorFull = props.isFullScreen;
    } catch {
      return;
    }
    try {
      this.priorStatus = this.target.getWindowStatus();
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
      navigationVisible = area.bottomRect.height > 0 || area.leftRect.width > 0 || area.rightRect.width > 0;
    } catch {
      // The launcher's standard window normally has the navigation indicator.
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
    if (navigationVisible) this.navigationChanged = await this.bars('navigationIndicator', false);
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
      } catch {
        hilog.warn(0x0, 'HonguoWindow', 'Unable to restore window mode');
      }
      return;
    }
    if (this.navigationChanged) await this.bars('navigationIndicator', true);
    if (this.statusChanged) await this.bars('status', true);
    if (this.layoutChanged && this.target === DesktopWindow.main) {
      try {
        await this.target.setWindowLayoutFullScreen(this.priorLayout);
      } catch {
        hilog.warn(0x0, 'HonguoWindow', 'Unable to restore window layout');
      }
    }
  }
}
