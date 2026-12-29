export interface SessionReport {
  available: boolean;
  generation: number;
  stage: 'idle' | 'preparing' | 'running' | 'stopping' | 'exited' | 'failed';
  status: number;
  pid: number;
  output: string;
  diagnostic: string;
  exitCode: number;
  signal: number;
}

export const start: (filesDir: string, mode: number, width: number, height: number) => number;
export const stop: () => number;
export const status: () => SessionReport;
