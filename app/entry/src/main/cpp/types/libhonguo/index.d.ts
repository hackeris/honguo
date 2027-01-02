export interface MemoryLimits {
  minFreeMiB?: number;
  minAvailableMiB?: number;
  maxPageTablesMiB?: number;
  maxPageTableGrowthMiB?: number;
}

export interface DesktopOptions extends MemoryLimits {
  traceGuest?: string;
  timeIpcOnly?: boolean;
  leanServices?: boolean;
}

export interface SessionReport extends MemoryLimits {
  directCandidate: boolean;
  directPresenting: boolean;
  limitRevision?: number;
  available: boolean;
  connected: boolean;
  frames: number;
  panelWidth: number;
  panelHeight: number;
  panelConnection: number;
  firstVariedFrame: number;
  displayError: number;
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

export const start: (filesDir: string, mode: number, width: number, height: number, ppi: number, options?: DesktopOptions) => number;
export const guestStacks: (guestHostPid: number) => number;
export const setLimits: (limits: MemoryLimits) => number;
export const install: (filesDir: string, imageFD: number) => number;
export const installed: (filesDir: string) => boolean;
export const stop: () => number;
export const foreground: (shown: boolean) => number;
export const surface: (id: string, attached: boolean) => number;
export const gpuSurface: (id: string, attached: boolean) => number;
export const input: (kind: number, a: number, b: number, x: number, y: number,
  monotonicNs?: number, connection?: number) => number;
export const menuHeight: (connection: number) => Promise<number>;
// Omit text for G, supply a nonempty string for P. >0 success, 0 rejected, -1 too long, -2 no agent.
export const clipboard: (connection: number, text?: string) => Promise<number | string>;
export const beginUnicode: (connection: number) => Promise<number>;
export const unicodeState: (connection: number, close: boolean) => number;
export interface CursorState {
  direct: boolean;
  visible: boolean;
  x: number;
  y: number;
  w: number;
  h: number;
  pw: number;
  ph: number;
  imageRev: number;
  posRev: number;
  imgW: number;
  imgH: number;
  pixels?: ArrayBuffer;
}
export const cursor: (lastImageRev: number) => CursorState;

export const status: () => SessionReport;

export interface DownloadEntry {
  name: string;
  identity: string;
  folder: boolean;
  transferable: boolean;
  size: number;
  modified: number;
}

export interface DownloadTask {
  action: 'list' | 'import' | 'export' | 'extract' | 'makeFolder' | 'rename' | 'remove';
  folder: string;
  name?: string;
  identity?: string;
  newName?: string;
  fd?: number;
}

export interface DownloadResult {
  status: number;
  name: string;
  entries: DownloadEntry[];
  skipped: number;
}

export const downloads: (filesDir: string, task: DownloadTask) => Promise<DownloadResult>;
