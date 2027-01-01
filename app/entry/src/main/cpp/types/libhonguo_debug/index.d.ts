export interface HostProbeResult {
  stage: string;
  status: number;
  checks: number;
  serverPid: number;
  targetPid: number;
}

export const runIkernelHostProbe: () => Promise<HostProbeResult>;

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
