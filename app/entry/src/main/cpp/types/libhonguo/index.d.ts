export interface SessionReport {
  available: boolean;
  generation: number;
  stage: 'idle' | 'preparing' | 'running' | 'stopping' | 'exited' | 'failed';
  status: number;
  pid: number;
  peakRssKiB: number;
  mode: number;
  phase: string;
  bytes: number;
  files: number;
  output: string;
  diagnostic: string;
  exitCode: number;
  signal: number;
}

export const start: (filesDir: string, mode: number, width: number, height: number) => number;
export const install: (filesDir: string, imageFD: number) => number;
export const installed: (filesDir: string) => boolean;
export const stop: () => number;
export const status: () => SessionReport;
