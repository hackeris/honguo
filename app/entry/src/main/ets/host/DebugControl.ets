import { Want } from '@kit.AbilityKit';
import { PANEL_MODES } from './DesktopGeometry';
import { DesktopWindow } from './DesktopWindow';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { BUILD_MODE_NAME, DEBUG, VERSION_NAME } from 'BuildProfile';
import fixture from 'libdarwin_fixture.so';
import mac, { DesktopOptions, MemoryLimits, SessionReport } from 'libhonguo.so';
import { installMac, isActive, MacOperation } from './MacSession';

export const DEBUG_CONTROL_ENABLED: boolean = DEBUG && String(BUILD_MODE_NAME) === 'debug';

type DebugCommand = 'status' | 'cli' | 'memory' | 'darling' | 'darling-ipc' | 'ikernel-host' |
  'ikernel-cli' | 'ikernel-gpu' | 'macos-echo' | 'macos-shell' | 'macos-metal' | 'macos-install' | 'macos-desktop' | 'macos-limits' | 'macos-stacks' | 'macos-stop';
type DebugLaunch = 'cold' | 'hot';

interface DebugRequest {
  id: string;
  command: DebugCommand;
  launch: DebugLaunch;
  trace: boolean;
  limits?: DesktopOptions;
  resolution?: string;
}

function unsignedValue(raw: Object | undefined): number | undefined {
  if (raw === undefined) return undefined;
  if (typeof raw !== 'string' && typeof raw !== 'number') return -1;
  const text = String(raw);
  if (!/^(0|[1-9][0-9]{0,9})$/.test(text)) return -1;
  const n = Number(text);
  return n <= 2147483647 ? n : -1;
}

function describeLimits(report: SessionReport): string {
  return `revision=${report.limitRevision} minFreeMiB=${report.minFreeMiB} minAvailableMiB=${report.minAvailableMiB}` +
    ` maxPageTablesMiB=${report.maxPageTablesMiB} maxPageTableGrowthMiB=${report.maxPageTableGrowthMiB}`;
}

