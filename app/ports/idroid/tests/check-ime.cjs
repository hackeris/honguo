// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');

module.exports = async function checkIme(load) {
  const text = load('DesktopText.ts');
  const { DesktopText, previewEdit, TextResult: R } = text;
  assert.equal(previewEdit('abcd', 'XY', 1, 3), 'aXYd');
  assert.equal(previewEdit('ab', '中文', -1, -1), '中文');
  assert.equal(previewEdit('ab', '文', 0, 8), '文');
  let output = [];
  const q = new DesktopText(c => !!output.push(String.fromCharCode(c)), (k, s) => !!output.push([k, s]));
  assert.equal(q.commit('abc🍒'), R.Unsupported);
  assert.equal(q.commit('\ud800'), R.Unsupported);
  assert.equal(q.commit('\0'), R.Unsupported);
  assert.equal(q.wait(0), -1);
  assert.equal(q.commit('\r\n'.repeat(256)), R.Ok);
  assert.equal(q.commit('x'), R.Full);
  q.cancel();
  assert.equal(q.commit('x'.repeat(257)), R.Full);
  assert.equal(q.commit('苹果\r\n\t'), R.Ok);
  assert.equal(q.wait(1000), 0);
  assert(q.sendNext(1000));
  assert.equal(q.wait(1005), 23);
  assert(q.sendNext(1028));
  assert.equal(q.wait(1030), 118);
  assert(q.sendNext(1148));
  assert(q.sendNext(1268));
  q.editing(42, 257);
  assert.equal(q.wait(1268), -1);
  assert.equal(q.settle(1268), 240);
  q.editing(42, 2);
  assert.equal(q.wait(1268), 120);
  assert(q.sendNext(1388));
  assert.equal(q.wait(1388), 0);
  assert(q.sendNext(1388));
  assert.deepEqual(output, ['苹', '果', '\n', '\t', [42, false], [42, false]]);
  assert.equal(q.settle(1508), 0);
  assert.equal(q.commit('中', true), R.Modifier);
  assert.equal(q.commit('ct', true), R.Modifier);
  output = [];
  for (const c of 'cA#~\r?') assert.equal(q.commit(c, true), R.Ok);
  while (q.wait(1600) === 0) assert(q.sendNext(1600));
  assert.deepEqual(output, [[6, false], [4, true], [32, true], [53, true], [40, false], [56, true]]);

  let clock = 500, nextId = 0, focused = true, ready = true, ended = 0;
  const tasks = new Map(), listeners = new Map(), notices = [], input = [];
  function later(f, n, repeat = false) {
    tasks.set(++nextId, { time: clock + n, f, period: repeat ? n : 0 });
    return nextId;
  }
  function advance(ms) {
    const target = clock + ms;
    for (;;) {
      const [step] = [...tasks].sort((a, b) => a[1].time - b[1].time);
      if (!step || step[1].time > target) break;
      const [id, entry] = step;
      clock = entry.time;
      if (entry.period) entry.time += entry.period;
      else tasks.delete(id);
      entry.f();
    }
    clock = target;
  }
  const emit = (event, ...args) => listeners.get(event)(...args);
  const ime = {
    on(event, f) { assert(!listeners.has(event)); listeners.set(event, f); },
    off(event, f) { if (listeners.get(event) === f) listeners.delete(event); },
    async attachWithUIContext() { assert(listeners.has('setPreviewText')); },
    async attach() { throw Error('wrong API'); },
    async showTextInput() { emit('sendKeyboardStatus', 1); },
    async detach() { assert.equal(listeners.size, 0); }
  };
  const inputMethod = {
    getController: () => ime, TextInputType: { TEXT: 1 }, EnterKeyType: { NEWLINE: 1 },
    KeyboardStatus: { SHOW: 1, HIDE: 2 }, Direction: { CURSOR_LEFT: 3 }
  };
  const mac = {
    async beginUnicode(id) { assert.equal(id, 22); return 1; },
    unicodeState(id, close) { assert.equal(id, 22); if (close) ready = false; return ready ? 1 : 0; },
    input(...args) { assert.equal(args.pop(), 22); input.push([clock, ...args.slice(0, 3)]); return 0; }
  };
  const context = { getPromptAction: () => ({ showToast(options) { notices.push(options.message); } }) };
  const { DesktopIme } = load('DesktopIme.ets', {
    '@kit.IMEKit': { inputMethod },
    '@kit.BasicServicesKit': { systemDateTime: { getUptime: () => clock, TimeType: { ACTIVE: 0 } },
      deviceInfo: { sdkApiVersion: 26 } },
    './DesktopTouch': { Input: { Unicode: 7, Stroke: 6 } },
    './DesktopText': text, './DesktopWindow': { DesktopWindow: { isFocused: () => focused } },
    'libhonguo.so': { default: mac }
  }, { setTimeout: later, clearTimeout: id => tasks.delete(id),
    setInterval: (f, n) => later(f, n, true), clearInterval: id => tasks.delete(id) });
  const open = async () => {
    ready = true;
    const session = new DesktopIme(22, context, () => false, () => ++ended);
    await session.start();
    return session;
  };
  const first = await open();
  emit('setPreviewText', 'guo', { start: -1, end: -1 });
  assert.equal(input.length, 0);
  emit('insertText', '果子');
  emit('finishTextPreview');
  const stale = listeners.get('insertText');
  emit('sendKeyboardStatus', 2);
  advance(27);
  assert.equal(input.length, 1);
  advance(1);
  assert.deepEqual(input, [[500, 7, 0x679c, 0], [528, 7, 0x5b50, 0]]);
  advance(239);
  assert(ready);
  advance(1);
  assert(!ready);
  assert.equal(ended, 1);
  first.cancel();
  await DesktopIme.binding;
  assert.equal(tasks.size, 0);
  await open();
  stale('A');
  emit('insertText', '🍊');
  assert.equal(notices.length, 1);
  emit('setPreviewText', '中文', { start: 0, end: 0 });
  emit('finishTextPreview');
  focused = false;
  advance(300);
  assert.equal(input.length, 3);
  assert.equal(ended, 2);
  focused = true;
  await open();
  assert.equal(listeners.size, 8);
  ready = false;
  advance(200);
  assert.equal(ended, 3);
  await DesktopIme.binding;
  assert.equal(tasks.size, 0);
  assert.equal(listeners.size, 0);
  const fourth = await open();
  let toggled = 0;
  emit('insertText', '果子');
  fourth.finish(() => ++toggled);
  emit('insertText', 'ignored');
  advance(267);
  assert.equal(toggled, 0);
  advance(1);
  assert.equal(toggled, 1);
  assert.equal(ended, 4);
  assert.deepEqual(input.slice(-2).map(row => row[2]), [0x679c, 0x5b50]);
  const fifth = await open();
  emit('insertText', '中文');
  let delivered = false;
  fifth.normal(() => (delivered = true));
  fifth.finish(() => ++toggled);
  focused = false;
  advance(400);
  assert(!delivered);
  assert.equal(toggled, 1);
  assert.equal(ended, 5);
  await DesktopIme.binding;
  assert.equal(tasks.size, 0);
  assert.equal(listeners.size, 0);
  focused = ready = true;
  // The shared controller may be replaced before the OS completes attach.
  const original = ime.attachWithUIContext;
  let finishAttach, started;
  const attaching = new Promise(resolve => { started = resolve; });
  ime.attachWithUIContext = () => new Promise(resolve => { finishAttach = resolve; started(); });
  const sixth = new DesktopIme(22, context, () => false, () => ++ended);
  const starting = sixth.start();
  await attaching;
  sixth.cancel();
  ime.attachWithUIContext = original;
  const seventh = open();
  finishAttach();
  await starting;
  const active = await seventh;
  assert.equal(listeners.size, 8);
  assert.equal(ended, 6);
  assert(ready);
  active.cancel();
  await DesktopIme.binding;
  ime.attachWithUIContext = async () => { throw Error('attach failed'); };
  await open();
  await DesktopIme.binding;
  assert.equal(ended, 8);
  assert.equal(listeners.size, 0);
  assert.equal(tasks.size, 0);
  assert(!ready);
  assert.equal(notices.length, 2);
  console.log('IME: composition, shortcuts, timing, cancellation, reattach and stale source OK');
};
