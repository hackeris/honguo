// SPDX-License-Identifier: GPL-3.0-or-later
import { common } from '@kit.AbilityKit';
import { fileIo, fileUri, picker } from '@kit.CoreFileKit';
import mac, { DownloadEntry, DownloadResult, DownloadTask } from 'libhonguo.so';

// The HarmonyOS file picker grants access to selected documents. Keep the
// Downloads view in the app, without registering a system file provider
// or requesting access to the user's other files.
export class DownloadPicker {
  private context: common.UIAbilityContext;

  constructor(context: common.UIAbilityContext) {
    this.context = context;
  }

  select(): Promise<string[]> {
    const options = new picker.DocumentSelectOptions();
    options.selectMode = picker.DocumentSelectMode.FILE;
    return new picker.DocumentViewPicker(this.context).select(options);
  }

  async save(folder: string, entry: DownloadEntry): Promise<DownloadResult | undefined> {
    const options = new picker.DocumentSaveOptions();
    options.newFileNames = [entry.name];
    const uris = await new picker.DocumentViewPicker(this.context).save(options);
    if (uris.length !== 1) return undefined;
    const task: DownloadTask = { action: 'export', folder: folder, name: entry.name, identity: entry.identity };
    return this.transfer(task, uris[0], fileIo.OpenMode.WRITE_ONLY);
  }

  load(folder: string, uri: string): Promise<DownloadResult> {
    const task: DownloadTask = { action: 'import', folder: folder, name: new fileUri.FileUri(uri).name };
    return this.transfer(task, uri, fileIo.OpenMode.READ_ONLY);
  }

  private async transfer(task: DownloadTask, uri: string, mode: number): Promise<DownloadResult> {
    const file = await fileIo.open(uri, mode);
    try {
      task.fd = file.fd;
      return await mac.downloads(this.context.filesDir, task);
    } finally {
      await fileIo.close(file);
    }
  }
}

export function downloadError(status: number): string {
  switch (status) {
    case -2:
    case -20:
    case -116: return '文件或文件夹已变动，请刷新后重试。';
    case -11:
    case -16: return '文件正在使用，请稍后重试。';
    case -17: return '已有同名项目，请使用其他名称。';
    case -22:
    case -36: return '名称无效或过长，请缩短名称并检查分隔符。';
    case -28: return '设备空间不足，请清理空间后重试。';
    case -40:
    case -95: return '仅支持本机普通文件，无法传输链接或特殊文件。';
    case -1:
    case -13: return '未获得文件访问权限，请重新选择。';
    default: return '操作未完成，请刷新后重试（' + status + '）。';
  }
}

export function fileSize(bytes: number): string {
  if (bytes < 1024) return bytes + ' B';
  if (bytes < 1048576) return (bytes / 1024).toFixed(1) + ' KiB';
  if (bytes < 1073741824) return (bytes / 1048576).toFixed(1) + ' MiB';
  return (bytes / 1073741824).toFixed(2) + ' GiB';
}

export function canExtractApps(folder: string, item: DownloadEntry): boolean {
  return !folder.length && item.transferable && !item.folder && !item.name.startsWith('.') &&
    item.name.toLowerCase().endsWith('.dmg');
}

export function extractError(status: number): string {
  switch (status) {
    case -17: return '同名文件夹或文件已存在。请先重命名，再提取应用。';
    case -61: return '镜像顶层没有找到可提取的 .app 应用。';
    case -74:
    case -95: return '无法提取此镜像。请使用完整、未加密的单个 DMG 文件。';
    case -5: return '提取未完成，请检查镜像并重试。';
    default: return downloadError(status);
  }
}
