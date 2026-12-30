// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');

module.exports = async function checkTouch(load) {
  let timeout, answer;
  const { DesktopTouch, Input: I, Phase: P, restoreTouchMode } = load('DesktopTouch.ts', {}, {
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

  assert.equal(restoreTouchMode(I.Pointer), I.Trackpad);
  assert.equal(restoreTouchMode(I.Trackpad), I.Trackpad);
  assert.equal(restoreTouchMode(I.Touch), I.Touch);
  assert.equal(restoreTouchMode(-1), I.Touch);

  send(I.Touch, P.Down, 100, 600, 1);
  send(I.Touch, P.Down, 450, 700, 2, 10);
  send(I.Touch, P.Up, 101, 601, 3);
  touch.cancel(4);
  pop([direct(0, 0, 100, 600, 1), direct(1, 0, 450, 700, 2), direct(0, 2, 101, 601, 3),
    direct(1, 3, 450, 700, 4)]);
  send(I.Trackpad, P.Down, 115, 700, 100_000_000);
  send(I.Trackpad, P.Up, 115, 700, 160_000_000);
  send(I.Trackpad, P.Down, 116, 702, 315_000_000, 73);
  send(I.Trackpad, P.Move, 135, 690, 330_000_000, 73);
  send(I.Trackpad, P.Up, 160, 690, 370_000_000, 73);
  pop([pad(0, 0, 115, 700, 100_000_000), pad(0, 2, 115, 700, 160_000_000),
    pad(0, 0, 116, 702, 315_000_000), pad(0, 1, 135, 690, 330_000_000), pad(0, 2, 160, 690, 370_000_000)]);
  send(I.Trackpad, P.Down, 200, 620, 420_000_000);
  send(I.Trackpad, P.Down, 500, 640, 420_000_000, 60);
  send(I.Trackpad, P.Move, 203, 630, 430_000_000);
  send(I.Trackpad, P.Move, 501, 650, 430_000_000, 60);
  touch.cancel(440_000_000);
  pop([pad(0, 0, 200, 620, 420_000_000), pad(1, 0, 500, 640, 420_000_000),
    pad(0, 1, 203, 630, 430_000_000), pad(1, 1, 501, 650, 430_000_000),
    pad(0, 3, 203, 630, 440_000_000), pad(1, 3, 501, 650, 440_000_000)]);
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
  send(I.Touch, P.Down, 250, 4, 80);
  send(I.Touch, P.Up, 250, 4, 90);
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
  console.log('touch: mode migration, trackpad contacts and cancellation, menu hit, edge hover, fallback and stale replies OK');
};
