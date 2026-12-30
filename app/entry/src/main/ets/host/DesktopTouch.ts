// SPDX-License-Identifier: GPL-3.0-or-later
// See iDroid's MacTouchMode, MacMenuBar and hostlink.h.
// The state machine only handles a single panel connection at a time.
export enum Input {
  Touch = 1,
  Pointer,
  Keyboard,
  Scroll,
  Trackpad,
  Stroke,
  Unicode,
  Release
}

export enum Phase {
  Down = 0,
  Move,
  Up,
  Cancel
}

export type TouchMode = Input.Touch | Input.Trackpad;

export function restoreTouchMode(mode: number): TouchMode {
  // Existing installations can have the former touchscreen mouse mode saved.
  return mode === Input.Pointer || mode === Input.Trackpad ? Input.Trackpad : Input.Touch;
}

export interface Sample {
  id: number;
  time: number;
  x: number;
  y: number;
  u: number;
  v: number;
}

type Emit = (kind: Input, a: number, b: number, x: number, y: number, time: number) => void;

interface MenuTap {
  down: Sample;
  up?: Sample;
  height?: number;
  timer: number;
}

const MENU_MS = 250;
const SLOTS = 5;

export class DesktopTouch {
  private mode: TouchMode = Input.Touch;
  private contacts: Array<Sample | undefined> = new Array<Sample | undefined>(SLOTS).fill(undefined);
  private menu?: MenuTap;
  private checking: boolean = false;

  // Android uses scaledTouchSlop. ArkUI reports local coordinates in vp,
  // so use 8 vp for tap vs drag until an equivalent system threshold is exposed.
  constructor(private emit: Emit, private query: () => Promise<number>, private slop: number = 8) {}

  private moved(a: Sample, b: Sample): boolean {
    const dx = b.x - a.x;
    const dy = b.y - a.y;
    return dx * dx + dy * dy > this.slop * this.slop;
  }

  private pointer(p: Sample, buttons: number, time: number): void {
    this.emit(Input.Pointer, buttons, 1, p.u, p.v, time);
  }

  private contact(phase: Phase, p: Sample): void {
    let slot = this.contacts.findIndex(c => c !== undefined && c.id === p.id);
    if (phase === Phase.Down) {
      if (slot !== -1) return;
      slot = this.contacts.indexOf(undefined);
    }
    if (slot < 0) return;
    this.contacts[slot] = phase === Phase.Up ? undefined : p;
    this.emit(this.mode, slot, phase, p.u, p.v, p.time);
  }

  private takeMenu(): MenuTap | undefined {
    const tap = this.menu;
    if (tap) clearTimeout(tap.timer);
    this.menu = undefined;
    return tap;
  }

  private restore(): void {
    const tap = this.takeMenu();
    if (!tap) return;
    this.contact(Phase.Down, tap.down);
    if (tap.up) this.contact(Phase.Up, tap.up);
  }

  private resolveMenu(tap: MenuTap): void {
    if (this.menu !== tap || tap.height === undefined) return;
    const p = tap.down;
    const visible = tap.height > 0 && p.v * 65535 < tap.height;
    const hiddenEdge = tap.height === 0 && p.y <= this.slop;
    if (!visible && !hiddenEdge) {
      this.restore();
      return;
    }
    if (!tap.up) return;
    this.takeMenu();
    if (hiddenEdge) {
      // A click would hit the full-screen app before the menu slides down.
      this.emit(Input.Pointer, 0, 1, p.u, 0, p.time);
    } else {
      this.pointer(p, 0, p.time);
      this.pointer(p, 1, p.time);
      this.pointer(p, 0, tap.up.time);
    }
  }

  private async checkMenu(tap: MenuTap): Promise<void> {
    this.checking = true;
    try {
      tap.height = await this.query();
    } catch {
      tap.height = -1;
    } finally {
      this.checking = false;
    }
    this.resolveMenu(tap);
  }

  send(mode: TouchMode, phase: Phase, p: Sample, menus: boolean = true): void {
    if (phase === Phase.Cancel || this.mode !== mode) this.cancel(p.time);
    if (phase === Phase.Cancel) return;
    this.mode = mode;
    if (this.menu) {
      const tap = this.menu;
      if (phase === Phase.Down || p.id !== tap.down.id || this.moved(tap.down, p) ||
        p.time - tap.down.time > MENU_MS * 1000000) {
        this.restore();
      } else {
        if (phase === Phase.Up) tap.up = p;
        this.resolveMenu(tap);
        return;
      }
    }
    if (phase === Phase.Down && menus && mode === Input.Touch && p.v <= 0.1 &&
      !this.checking && !this.contacts.some(c => c !== undefined)) {
      const tap: MenuTap = { down: p, timer: -1 };
      this.menu = tap;
      tap.timer = setTimeout(() => { if (this.menu === tap) this.restore(); }, MENU_MS);
      this.checkMenu(tap);
      return;
    }
    this.contact(phase, p);
  }

  pointerActivity(): void {
    this.restore();
  }

  // A reconnect already released the old HID source. Drop delayed answers
  // without replaying any contact on the new source.
  reset(): void {
    this.takeMenu();
    this.contacts.fill(undefined);
  }

  cancel(time: number): void {
    this.contacts.forEach((p, slot) => {
      if (p) this.emit(this.mode, slot, Phase.Cancel, p.u, p.v, time);
    });
    this.reset();
  }
}
