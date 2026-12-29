// SPDX-License-Identifier: GPL-3.0-or-later
import { KeyCode } from '@kit.InputKit';

export enum Input {
  Touch = 1,
  Pointer,
  Keyboard,
  Scroll,
  Trackpad,
  Stroke
}

// USB HID keyboard page 0x07, used by iDroid's IDKY records.
const specialKeys: Map<number, number> = new Map<number, number>([
  [KeyCode.KEYCODE_ENTER, 0x28], [KeyCode.KEYCODE_ESCAPE, 0x29], [KeyCode.KEYCODE_DEL, 0x2a],
  [KeyCode.KEYCODE_TAB, 0x2b], [KeyCode.KEYCODE_SPACE, 0x2c], [KeyCode.KEYCODE_MINUS, 0x2d],
  [KeyCode.KEYCODE_EQUALS, 0x2e], [KeyCode.KEYCODE_LEFT_BRACKET, 0x2f], [KeyCode.KEYCODE_RIGHT_BRACKET, 0x30],
  [KeyCode.KEYCODE_BACKSLASH, 0x31], [KeyCode.KEYCODE_SEMICOLON, 0x33], [KeyCode.KEYCODE_APOSTROPHE, 0x34],
  [KeyCode.KEYCODE_GRAVE, 0x35], [KeyCode.KEYCODE_COMMA, 0x36], [KeyCode.KEYCODE_PERIOD, 0x37],
  [KeyCode.KEYCODE_SLASH, 0x38], [KeyCode.KEYCODE_CAPS_LOCK, 0x39], [KeyCode.KEYCODE_INSERT, 0x49],
  [KeyCode.KEYCODE_MOVE_HOME, 0x4a], [KeyCode.KEYCODE_PAGE_UP, 0x4b], [KeyCode.KEYCODE_FORWARD_DEL, 0x4c],
  [KeyCode.KEYCODE_MOVE_END, 0x4d], [KeyCode.KEYCODE_PAGE_DOWN, 0x4e], [KeyCode.KEYCODE_DPAD_RIGHT, 0x4f],
  [KeyCode.KEYCODE_DPAD_LEFT, 0x50], [KeyCode.KEYCODE_DPAD_DOWN, 0x51], [KeyCode.KEYCODE_DPAD_UP, 0x52],
  [KeyCode.KEYCODE_NUM_LOCK, 0x53], [KeyCode.KEYCODE_NUMPAD_DIVIDE, 0x54],
  [KeyCode.KEYCODE_NUMPAD_MULTIPLY, 0x55], [KeyCode.KEYCODE_NUMPAD_SUBTRACT, 0x56],
  [KeyCode.KEYCODE_NUMPAD_ADD, 0x57], [KeyCode.KEYCODE_NUMPAD_ENTER, 0x58],
  [KeyCode.KEYCODE_NUMPAD_0, 0x62], [KeyCode.KEYCODE_NUMPAD_DOT, 0x63],
  [KeyCode.KEYCODE_NUMPAD_EQUALS, 0x67], [KeyCode.KEYCODE_NUMPAD_COMMA, 0x85],
  [KeyCode.KEYCODE_SYSRQ, 0x46], [KeyCode.KEYCODE_SCROLL_LOCK, 0x47], [KeyCode.KEYCODE_BREAK, 0x48],
  [KeyCode.KEYCODE_CTRL_LEFT, 0xe0], [KeyCode.KEYCODE_SHIFT_LEFT, 0xe1], [KeyCode.KEYCODE_ALT_LEFT, 0xe2],
  [KeyCode.KEYCODE_META_LEFT, 0xe3], [KeyCode.KEYCODE_CTRL_RIGHT, 0xe4], [KeyCode.KEYCODE_SHIFT_RIGHT, 0xe5],
  [KeyCode.KEYCODE_ALT_RIGHT, 0xe6], [KeyCode.KEYCODE_META_RIGHT, 0xe7]
]);

export function keyUsage(code: number): number {
  if (code >= KeyCode.KEYCODE_A && code <= KeyCode.KEYCODE_Z) return code - KeyCode.KEYCODE_A + 4;
  if (code === KeyCode.KEYCODE_0) return 0x27;
  if (code >= KeyCode.KEYCODE_1 && code <= KeyCode.KEYCODE_9) return code - KeyCode.KEYCODE_1 + 0x1e;
  if (code >= KeyCode.KEYCODE_F1 && code <= KeyCode.KEYCODE_F12) return code - KeyCode.KEYCODE_F1 + 0x3a;
  if (code >= KeyCode.KEYCODE_NUMPAD_1 && code <= KeyCode.KEYCODE_NUMPAD_9) return code - KeyCode.KEYCODE_NUMPAD_1 + 0x59;
  return specialKeys.get(code) ?? 0;
}
