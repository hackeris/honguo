// SPDX-License-Identifier: GPL-3.0-or-later
// MacKeyMap.textKeys, PanelLink.macText and PanelOutbox.Text in iDroid.
export enum TextResult {
  Ok, Unsupported, Full, Modifier
}

enum Step {
  Input, Chord, Key
}

interface Item {
  step: Step;
  send: () => boolean;
}

export function previewEdit(draft: string, text: string, start: number, end: number): string {
  if (start >= 0 && end >= start && end <= draft.length) {
    return draft.slice(0, start) + text + draft.slice(end);
  }
  return text;
}

export class DesktopText {
  private queue: Item[] = [];
  private pending: number = 0;
  private previous: Step = Step.Input;
  private last: number = -1000;
  private lastText: number = -1000;

  constructor(private readonly character: (code: number) => boolean,
    private readonly key: (usage: number, shift: boolean) => boolean) {}

  private shortcut(text: string): boolean {
    if (text.length !== 1) return false;
    // US HID usages 4..56. NUL marks unused positions (Escape, Backspace,
    // the non-US key at 0x32). commit rejects NUL before reaching here.
    const plain = 'abcdefghijklmnopqrstuvwxyz1234567890\n\0\0\t -=[]\\\0;\'\x60,./';
    const shifted = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\0\0\0\0\0_+{}|\0:"~<>?';
    if (text === '\r') text = '\n';
    const unshifted = plain.indexOf(text);
    const index = unshifted >= 0 ? unshifted : shifted.indexOf(text);
    if (index < 0) return false;
    const shift = unshifted < 0;
    this.normal(() => this.key(index + 4, shift));
    return true;
  }

  commit(text: string, modifier: boolean = false): TextResult {
    // One complete IME commit or nothing, including CRLF normalization.
    if (!text.length) return TextResult.Ok;
    if (text.length > 512) return TextResult.Full;
    for (let i = 0; i < text.length; ++i) {
      const code = text.charCodeAt(i);
      if ((code < 32 && code !== 9 && code !== 10 && code !== 13) ||
        (code >= 127 && code <= 159) || (code >= 0xd800 && code <= 0xdfff)) return TextResult.Unsupported;
    }
    if (modifier) return this.shortcut(text) ? TextResult.Ok : TextResult.Modifier;
    const normalized = text.replace(/\r\n/g, '\n');
    if (normalized.length > 256 - this.pending) return TextResult.Full;
    for (let i = 0; i < normalized.length; ++i) {
      const code = normalized.charCodeAt(i);
      this.queue.push({ step: code < 32 ? Step.Key : Step.Chord, send: () => this.character(code) });
    }
    this.pending += normalized.length;
    return TextResult.Ok;
  }

  normal(send: () => boolean): void {
    this.queue.push({ step: Step.Input, send: send });
  }

  editing(usage: number, count: number): void {
    if (!Number.isInteger(count) || count < 1 || count > 256) return;
    for (let i = 0; i < count; ++i) this.normal(() => this.key(usage, false));
  }

  // All samples use active monotonic time. Leave a gap around ordinary
  // input so a Return, cursor or focus change lands between text commits.
  wait(now: number): number {
    if (!this.queue.length) return -1;
    const step = this.queue[0].step;
    if (step === Step.Input && this.previous === Step.Input) return 0;
    const gap = step === Step.Chord && this.previous === Step.Chord ? 28 : 120;
    return Math.max(0, this.last + gap - now);
  }

  sendNext(now: number): boolean {
    const item = this.queue.shift();
    if (item === undefined || !item.send()) return false;
    this.last = now;
    this.previous = item.step;
    if (item.step !== Step.Input) {
      --this.pending;
      this.lastText = now;
    }
    return true;
  }

  settle(now: number): number {
    // The guest still consumes the last chord after the host socket write.
    return Math.max(0, this.lastText + 240 - now);
  }

  cancel(): void {
    this.queue = [];
    this.pending = 0;
    this.previous = Step.Input;
    this.last = this.lastText = -1000;
  }
}
