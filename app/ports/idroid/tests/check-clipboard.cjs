// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');

module.exports = async function checkClipboard(load) {
  let focused = true, active = true;
  const current = () => active;
  const DesktopWindow = { isFocused: () => focused };
  let first = { plainText: '果子🍊\0\n' };
  const input = { getRecordCount: () => first ? 1 : 0, getRecord: i => {
    assert.equal(i, 0);
    return first;
  } };
  let reads = 0;
  const writes = [], calls = [];
  const board = {
    async getData() { ++reads; return input; },
    async setData(data) { writes.push(data); }
  };
  const pasteboard = {
    getSystemPasteboard: () => board,
    MIMETYPE_TEXT_PLAIN: 'text/plain',
    ShareOption: { LOCALDEVICE: 1 },
    createData(type, text) {
      return { type, text, getProperty: () => ({}), setProperty(p) { this.scope = p.shareOption; } };
    }
  };
  let reply = 1;
  const mac = { clipboard: async (...args) => { calls.push(args); return reply; } };
  const { DesktopClipboard: clip, CopyResult: R } = load('DesktopClipboard.ets', {
    './DesktopWindow': { DesktopWindow }, '@kit.BasicServicesKit': { pasteboard },
    'libhonguo.so': { default: mac }
  });
  const put = () => clip.transfer(true, 19, current);
  const get = () => clip.transfer(false, 19, current);
  assert.equal(reads, 0);
  focused = false;
  assert.equal(await put(), R.Cancelled);
  assert.equal(reads, 0);
  focused = true;
  assert.equal(await put(), R.Done);
  assert.deepEqual(calls.pop(), [19, first.plainText]);
  first = { uri: 'file://unrelated' };
  assert.equal(await put(), R.NoText);
  first = undefined;
  assert.equal(await put(), R.NoText);
  first = { plainText: 'a'.repeat(65535) };
  assert.equal(await put(), R.TooLong);
  assert.equal(calls.length, 0);
  first = { plainText: 'a' };
  const pending = put();
  const extra = get();
  active = false;
  assert.equal(await pending, R.Cancelled);
  assert.equal(await extra, R.Cancelled);
  assert.equal(calls.length, 0);
  active = true;
  reply = -1;
  assert.equal(await put(), R.TooLong);
  const before = reads;
  assert.equal(await get(), R.TooLong);
  reply = -2;
  assert.equal(await get(), R.NoAgent);
  reply = 0;
  assert.equal(await get(), R.NoText);
  reply = '测试\n🍊';
  const stale = get();
  focused = false;
  assert.equal(await stale, R.Cancelled);
  assert.equal(writes.length, 0);
  focused = true;
  assert.equal(await get(), R.Done);
  assert.equal(reads, before);
  assert.deepEqual(calls.pop(), [19]);
  assert.equal(writes.length, 1);
  assert.equal(writes[0].type, 'text/plain');
  assert.equal(writes[0].scope, 1);
  assert.equal(writes[0].text, reply);
  board.getData = async () => { throw Error('permission'); };
  assert.equal(await put(), R.Unavailable);
  assert.equal(await get(), R.Done);
  console.log('clipboard: plain text, direction, size, focus, overlap, stale replies and permission errors OK');
};
