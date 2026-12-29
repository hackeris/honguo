export interface FixtureResult {
  stage: string;
  value: number;
  secondValue: number;
  reloadedValue: number;
  errno: number;
}

export const runBuiltInFixture: () => FixtureResult;
export const runBuiltInCounter: () => FixtureResult;
export const runBuiltInLinked: () => FixtureResult;

export interface CliResult {
  stage: string;
  errno: number;
  exitCode: number;
  stdout: string;
}

export const runBuiltInCli: (argument: string) => CliResult;

export interface MachResult {
  stage: string;
  errorCode: number;
  parentPid: number;
  childPid: number;
  value: number;
}

export const runBuiltInMach: () => Promise<MachResult>;

export interface GuiResult {
  stage: string;
  errno: number;
  x: number;
  y: number;
  width: number;
  height: number;
}

export const runBuiltInGui: (x: number, y: number) => GuiResult;

export interface CocoaWindowResult {
  stage: string;
  detail: string;
  errno: number;
  exitCode: number;
  x: number;
  y: number;
  width: number;
  height: number;
  title: string;
  visible: boolean;
  closable: boolean;
  closeCallback: boolean;
}

export const launchCocoaApp: (bytes: Uint8Array) => CocoaWindowResult;
export const closeCocoaWindow: () => CocoaWindowResult;
export const discardCocoaApp: () => void;

export interface MemoryProbeResult {
  stage: string;
  status: number;
  checks: number;
  serverPid: number;
  targetPid: number;
}

export const runDarlingMemoryProbe: () => Promise<MemoryProbeResult>;
export const isDarlingMemoryProbeEnabled: () => boolean;
export const runIkernelHostProbe: () => Promise<MemoryProbeResult>;

export interface DarlingBootResult {
  stage: string;
  status: number;
  exitCode: number;
  signal: number;
  cleanup: number;
  killed: number;
  output: string;
}

export const isDarlingBootEnabled: () => boolean;
export const runDarlingBoot: (filesDir: string, requestId: string, trace: boolean) => Promise<DarlingBootResult>;
export const runDarlingIpc: (filesDir: string, requestId: string, trace: boolean) => Promise<DarlingBootResult>;
