// SPDX-License-Identifier: GPL-3.0-or-later
// Run the real ArkTS session controller against window doubles on the host.
// No ability, graphics driver or connected device is required.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const storage = new Map();
let barsSupported = true;
const sdk = process.env.DEVECO_SDK_HOME || '/apps/harmony/sdk';
const ts = require(path.join(sdk, 'default/openharmony/ets/build-tools/ets-loader/node_modules/typescript'));
const source = path.resolve(__dirname, '../../../entry/src/main/ets/host');
function load(name, modules = {}, globals = {}) {
  const code = fs.readFileSync(path.join(source, name), 'utf8');
  const result = ts.transpileModule(code, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020 },
    reportDiagnostics: true
  });
  assert.equal(result.diagnostics.length, 0);
  const exports = {};
  vm.runInNewContext(result.outputText, {
    exports,
    ...globals,
    canIUse: capability => capability === 'SystemCapability.Window.SessionManager' && barsSupported,
    AppStorage: { setOrCreate: (key, value) => storage.set(key, value) },
    require(id) {
      assert(Object.hasOwn(modules, id), id);
      return modules[id];
    }
  }, { filename: name });
  return exports;
}
const { failureText, MACOS_IMAGE_BYTES, MACOS_IMAGE_NAME, MACOS_IMAGE_URL } = load('MacSession.ets', { '@kit.CoreFileKit': {}, 'libhonguo.so': {} });
const macImage = JSON.parse(fs.readFileSync(path.join(__dirname, '../macos.json'), 'utf8'));
const macDownload = new URL(MACOS_IMAGE_URL);
assert.equal(macDownload.origin, 'https://updates.cdn-apple.com');
assert.equal(path.basename(macDownload.pathname), macImage.ipsw);
assert.equal(MACOS_IMAGE_NAME, macImage.ipsw);
assert.equal(MACOS_IMAGE_BYTES, macImage.size);
assert.match(failureText(-4, '', 9), /信号 9/);
assert.match(failureText(-4, '', 11), /信号 11/);
assert.doesNotMatch(failureText(-4, '', 9), /内存/);
assert.match(failureText(-12, 'memory-tables-growth', 9), /页表/);
assert.match(failureText(-32, 'gpu-exit', 9), /图形服务/);
assert.match(failureText(-4), /错误码 -4/);
const geometry = load('DesktopGeometry.ts');
const { fitPanel, guestSize, movedCenter, dockOffset } = geometry;
for (const [w, h] of [[2800, 1840], [1840, 2800], [1920, 1080], [320, 240], [1024, 1024], [1920, 1200]]) {
  const size = guestSize(w, h);
  assert(size.width >= 800 && size.height >= 600 && Math.max(size.width, size.height) <= 4096);
  assert(!(size.width % 2) && !(size.height % 2));
  const ratio = size.width / size.height;
  const fit = fitPanel(w, h, ratio);
  assert(fit.width <= w && fit.height <= h && (fit.width === w || fit.height === h));
  assert(Math.abs(fit.width / fit.height - ratio) < 1e-6);
  if (w >= 800 && h >= 600) assert(fit.width * fit.height > w * h * 0.985);
  for (const width of [44, 272, 316]) {
    for (const dx of [-5000, -23, 0, 8, 8000]) {
      const x = movedCenter(w / 2, dx, w, width);
      for (const extent of [w, h]) {
        const left = dockOffset(x, extent, width);
        assert(left >= 0 && left + width <= Math.max(width, extent));
      }
    }
  }
}
assert.equal(guestSize(0, NaN).width, 1280);
function panel(w, h, dpi, mode) {
  const result = guestSize(w, h, dpi, mode);
  return [result.width, result.height, result.ppi];
}
assert.deepEqual(panel(2800, 1840, 262, 'auto'), [2560, 1682, 262]);
assert.deepEqual(panel(2800, 1840, 262), [2800, 1840, 262]);
assert.deepEqual(panel(2800, 1840, 262, 'native'), [2800, 1840, 262]);
assert.deepEqual(panel(1840, 2800, 262, 'native'), [1840, 2800, 262]);
assert.deepEqual(panel(2800, 1840, 262, '1920'), [1920, 1262, 160]);
assert.deepEqual(panel(2800, 1840, 262, '1600'), [1600, 1050, 144]);
assert.deepEqual(panel(2800, 1840, 262, '1440'), [1440, 946, 144]);
assert.deepEqual(panel(2800, 1840, 262, '1280'), [1280, 840, 120]);
assert.deepEqual(panel(1920, 1080, 160, 'auto'), [1920, 1080, 160]);
assert.deepEqual(panel(2800, 1840, 0, 'unknown'), [2560, 1682, 416]);
assert.equal(geometry.physicalDpi(0, 0, 320), 320);
assert.equal(geometry.physicalDpi(262.1, 262.4, 320), 262);
for (const [w,h] of [[2880,1920],[4220,3576],[3840,2160],[3827,3461],[7680,4320],[4096,4096]]) {
  const [width, height] = panel(w, h, 260, 'native');
  assert(width <= w && height <= h && width <= 4096 && height <= 4096);
  assert(width * height <= 8294400 && !(width % 2) && !(height % 2));
  assert(Math.abs(width / height - w / h) < 0.003);
}

