import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import fixture, { CocoaWindowResult } from 'libdarwin_fixture.so';

export class CocoaWindowHost {
  private static stage?: window.WindowStage;
  private static child?: window.Window;

  static attach(stage: window.WindowStage): void {
    CocoaWindowHost.stage = stage;
  }

  static detach(): void {
    CocoaWindowHost.stage = undefined;
    CocoaWindowHost.child = undefined;
    fixture.discardCocoaApp();
  }

  static async open(bytes: Uint8Array, pixelsPerPoint: number): Promise<CocoaWindowResult> {
    const stage = CocoaWindowHost.stage;
    if (stage === undefined) {
      throw new Error('HarmonyOS 窗口未就绪');
    }
    if (CocoaWindowHost.child !== undefined) {
      throw new Error('macOS 窗口已打开');
    }
    const guest = fixture.launchCocoaApp(bytes);
    if (guest.stage !== 'ok') {
      return guest;
    }
    let child: window.Window | undefined;
    try {
      child = await stage.createSubWindow('HonguoCocoaWindow');
      const parent = stage.getMainWindowSync().getWindowProperties().windowRect;
      const width = Math.min(parent.width, Math.round(guest.width * pixelsPerPoint));
      const height = Math.min(parent.height, Math.round((guest.height + 42) * pixelsPerPoint));
      const x = Math.round(Math.max(0, Math.min(guest.x * pixelsPerPoint, parent.width - width)));
      const y = Math.round(Math.max(0, parent.height - height - guest.y * pixelsPerPoint));
      const storage = new LocalStorage();
      storage.setOrCreate('title', guest.title);
      storage.setOrCreate('closable', guest.closable);
      CocoaWindowHost.child = child;
      await child.resize(width, height);
      await child.moveWindowTo(x, y);
      await child.loadContent('pages/CocoaWindow', storage);
      await child.showWindow();
      const shown = child.getWindowProperties().windowRect;
      hilog.info(0x0, 'DarwinCore',
        'Cocoa window shown title=%{public}s guest=%{public}dx%{public}d main=%{public}d host=%{public}dx%{public}d',
        guest.title, guest.width, guest.height, guest.exitCode, shown.width, shown.height);
      return guest;
    } catch (error) {
      fixture.discardCocoaApp();
      CocoaWindowHost.child = undefined;
      if (child !== undefined) {
        await child.destroyWindow().catch(() => {
          hilog.error(0x0, 'DarwinCore', 'Cocoa window cleanup failed');
        });
      }
      throw new Error(`HarmonyOS 子窗口启动失败 ${error}`);
    }
  }

  static async close(): Promise<void> {
    const child = CocoaWindowHost.child;
    if (child === undefined) {
      return;
    }
    const guest = fixture.closeCocoaWindow();
    if (guest.visible) {
      return;
    }
    hilog.info(0x0, 'DarwinCore', 'Cocoa window close delegate=%{public}s',
      guest.closeCallback ? 'returned' : 'absent');
    try {
      await child.destroyWindow();
      CocoaWindowHost.child = undefined;
    } catch (error) {
      throw new Error(`HarmonyOS 子窗口关闭失败 ${error}`);
    }
  }
}
