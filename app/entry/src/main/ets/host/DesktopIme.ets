// SPDX-License-Identifier: GPL-3.0-or-later
import { UIContext } from '@kit.ArkUI';
import { deviceInfo, systemDateTime } from '@kit.BasicServicesKit';
import { inputMethod } from '@kit.IMEKit';
import mac from 'libhonguo.so';
import { DesktopWindow } from './DesktopWindow';
import { DesktopText, previewEdit, TextResult } from './DesktopText';
import { Input } from './DesktopTouch';

function now(): number {
  return systemDateTime.getUptime(systemDateTime.TimeType.ACTIVE, false);
}

// One instance per activation, bound to the originating display connection.
// HarmonyOS owns composition. Only commits reach the guest's HID keyboard.
export class DesktopIme {
  private static binding: Promise<void> = Promise.resolve();
  private readonly controller: inputMethod.InputMethodController = inputMethod.getController();
  private readonly queue: DesktopText = new DesktopText(
    (code: number) => this.send(Input.Unicode, code, 0),
    (usage: number, shift: boolean) => this.send(Input.Stroke, usage, shift ? 2 : 0));
  private draft: string = '';
  private attached: boolean = false;
  private visible: boolean = false;
  private connected: boolean = false;
  private draining: boolean = false;
  private closed: boolean = false;
  private watch: number = -1;
  private timer: number = -1;

  private readonly connection: number;
  private readonly context: UIContext;
  private readonly modifier: () => boolean;
  private readonly ended: (drained: boolean) => void;
  private after?: () => void;

  constructor(connection: number, context: UIContext, modifier: () => boolean, ended: (drained: boolean) => void) {
    this.connection = connection;
    this.context = context;
    this.modifier = modifier;
    this.ended = ended;
  }

  private notify(text: string): void {
    if (!DesktopWindow.isFocused()) return;
    try {
      this.context.getPromptAction().showToast({ message: text });
    } catch {
      // The window may have been torn down.
    }
  }

  async start(): Promise<void> {
    try {
      if (!DesktopWindow.isFocused()) {
        this.cancel();
        return;
      }
      const ready = await mac.beginUnicode(this.connection);
      if (this.closed) return;
      if (!ready || !DesktopWindow.isFocused()) {
        this.notify('macOS 输入服务尚未就绪，请登录后稍候再试。');
        this.cancel();
        return;
      }
      this.connected = true;
      this.watch = setInterval(() => {
        if (!DesktopWindow.isFocused() || !mac.unicodeState(this.connection, false)) this.cancel();
      }, 180);
      // The framework controller is shared. An older detach must not
      // close the IME belonging to a replacement panel.
      DesktopIme.binding = DesktopIme.binding.then(() => this.attach());
      await DesktopIme.binding;
    } catch {
      this.cancel();
    }
  }

  private async attach(): Promise<void> {
    if (this.closed) return;
    const ime = this.controller;
    try {
      // Preview support is negotiated during attach.
      ime.on('setPreviewText', this.preview);
      ime.on('finishTextPreview', this.finishPreview);
      const config: inputMethod.TextConfig = {
        inputAttribute: { textInputType: inputMethod.TextInputType.TEXT,
          enterKeyType: inputMethod.EnterKeyType.NEWLINE },
        newEditBox: true
      };
      if (deviceInfo.sdkApiVersion >= 23) {
        await ime.attachWithUIContext(this.context, config, { showKeyboard: false });
      } else {
        await ime.attach(false, config);
      }
      this.attached = true;
      if (this.closed) return;
      ime.on('insertText', this.insert);
      ime.on('sendFunctionKey', this.enter);
      ime.on('deleteLeft', this.backspace);
      ime.on('deleteRight', this.deleteForward);
      ime.on('moveCursor', this.cursor);
      ime.on('sendKeyboardStatus', this.visibility);
      await ime.showTextInput();
    } catch {
      this.notify('无法打开本机输入法。');
      this.cancel();
    }
  }