const status = { UNDEFINED: 0, FULL_SCREEN: 1, MAXIMIZE: 2, FLOATING: 4, SPLIT_SCREEN: 5 };
const view = { ENTER_IMMERSIVE_DISABLE_TITLE_AND_DOCK_HOVER: 3, EXIT_IMMERSIVE: 1 };
const deviceInfo = { deviceType: 'tablet', DeviceTypes: { TYPE_2IN1: '2in1', TYPE_TABLET: 'tablet' } };
const display = { getDisplayByIdSync: () => ({ width: 2800, height: 1840, xDPI: 262.2, yDPI: 261.8, densityDPI: 320 }) };
const window = { WindowStatusType: status, MaximizePresentation: view, AvoidAreaType: { TYPE_SYSTEM: 0, TYPE_NAVIGATION_INDICATOR: 4 } };
const { DesktopWindow } = load('DesktopWindow.ets', {
  './DesktopGeometry': geometry,
  '@kit.ArkUI': { display, window },
  '@kit.BasicServicesKit': { deviceInfo },
  '@kit.PerformanceAnalysisKit': { hilog: { warn() {} } }
});

function attach(mode, initial = {}) {
  const log = [];
  const main = {
    log, mode,
    on(event, cb) { assert.equal(event, 'windowStatusChange'); main.onStatus = cb; },
    off(event, cb) { assert.equal(event, 'windowStatusChange'); assert.equal(cb, main.onStatus); main.onStatus = undefined; },
    getWindowProperties: () => ({ isLayoutFullScreen: false, isFullScreen: false, ...initial }),
    getWindowStatus: () => main.mode,
    getWindowAvoidArea: () => ({ bottomRect: { height: 8 } }),
    async setWindowLayoutFullScreen(enabled) { log.push('layout ' + enabled); },
    async setSpecificSystemBarEnabled(name, enabled) { log.push(name + ' ' + enabled); },
    async maximize(value) {
      log.push('maximize ' + value);
      main.mode = value === 3 ? status.FULL_SCREEN : status.MAXIMIZE;
    },
    async recover() { log.push('recover'); main.mode = status.FLOATING; }
  };
  DesktopWindow.attach({ getMainWindowSync: () => main });
  return main;
}

