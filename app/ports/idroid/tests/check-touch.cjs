// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');

module.exports = async function checkTouch(load) {
  let timeout, answer;
  const { DesktopTouch, Input: I, Phase: P } = load('DesktopTouch.ts', {}, {
    setTimeout(cb, ms) { assert.equal(ms, 250); timeout = cb; return 1; },
    clearTimeout(id) { assert.equal(id, 1); timeout = undefined; }
  });
  const events = [];
  const touch = new DesktopTouch((...args) => events.push(args), () => new Promise(res => { answer = res; }));
  const send = (mode, phase, x, y, time, id = 41) =>
    touch.send(mode, phase, { id, time, x, y, u: x / 1000, v: y / 1000 });
  const pop = expected => {
    assert.deepEqual(events, expected);
    events.length = 0;
  };
  const direct = (slot, phase, x, y, t) => [I.Touch, slot, phase, x / 1000, y / 1000, t];
  const pointer = (a, x, y, t) => [I.Pointer, a, 1, x / 1000, y / 1000, t];
  const pad = (slot, phase, x, y, t) => [I.Trackpad, slot, phase, x / 1000, y / 1000, t];

  send(I.Touch, P.Down, 100, 600, 1);
  send(I.Touch, P.Down, 450, 700, 2, 10);
  send(I.Touch, P.Up, 101, 601, 3);
  touch.cancel(4);
  pop([direct(0, 0, 100, 600, 1), direct(1, 0, 450, 700, 2), direct(0, 2, 101, 601, 3),
    direct(1, 3, 450, 700, 4)]);
  send(I.Pointer, P.Down, 115, 700, 5);
  send(I.Pointer, P.Move, 116, 702, 6);
  pop([pointer(0, 115, 700, 5)]);
  send(I.Pointer, P.Up, 116, 702, 7);
  pop([pointer(1, 115, 700, 7), pointer(0, 115, 700, 7)]);
  send(I.Pointer, P.Down, 112, 620, 8);
  send(I.Pointer, P.Move, 135, 690, 9);
  touch.cancel(10);
  pop([pointer(0, 112, 620, 8), pointer(1, 112, 620, 9), pointer(1, 135, 690, 9),
    pointer(0, 135, 690, 10)]);
  send(I.Pointer, P.Down, 200, 620, 20);
  send(I.Pointer, P.Move, 202, 623, 30);
  send(I.Pointer, P.Down, 500, 640, 40, 60);
  send(I.Pointer, P.Up, 203, 630, 50);
  send(I.Pointer, P.Up, 501, 650, 60, 60);
  pop([pointer(0, 200, 620, 20), pad(0, 0, 202, 623, 20), pad(1, 0, 500, 640, 40),
    pad(0, 2, 203, 630, 50), pad(1, 2, 501, 650, 60)]);
  send(I.Trackpad, P.Down, 66, 5, 65);
  send(I.Trackpad, P.Up, 66, 5, 66);
  pop([pad(0, 0, 66, 5, 65), pad(0, 2, 66, 5, 66)]);

  const resolve = async height => {
    answer(height);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(timeout, undefined);
  };
  send(I.Touch, P.Down, 250, 20, 70);
  send(I.Touch, P.Up, 250, 20, 75);
  pop([]);
  await resolve(1600);
  pop([pointer(0, 250, 20, 70), pointer(1, 250, 20, 70), pointer(0, 250, 20, 75)]);
  send(I.Pointer, P.Down, 250, 4, 80);
  send(I.Pointer, P.Up, 250, 4, 90);
  await resolve(0);
  pop([pointer(0, 250, 0, 80)]);
  for (const height of [-1, 0, 300]) {
    send(I.Touch, P.Down, 79, 37, 100);
    await resolve(height);
    send(I.Touch, P.Up, 80, 39, 101);
    pop([direct(0, 0, 79, 37, 100), direct(0, 2, 80, 39, 101)]);
  }
  send(I.Touch, P.Down, 75, 5, 110);
  send(I.Touch, P.Move, 75, 30, 111);
  send(I.Touch, P.Up, 75, 5, 120);
  await resolve(1234);
  pop([direct(0, 0, 75, 5, 110), direct(0, 1, 75, 30, 111), direct(0, 2, 75, 5, 120)]);
  send(I.Touch, P.Down, 76, 7, 130);
  send(I.Touch, P.Up, 76, 7, 140);
  timeout();
  await resolve(1234);
  pop([direct(0, 0, 76, 7, 130), direct(0, 2, 76, 7, 140)]);
  send(I.Touch, P.Down, 75, 15, 150);
  touch.reset();
  await resolve(2300);
  pop([]);
  console.log('touch: independent fingers, delayed click, drag, trackpad handoff, menu hit, edge hover, fallback and stale replies OK');
};