  private async detach(): Promise<void> {
    const ime = this.controller;
    try {
      ime.off('setPreviewText', this.preview);
      ime.off('finishTextPreview', this.finishPreview);
      if (!this.attached) return;
      ime.off('insertText', this.insert);
      ime.off('sendFunctionKey', this.enter);
      ime.off('deleteLeft', this.backspace);
      ime.off('deleteRight', this.deleteForward);
      ime.off('moveCursor', this.cursor);
      ime.off('sendKeyboardStatus', this.visibility);
    } finally {
      if (this.attached) {
        this.attached = false;
        try {
          await ime.detach();
        } catch {
          // A destroyed window may already have detached its client.
        }
      }
    }
  }

  private accept(): boolean {
    return this.attached && !this.draining && !this.closed && DesktopWindow.isFocused();
  }

  private preview = (text: string, range: inputMethod.Range): void => {
    if (this.accept()) this.draft = previewEdit(this.draft, text, range.start, range.end);
  };

  private finishPreview = (): void => {
    this.insert(this.draft);
  };

  private insert = (text: string): void => {
    this.draft = '';
    if (!this.accept()) return;
    const result = this.queue.commit(text, this.modifier());
    if (result === TextResult.Unsupported) {
      this.notify('这段文字含输入法不支持的字符，请使用共享剪贴板。');
    } else if (result === TextResult.Full) {
      this.notify('这段文字没有发送，请稍候或分段输入。');
    } else if (result === TextResult.Modifier) {
      this.notify('请先松开修饰键再输入文字。');
    } else {
      this.pump();
    }
  };

  private edit(usage: number, count: number): void {
    if (!this.accept()) return;
    this.queue.editing(usage, count);
    this.pump();
  }

  private backspace = (count: number): void => { this.edit(0x2a, count); };
  private deleteForward = (count: number): void => { this.edit(0x4c, count); };
  private enter = (): void => { this.edit(0x28, 1); };
  private cursor = (direction: inputMethod.Direction): void => {
    switch (direction) {
      case inputMethod.Direction.CURSOR_UP: this.edit(0x52, 1); break;
      case inputMethod.Direction.CURSOR_DOWN: this.edit(0x51, 1); break;
      case inputMethod.Direction.CURSOR_LEFT: this.edit(0x50, 1); break;
      case inputMethod.Direction.CURSOR_RIGHT: this.edit(0x4f, 1); break;
    }
  };

  private visibility = (status: inputMethod.KeyboardStatus): void => {
    if (status === inputMethod.KeyboardStatus.SHOW) this.visible = true;
    if (this.visible && status === inputMethod.KeyboardStatus.HIDE) this.finish();
  };

  private send(kind: Input, code: number, shift: number): boolean {
    return DesktopWindow.isFocused() && mac.input(kind, code, shift, 0, 0, 0, this.connection) === 0;
  }

  // Keep touches, cursor moves and physical keys in order with text.
  normal(send: () => boolean): boolean {
    if (this.closed || !DesktopWindow.isFocused()) return false;
    if (!this.connected) return send();
    this.queue.normal(send);
    this.pump();
    return !this.closed;
  }

  private pump(): void {
    if (this.timer !== -1 || this.closed) return;
    for (;;) {
      if (!DesktopWindow.isFocused()) {
        this.cancel();
        return;
      }
      const stamp = now();
      let wait = this.queue.wait(stamp);
      if (wait < 0) {
        if (!this.draining) return;
        wait = this.queue.settle(stamp);
        if (wait === 0) {
          this.close(true);
          return;
        }
      }
      if (wait > 0) {
        this.timer = setTimeout(() => {
          this.timer = -1;
          this.pump();
        }, wait);
        return;
      }
      if (!this.queue.sendNext(stamp)) {
        this.cancel();
        return;
      }
    }
  }

  finish(after?: () => void): void {
    if (this.closed) return;
    if (after) this.after = after;
    if (!this.connected) {
      this.close(true);
      return;
    }
    this.draining = true;
    this.pump();
  }

  cancel(): void {
    this.close(false);
  }

  private close(drained: boolean): void {
    if (this.closed) return;
    this.closed = true;
    this.draft = '';
    this.queue.cancel();
    if (this.watch !== -1) clearInterval(this.watch);
    if (this.timer !== -1) clearTimeout(this.timer);
    mac.unicodeState(this.connection, true);
    DesktopIme.binding = DesktopIme.binding.then(() => this.detach()).catch(() => {});
    this.ended(drained);
    if (drained && this.after && DesktopWindow.isFocused()) this.after();
    this.after = undefined;
  }
}
