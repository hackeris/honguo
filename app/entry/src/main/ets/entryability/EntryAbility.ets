import { UIAbility, Want } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import mac from 'libhonguo.so';
import { CocoaWindowHost } from '../host/CocoaWindowHost';
import { DebugControl } from '../host/DebugControl';
import { DesktopWindow } from '../host/DesktopWindow';

export default class EntryAbility extends UIAbility {
  private readonly debugControl: DebugControl = new DebugControl();
  private mainWindow?: window.Window;
  private active: boolean = false;
  private showing: boolean = true;
  private readonly visibility = (visible: boolean): void => {
    this.showing = visible;
    mac.foreground(this.active && visible);
  };

  onCreate(want: Want): void {
    this.debugControl.accept(want, 'cold');
  }

  onNewWant(want: Want): void {
    this.debugControl.accept(want, 'hot');
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    CocoaWindowHost.attach(windowStage);
    DesktopWindow.attach(windowStage);
    // The Pad can hide the window while keeping the Ability active.
    // Visibility also covers hiding behind the home screen in this mode.
    this.showing = true;
    try {
      this.mainWindow = windowStage.getMainWindowSync();
      this.mainWindow.on('windowVisibilityChange', this.visibility);
    } catch {
      this.mainWindow = undefined;
    }
    mac.foreground(this.active);
    windowStage.loadContent('pages/Index', (error) => {
      if (error.code !== 0) {
        hilog.error(0x0, 'DarwinCore', 'loadContent failed (%{public}d)', error.code);
      }
      this.debugControl.setupWindow(error.code, this.context.filesDir);
    });
  }

  onForeground(): void {
    this.active = true;
    mac.foreground(this.showing);
  }

  onBackground(): void {
    this.active = false;
    mac.foreground(false);
  }

  onWindowStageDestroy(): void {
    this.showing = false;
    mac.foreground(false);
    try {
      this.mainWindow?.off('windowVisibilityChange', this.visibility);
    } catch {
      // The main window may already have been destroyed.
    }
    this.mainWindow = undefined;
    this.debugControl.detachWindow();
    DesktopWindow.detach();
    CocoaWindowHost.detach();
  }
}
