import { UIAbility } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { CocoaWindowHost } from '../host/CocoaWindowHost';

export default class EntryAbility extends UIAbility {
  onWindowStageCreate(windowStage: window.WindowStage): void {
    CocoaWindowHost.attach(windowStage);
    windowStage.loadContent('pages/Index', (error) => {
      if (error.code !== 0) {
        hilog.error(0x0, 'DarwinCore', 'loadContent failed (%{public}d)', error.code);
      }
    });
  }

  onWindowStageDestroy(): void {
    CocoaWindowHost.detach();
  }
}
