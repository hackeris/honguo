// SPDX-License-Identifier: GPL-3.0-or-later
import { pasteboard } from '@kit.BasicServicesKit';
import mac from 'libhonguo.so';
import { DesktopWindow } from './DesktopWindow';

export enum CopyResult {
  Done,
  TooLong,
  NoText,
  NoAgent,
  Unavailable,
  Cancelled
}

// Only called by an explicit clipboard action on the focused desktop. The
// secure PasteButton grants a single read. There is no background polling,
// automatic clipboard sync or Want handler.
export class DesktopClipboard {
  private static busy: boolean = false;

  static async transfer(toGuest: boolean, connection: number, active: () => boolean): Promise<CopyResult> {
    const current = (): boolean => active() && DesktopWindow.isFocused();
    if (DesktopClipboard.busy || !current()) return CopyResult.Cancelled;
    DesktopClipboard.busy = true;
    try {
      const board = pasteboard.getSystemPasteboard();
      if (toGuest) {
        const data = await board.getData();
        if (!current()) return CopyResult.Cancelled;
        // Use explicit plain text on the first item. Never coerce a URI,
        // file, image or Want to a string or open a referenced resource.
        if (data.getRecordCount() === 0) return CopyResult.NoText;
        const text = data.getRecord(0).plainText;
        if (!text) return CopyResult.NoText;
        if (text.length > 65534) return CopyResult.TooLong;
        const ack = await mac.clipboard(connection, text);
        if (!current()) return CopyResult.Cancelled;
        if (ack === -2) return CopyResult.NoAgent;
        if (ack === -1) return CopyResult.TooLong;
        return ack === 1 ? CopyResult.Done : CopyResult.Unavailable;
      }

      const reply = await mac.clipboard(connection);
      if (!current()) return CopyResult.Cancelled;
      if (reply === -2) return CopyResult.NoAgent;
      if (reply === -1) return CopyResult.TooLong;
      if (typeof reply !== 'string' || !reply) return CopyResult.NoText;
      const data = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, reply);
      const property = data.getProperty();
      property.shareOption = pasteboard.ShareOption.LOCALDEVICE;
      data.setProperty(property);
      await board.setData(data);
      return current() ? CopyResult.Done : CopyResult.Cancelled;
    } catch {
      return CopyResult.Unavailable;
    } finally {
      DesktopClipboard.busy = false;
    }
  }
}