export class DebugControl {
  private pending?: DebugRequest;
  private windowStatus?: number;
  private filesDir: string = '';
  private running: boolean = false;
  private adjusting: boolean = false;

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
      rawCommand !== 'memory' && rawCommand !== 'darling' && rawCommand !== 'darling-ipc' &&
      rawCommand !== 'ikernel-host' && rawCommand !== 'ikernel-cli' && rawCommand !== 'ikernel-gpu' && rawCommand !== 'macos-echo' &&
      rawCommand !== 'macos-install' && rawCommand !== 'macos-shell' && rawCommand !== 'macos-metal' &&
      rawCommand !== 'macos-desktop' && rawCommand !== 'macos-limits' &&
      rawCommand !== 'macos-stacks' && rawCommand !== 'macos-stop')) {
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
    const free = unsignedValue(want.parameters?.honguoMinFreeMiB);
    const available = unsignedValue(want.parameters?.honguoMinAvailableMiB);
    const tables = unsignedValue(want.parameters?.honguoMaxPageTablesMiB);
    const growth = unsignedValue(want.parameters?.honguoMaxPageTableGrowthMiB);
    if (free !== undefined || available !== undefined || tables !== undefined || growth !== undefined) {
      if (free === -1 || available === -1 || tables === -1 || growth === -1 ||
        (request.command !== 'macos-desktop' && request.command !== 'macos-limits')) {
        this.log(request, 'result', -22, 'memory-limits', '');
        return;
      }
      request.limits = { minFreeMiB: free, minAvailableMiB: available,
        maxPageTablesMiB: tables, maxPageTableGrowthMiB: growth };
    }
    const resolution = want.parameters?.honguoResolution;
    if (resolution !== undefined) {
      if (request.command !== 'macos-desktop' || typeof resolution !== 'string' ||
        PANEL_MODES.indexOf(resolution) < 0) {
        this.log(request, 'result', -22, 'resolution', '');
        return;
      }
      request.resolution = resolution;
    }
    const services = want.parameters?.honguoServices;
    if (services !== undefined) {
      if (request.command !== 'macos-desktop' || (services !== 'standard' && services !== 'lean')) {
        this.log(request, 'result', -22, 'services', '');
        return;
      }
      if (!request.limits) request.limits = {};
      request.limits.leanServices = services === 'lean';
    }
    const timing = want.parameters?.honguoTimeGuest;
    const fullTrace = want.parameters?.honguoTraceGuest;
    const traceGuest = timing === undefined ? fullTrace : timing;
    if (traceGuest !== undefined) {
      if (request.command !== 'macos-desktop' || (timing !== undefined && fullTrace !== undefined) ||
        typeof traceGuest !== 'string' || traceGuest.length > 127 ||
        !/^[A-Za-z0-9._-]+(,[A-Za-z0-9._-]+)*$/.test(traceGuest)) {
        this.log(request, 'result', -22, 'trace-guest', '');
        return;
      }
      if (!request.limits) request.limits = {};
      request.limits.traceGuest = traceGuest;
      request.limits.timeIpcOnly = timing !== undefined;
    }
    if (request.command === 'macos-stacks') {
      const pid = unsignedValue(want.parameters?.honguoGuestHostPid);
      const rc = pid === undefined || pid <= 1 ? -22 : mac.guestStacks(pid);
      this.log(request, 'result', rc, 'guest-stacks', rc === 0 ? `pid=${pid}` : '');
      return;
    }
    if (request.command === 'macos-limits') {
      if (!request.limits) {
        this.log(request, 'result', -22, 'memory-limits', '');
      } else if (this.adjusting) {
        this.log(request, 'result', -16, 'busy', '');
      } else {
        this.adjust(request, request.limits);
      }
      return;
    }
    if (request.command === 'macos-stop' && this.windowStatus === 0) {
      const session = mac.status();
      const rc = session.mode === MacOperation.Desktop && isActive(session) ? mac.stop() : -2;
      this.log(request, 'result', rc < 0 ? rc : 0, mac.status().stage, 'desktop');
      return;
    }
    if (this.pending !== undefined || this.running) {
      this.log(request, 'result', -16, 'busy', '');
      return;
    }
    this.pending = request;
    this.dispatch();
  }

  private async adjust(request: DebugRequest, limits: MemoryLimits): Promise<void> {
    this.adjusting = true;
    try {
      const generation = mac.status().generation;
      const revision = mac.setLimits(limits);
      if (revision < 0) {
        this.log(request, 'result', revision, 'set-limits', '');
        return;
      }
      const deadline = Date.now() + 3000;
      let report = mac.status();
      while (report.generation === generation && report.limitRevision !== revision &&
        isActive(report) && Date.now() < deadline) {
        await new Promise<void>((resolve) => { setTimeout(resolve, 25); });
        report = mac.status();
      }
      const applied = report.generation === generation && report.limitRevision === revision;
      this.log(request, 'result', applied ? 0 : (report.generation !== generation ? -125 : -110),
        applied ? 'limits-applied' : 'limits-unconfirmed', `pid=${report.pid} ` + describeLimits(report));
    } catch (error) {
      this.log(request, 'result', -1, 'exception', String(error));
    } finally {
      this.adjusting = false;
    }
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
        case 'macos-stop':
          this.log(request, 'result', -2, 'no-desktop', '');
          break;
        case 'status': {
          const session = mac.status();
          this.log(request, 'result', 0, 'ready',
            `build=${BUILD_MODE_NAME} version=${VERSION_NAME} memory=${fixture.isDarlingMemoryProbeEnabled()}` +
            ` darling=${fixture.isDarlingBootEnabled()} ikernel=${session.available}` +
            ` installed=${mac.installed(this.filesDir)} session=${session.stage} mode=${session.mode}` +
            ` connected=${session.connected} frames=${session.frames} displayError=${session.displayError}` +
            ` panel=${session.panelWidth}x${session.panelHeight}`);
          break;
        }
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
        case 'ikernel-host': {
          const result = await fixture.runIkernelHostProbe();
          this.log(request, 'result', result.status, result.stage,
            `checks=${result.checks} server=${result.serverPid} target=${result.targetPid}`);
          break;
        }
        case 'ikernel-gpu':
        case 'ikernel-cli':
        case 'macos-desktop':
        case 'macos-metal':
        case 'macos-shell':
        case 'macos-install':
        case 'macos-echo': {
          const installing = request.command === 'macos-install';
          const desktop = request.command === 'macos-desktop';
          const mode = request.command === 'ikernel-gpu' ? MacOperation.Graphics : request.command === 'ikernel-cli' ? MacOperation.Fixture :
            request.command === 'macos-metal' ? MacOperation.Metal : request.command === 'macos-shell' ?
              MacOperation.Shell : desktop ? MacOperation.Desktop : MacOperation.Echo;
          const refresh = desktop || mode === MacOperation.Metal;
          const panel = DesktopWindow.size(request.resolution);
          const id = installing ?
            await installMac(this.filesDir, this.filesDir + '/UniversalMac_27.2.1_26B131_Restore.ipsw') :
            request.limits ? mac.start(this.filesDir, mode, panel.width, panel.height, panel.ppi, request.limits) :
              mac.start(this.filesDir, mode, refresh ? panel.width : 0, refresh ? panel.height : 0, refresh ? panel.ppi : 0);
          if (id < 0) {
            this.log(request, 'result', id, 'start-session', '');
            break;
          }
          let report = mac.status();
          let lastPhase = '';
          let lastLog = 0;
          let reportedLimits = false;
          const frameDeadline = Date.now() + 600000;
          while (report.generation === id && isActive(report)) {
            if (desktop) {
              if (!reportedLimits && report.stage === 'running') {
                this.log(request, 'progress', 0, 'limits-applied', `pid=${report.pid} ` + describeLimits(report));
                reportedLimits = true;
              }
              if ((report.firstVariedFrame > 0 && report.connected && !report.displayError) ||
                Date.now() >= frameDeadline) break;
              if (Date.now() - lastLog >= 10000) {
                this.log(request, 'progress', 0, report.stage,
                  `pid=${report.pid} connected=${report.connected} displayError=${report.displayError} ` +
                  `frames=${report.frames} firstVariedFrame=${report.firstVariedFrame} ` +
                  (request.limits?.traceGuest ? 'private-trace' : report.diagnostic.replace(/[\r\n]+/g, ' ')));
                lastLog = Date.now();
              }
            }
            if (installing && (report.phase !== lastPhase || Date.now() - lastLog >= 15000)) {
              this.log(request, 'progress', 0, report.phase || report.stage,
                `bytes=${report.bytes} files=${report.files} peakRssKiB=${report.peakRssKiB}`);
              lastPhase = report.phase;
              lastLog = Date.now();
            }
            await new Promise<void>((resolve) => { setTimeout(resolve, installing || desktop ? 500 : 100); });
            report = mac.status();
          }
          if (report.generation !== id) {
            this.log(request, 'result', -125, 'session-replaced', '');
            break;
          }
          const diagnostic = request.limits?.traceGuest ? 'private-trace' :
            report.status !== 0 || desktop || mode === MacOperation.Graphics ?
            report.diagnostic.replace(/[\r\n]+/g, ' ') : '';
          const status = desktop && (!report.connected || !report.firstVariedFrame || report.displayError !== 0) ?
            report.status || report.displayError || -110 : report.status;
          this.log(request, 'result', status, report.stage,
            `pid=${report.pid} exit=${report.exitCode} signal=${report.signal} stdout=${report.output.trim().replace(/[\r\n]+/g, ' / ')}` +
            ` frames=${report.frames} firstVariedFrame=${report.firstVariedFrame} displayError=${report.displayError}` +
            ` installed=${mac.installed(this.filesDir)} peakRssKiB=${report.peakRssKiB} step=${report.phase} ` +
            (desktop ? describeLimits(report) + ' services=' + (request.limits?.leanServices ? 'lean' : 'standard') + ' ' : '') + `bytes=${report.bytes} files=${report.files} ${diagnostic}`);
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
