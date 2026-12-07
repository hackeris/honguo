import { Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { BUILD_MODE_NAME, DEBUG, VERSION_NAME } from 'BuildProfile';
import fixture from 'libdarwin_fixture.so';

export const DEBUG_CONTROL_ENABLED: boolean = DEBUG && String(BUILD_MODE_NAME) === 'debug';

type DebugCommand = 'status' | 'cli' | 'memory' | 'darling' | 'darling-ipc';
type DebugLaunch = 'cold' | 'hot';

interface DebugRequest {
  id: string;
  command: DebugCommand;
  launch: DebugLaunch;
  trace: boolean;
}

export class DebugControl {
  private pending?: DebugRequest;
  private windowStatus?: number;
  private filesDir: string = '';
  private running: boolean = false;

  accept(want: Want, launch: DebugLaunch): void {
    if (!DEBUG_CONTROL_ENABLED) {
      return;
    }

    const rawCommand = want.parameters?.honguoCommand;
    if (rawCommand === undefined) {
      return;
    }
    const id = want.parameters?.honguoRequestId;
    if (typeof id !== 'string' || !/^[a-zA-Z0-9_-]{1,48}$/.test(id)) {
      hilog.warn(0x0, 'HonguoDebug', 'id=- command=- launch=%{public}s phase=result status=-22 stage=request-id', launch);
      return;
    }
    if (typeof rawCommand !== 'string' || (rawCommand !== 'status' && rawCommand !== 'cli' &&
      rawCommand !== 'memory' && rawCommand !== 'darling' && rawCommand !== 'darling-ipc')) {
      hilog.warn(0x0, 'HonguoDebug',
        'id=%{public}s command=- launch=%{public}s phase=result status=-22 stage=unknown-command', id, launch);
      return;
    }

    const request: DebugRequest = {
      id: id,
      command: rawCommand as DebugCommand,
      launch: launch,
      trace: want.parameters?.honguoDarlingTrace === true
    };
    if (this.pending !== undefined || this.running) {
      this.log(request, 'result', -16, 'busy', '');
      return;
    }
    this.pending = request;
    this.dispatch();
  }

  setupWindow(status: number, filesDir: string): void {
    this.windowStatus = status;
    this.filesDir = filesDir;
    this.dispatch();
  }

  detachWindow(): void {
    this.windowStatus = undefined;
    if (this.pending !== undefined) {
      this.log(this.pending, 'result', -125, 'window-detached', '');
      this.pending = undefined;
    }
  }

  private dispatch(): void {
    const request = this.pending;
    const status = this.windowStatus;
    if (request === undefined || status === undefined) {
      return;
    }

    this.pending = undefined;
    if (status !== 0) {
      this.log(request, 'result', status, 'window-load', '');
      return;
    }
    this.running = true;
    this.run(request);
  }

  private async run(request: DebugRequest): Promise<void> {
    this.log(request, 'start', 0, 'dispatch', '');
    try {
      switch (request.command) {
        case 'status':
          this.log(request, 'result', 0, 'ready',
            `build=${BUILD_MODE_NAME} version=${VERSION_NAME} memory=${fixture.isDarlingMemoryProbeEnabled()}` +
            ` darling=${fixture.isDarlingBootEnabled()}`);
          break;
        case 'cli': {
          const result = fixture.runBuiltInCli('Honguo CLI');
          const status = result.stage === 'ok' ? result.exitCode : (result.errno || -1);
          this.log(request, 'result', status, result.stage, `stdout=${result.stdout}`);
          break;
        }
        case 'memory': {
          const result = await fixture.runDarlingMemoryProbe();
          this.log(request, 'result', result.status, result.stage,
            `checks=${result.checks} server=${result.serverPid} target=${result.targetPid}`);
          break;
        }
        case 'darling':
        case 'darling-ipc': {
          if (!fixture.isDarlingBootEnabled()) {
            this.log(request, 'result', -38, 'sandbox-engine-unavailable', '');
            break;
          }
          const result = request.command === 'darling-ipc' ?
            await fixture.runDarlingIpc(this.filesDir, request.id, request.trace) :
            await fixture.runDarlingBoot(this.filesDir, request.id, request.trace);
          this.log(request, 'result', result.status, result.stage,
            `exit=${result.exitCode} signal=${result.signal} cleanup=${result.cleanup} killed=${result.killed}` +
            ` output=${result.output}`);
          break;
        }
      }
    } catch (error) {
      this.log(request, 'result', -1, 'exception', String(error));
    } finally {
      this.running = false;
    }
  }

  private log(request: DebugRequest, phase: string, status: number, stage: string, details: string): void {
    hilog.info(0x0, 'HonguoDebug',
      'id=%{public}s command=%{public}s launch=%{public}s phase=%{public}s status=%{public}d stage=%{public}s %{public}s',
      request.id, request.command, request.launch, phase, status, stage, details);
  }
}
