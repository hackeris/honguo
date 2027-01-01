import { fileIo } from '@kit.CoreFileKit';
import mac, { SessionReport } from 'libhonguo.so';

// Mirrors the macOS firmware URL in iDroid's Device.java. The installer
// also checks the pinned byte count and SHA-256 from ports/idroid/macos.json.
export const MACOS_IMAGE_NAME: string = 'UniversalMac_27.2.1_26B131_Restore.ipsw';
export const MACOS_IMAGE_BYTES: number = 25595954706;
export const MACOS_IMAGE_URL: string =
  'https://updates.cdn-apple.com/2026FallFCS/c202a724-db7e-4d56-917b-110aa0226507/' + MACOS_IMAGE_NAME;

export enum MacOperation {
  Fixture = 1,
  Echo,
  Desktop,
  Install,
  Shell,
  Graphics,
  Metal
}

export function isActive(report: SessionReport): boolean {
  return report.stage === 'preparing' || report.stage === 'running' || report.stage === 'stopping';
}

export async function installMac(filesDir: string, uri: string): Promise<number> {
  let image: fileIo.File;
  try {
    image = await fileIo.open(uri, fileIo.OpenMode.READ_ONLY);
  } catch {
    return -9;
  }
  try {
    // NativeChildProcess duplicates the selected FD before this call returns.
    return mac.install(filesDir, image.fd);
  } finally {
    try {
      await fileIo.close(image);
    } catch {
      // The transfer already finished. Keep observing the child's result.
    }
  }
}

export function installPhase(phase: string): string {
  switch (phase) {
    case 'open': return '打开恢复镜像';
    case 'verify': return '校验镜像完整性';
    case 'system': return '准备系统卷';
    case 'cryptex': return '准备系统组件和共享缓存';
    case 'cache': return '检查动态库缓存';
    case 'registry': return '写入硬件配置';
    case 'data': return '建立用户数据卷';
    case 'done': return '检查安装结果';
    case 'installed': return '安装完成';
    default: return '正在准备安装';
  }
}

export function failureText(code: number, phase: string = '', signal: number = 0): string {
  if (phase === 'memory-available') return '设备可用内存不足，已停止本次桌面会话。';
  if (phase.startsWith('memory-free-') || phase === 'memory-tables-growth') {
    return '设备页表和内存压力达到限制，已停止本次桌面会话。';
  }
  if (phase === 'memory-sample') return '暂时无法读取设备内存状态，已停止本次桌面会话。';
  if (phase === 'gpu-return') return '图形服务报告异常并停止，请重新启动桌面。';
  if (phase === 'gpu-exit') return '图形服务已退出，请重新启动桌面。';
  if (code === -4 && signal > 0) return `会话进程收到信号 ${signal} 后退出，请重新启动。`;
  switch (code) {
    case -2: return '未找到完整系统，请先安装 macOS。';
    case -9: return '无法读取恢复镜像，请确认文件已下载到本机且可以打开。';
    case -12: return '内存不足，请释放内存后重试。';
    case -16: return '另一个任务正在运行。';
    case -17: return '已有安装的系统，未覆盖现有数据。';
    case -22: return '请选择 MacBook Air M1 的 macOS 27.2.1（26B131）完整 IPSW。';
    case -28: return '存储空间不足，安装还需要至少 35 GiB 可用空间。';
    case -29: return '当前文件无法随机读取，请先将镜像下载到本机。';
    case -32: return '原生子进程提前结束。';
    case -38: return '此包未构建 iDroid 运行时。';
    case -74: return '镜像摘要不匹配，请重新选择完整的恢复镜像。';
    case -110: return '等待子进程响应超时。';
    case -125: return '任务已停止。';
    default: return `任务失败，错误码 ${code}。`;
  }
}
