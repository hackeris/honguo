import { UIAbility, Want } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { CocoaWindowHost } from '../host/CocoaWindowHost';
import { DebugControl } from '../host/DebugControl';
import { DesktopWindow } from '../host/DesktopWindow';

export default class EntryAbility extends UIAbility {
  private readonly debugControl: DebugControl = new DebugControl();

  onCreate(want: Want): void {
    this.debugControl.accept(want, 'cold');
  }

  onNewWant(want: Want): void {
    this.debugControl.accept(want, 'hot');
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    CocoaWindowHost.attach(windowStage);
    DesktopWindow.attach(windowStage);
    windowStage.loadContent('pages/Index', (error) => {
      if (error.code !== 0) {
        hilog.error(0x0, 'DarwinCore', 'loadContent failed (%{public}d)', error.code);
      }
      this.debugControl.setupWindow(error.code, this.context.filesDir);
    });
  }

  onWindowStageDestroy(): void {
    this.debugControl.detachWindow();
    DesktopWindow.detach();
    CocoaWindowHost.detach();
  }
}
