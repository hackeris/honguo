// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');

module.exports = async function checkDownloads(load) {
  const context = { filesDir: '/sandbox/files' };
  const file = { fd: 48 };
  const entry = { name: '果子 🍐.rtf', identity: '1/2/3/4' };
  const uri = 'file://docs/Download/' + encodeURIComponent(entry.name);
  const log = [];
  let selected = [uri], fail = false;
  const { DownloadPicker, canExtractApps, downloadError, extractError, fileSize } = load('DownloadPicker.ets', {
    '@kit.CoreFileKit': {
      fileUri: { FileUri: class {
        constructor(input) { this.name = decodeURIComponent(input.split('/').at(-1)); }
      } },
      fileIo: {
        OpenMode: { READ_ONLY: 0, WRITE_ONLY: 1 },
        async open(input, mode) {
          assert.equal(input, uri);
          log.push(mode);
          return file;
        },
        async close(opened) {
          assert.equal(opened, file);
          log.push('close');
        }
      },
      picker: {
        DocumentSelectOptions: class {},
        DocumentSelectMode: { FILE: 123 },
        DocumentSaveOptions: class {},
        DocumentViewPicker: class {
          constructor(owner) { assert.equal(owner, context); }
          async select(options) {
            assert.equal(options.selectMode, 123);
            return selected;
          }
          async save(options) {
            assert.deepEqual([...options.newFileNames], [entry.name]);
            return selected;
          }
        }
      }
    },
    'libhonguo.so': { default: {
      async downloads(home, task) {
        assert.equal(home, context.filesDir);
        await Promise.resolve();
        log.push({ ...task });
        if (fail) throw Error('transfer');
        return { status: 0, name: task.name };
      }
    } }
  });
  const picker = new DownloadPicker(context);
  assert.deepEqual(await picker.select(), [uri]);
  assert.equal((await picker.load('a/b', uri)).name, entry.name);
  assert.equal((await picker.save('', entry)).status, 0);
  assert.deepEqual(log.splice(0), [
    0, { action: 'import', name: entry.name, folder: 'a/b', fd: 48 }, 'close',
    1, { action: 'export', name: entry.name, folder: '', identity: entry.identity, fd: 48 }, 'close'
  ]);
  fail = true;
  await assert.rejects(picker.save('', entry), /transfer/);
  assert.equal(log.at(-1), 'close');
  log.length = 0;
  selected = [];
  assert.deepEqual(await picker.select(), []);
  assert.equal(await picker.save('', entry), undefined);
  assert.deepEqual(log, []);
  const image = { name: '果子.DmG', folder: false, transferable: true };
  assert(canExtractApps('', image));
  assert(!canExtractApps('Other', image));
  assert(!canExtractApps('', { ...image, name: '.hidden.dmg' }));
  assert(!canExtractApps('', { ...image, name: 'stale.dmg.part' }));
  assert(!canExtractApps('', { ...image, folder: true }));
  assert(!canExtractApps('', { ...image, transferable: false }));
  assert.match(extractError(-17), /同名/);
  assert.match(extractError(-61), /顶层/);
  assert.match(extractError(-95), /未加密/);
  assert.match(extractError(-28), /空间/);
  assert.match(downloadError(-28), /空间/);
  assert.match(downloadError(-116), /刷新/);
  assert.equal(fileSize(0), '0 B');
  assert.equal(fileSize(5 * 2 ** 30), '5.00 GiB');
  console.log('Downloads: picker, Unicode, DMG eligibility, access modes, cancellation and descriptor ownership OK');
};