async function checkWindow() {
  const { show, toggle, detach } = DesktopWindow;
  const available = () => storage.get('mac-fullscreen-available');
  const fullscreen = () => storage.get('mac-fullscreen');
  const main = attach(status.FULL_SCREEN);
  assert.equal(DesktopWindow.size().height, 1840);
  assert.equal(DesktopWindow.size('auto').height, 1682);
  assert.equal(DesktopWindow.size('native').ppi, 262);
  assert.equal(DesktopWindow.size('1280').height, 840);
  await Promise.all([show(true), show(true), show(false), show(false)]);
  assert.deepEqual(main.log, ['layout true', 'status false', 'navigationIndicator false',
    'navigationIndicator true', 'status true', 'layout false']);
  detach();
  const buttons = attach(status.FULL_SCREEN);
  buttons.getWindowAvoidArea = type => ({ bottomRect: { height: type === 0 ? 38 : 0 },
    leftRect: { width: 0 }, rightRect: { width: 0 } });
  buttons.getWindowDecorVisible = () => true;
  buttons.setWindowDecorVisible = value => buttons.log.push('decor ' + value);
  await show(true);
  assert(available() && fullscreen());
  await toggle();
  assert(available() && !fullscreen());
  assert.deepEqual(buttons.log, ['decor false', 'layout true', 'status false', 'navigation false',
    'navigation true', 'status true', 'layout false', 'decor true']);
  await Promise.all([toggle(), toggle(), show(false)]);
  assert.deepEqual(buttons.log.slice(8), buttons.log.slice(0, 8));
  assert(!available() && !buttons.onStatus);
  detach();
  const hidden = attach(status.FULL_SCREEN, { isLayoutFullScreen: true, isFullScreen: true });
  hidden.getWindowAvoidArea = () => ({ bottomRect: { height: 0 }, leftRect: { width: 0 }, rightRect: { width: 0 } });
  await show(true);
  await show(false);
  assert.deepEqual(hidden.log, []);
  detach();
  barsSupported = false;
  const unavailable = attach(status.FULL_SCREEN);
  await show(true);
  await show(false);
  assert.deepEqual(unavailable.log, ['layout true', 'layout false']);
  detach();
  barsSupported = true;
  const split = attach(status.SPLIT_SCREEN);
  await show(true);
  assert(!available());
  await toggle();
  await show(false);
  assert.deepEqual(split.log, []);
  detach();
  deviceInfo.deviceType = '2in1';
  for (const mode of [status.FLOATING, status.MAXIMIZE]) {
    const pc = attach(mode);
    await show(true);
    await show(false);
    assert.deepEqual(pc.log, ['maximize 3', mode === status.FLOATING ? 'recover' : 'maximize 1']);
    detach();
  }
  const pc = attach(status.FLOATING);
  await show(true);
  assert(available() && fullscreen());
  pc.mode = status.SPLIT_SCREEN;
  pc.onStatus(pc.mode);
  assert(!available() && !fullscreen());
  pc.mode = status.FLOATING;
  pc.onStatus(pc.mode);
  assert(available() && !fullscreen());
  await show(false);
  assert.deepEqual(pc.log, ['maximize 3']);
  detach();
  const resize = attach(status.FLOATING);
  await show(true);
  await toggle();
  assert(available() && !fullscreen());
  await toggle();
  assert(available() && fullscreen());
  await show(false);
  assert.deepEqual(resize.log, ['maximize 3', 'recover', 'maximize 3', 'recover']);
  detach();
  deviceInfo.deviceType = 'tablet';
  const stale = attach(status.FULL_SCREEN);
  const first = show(true);
  detach();
  const next = attach(status.FULL_SCREEN);
  next.setWindowLayoutFullScreen = async () => { throw Error('unsupported'); };
  await first;
  assert.deepEqual(stale.log, []);
  await show(true);
  await show(false);
  assert.deepEqual(next.log, ['status false', 'navigationIndicator false', 'navigationIndicator true', 'status true']);
  console.log('desktop: aspect, drag, tablet gestures and buttons, immersive toggle, split, system maximize, recovery and stage replacement OK');
}
Promise.all([checkWindow(), require('./check-touch.cjs')(load), require('./check-clipboard.cjs')(load),
  require('./check-ime.cjs')(load), require('./check-downloads.cjs')(load)])
  .catch(e => { console.error(e); process.exitCode = 1; });
