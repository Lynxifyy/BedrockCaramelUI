'use strict';

// Runs the real bundle (dist/caramelui.js) against a simulated Frida runtime and
// a recorder for GL. This is the closest thing to a device test that can run in
// CI: it proves the hook addresses verify, the hooks fire, the GL pipeline
// compiles and draws, and a wrong build is refused instead of crashing.

const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const { Device } = require('./fakedevice');
const offsets = require('../offsets/mcpe-26.60.4.json');

const ROOT = path.resolve(__dirname, '..');
const BUNDLE = fs.readFileSync(path.join(ROOT, 'dist', 'caramelui.js'), 'utf8');
const GAME_SIZE = 0x0ac40000;

function slotOf(className, role) {
  return offsets.classes[className].slots.filter((slot) => slot.role === role)[0];
}

/** Writes the recorded signature bytes of every hook target into the fake module. */
function plantSignatures(device, breakAt) {
  const targets = [
    ['DefaultUIRendererCompositorStage', 'render'],
    ['OreUI::View', 'OnReadyForBindings'],
  ];
  for (const [className, role] of targets) {
    const slot = slotOf(className, role);
    const rva = parseInt(slot.address, 16);
    const tokens = slot.signature.trim().split(/\s+/);
    tokens.forEach((token, index) => {
      const value = token === '??' ? 0 : parseInt(token, 16);
      device.writeAt(device.gameBase + rva + index, new Uint8Array([value]));
    });
    if (breakAt === rva) {
      device.writeAt(device.gameBase + rva, new Uint8Array([0xff, 0xff, 0xff, 0xff]));
    }
  }
}

function boot(options) {
  const settings = options || {};
  const device = new Device({ gameSize: GAME_SIZE, moduleApi: settings.moduleApi });
  plantSignatures(device, settings.breakAt);
  const frida = device.frida;
  const factory = new Function(
    'Process', 'Module', 'Memory', 'Interceptor', 'NativeFunction', 'console', 'rpc', 'Date', 'setTimeout', 'clearTimeout',
    BUNDLE
  );
  factory(frida.Process, frida.Module, frida.Memory, frida.Interceptor, frida.NativeFunction,
    frida.console, frida.rpc, frida.Date, frida.setTimeout, frida.clearTimeout);
  return device;
}

test('the payload hooks every documented target on 26.60.4', () => {
  const device = boot();
  const render = device.hookAt(device.gameBase + parseInt(slotOf('DefaultUIRendererCompositorStage', 'render').address, 16));
  const bindings = device.hookAt(device.gameBase + parseInt(slotOf('OreUI::View', 'OnReadyForBindings').address, 16));
  assert.strictEqual(render.length, 1, 'compositor stage hooked');
  assert.strictEqual(bindings.length, 1, 'OreUI view hooked');
  assert.ok(device.hookAt(device.eglSwapBuffers.value).length === 1, 'eglSwapBuffers hooked');
  assert.deepStrictEqual(device.errors, []);
});

test('the payload runs on the Frida 17 module API too', () => {
  const device = boot({ moduleApi: 'modern' });
  assert.strictEqual(device.frida.Module.findExportByName, undefined, 'no legacy lookup available');
  assert.ok(device.hookAt(device.eglSwapBuffers.value).length === 1, 'still hooks the swap');
  const swap = device.hookAt(device.eglSwapBuffers.value)[0];
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  assert.strictEqual(device.glCount('glDrawArrays'), 2, 'and still draws');
  assert.deepStrictEqual(device.errors, []);
});

test('a build whose bytes do not match is refused, not hooked', () => {
  const rva = parseInt(slotOf('DefaultUIRendererCompositorStage', 'render').address, 16);
  const device = boot({ breakAt: rva });
  assert.strictEqual(device.hookAt(device.gameBase + rva).length, 0, 'no hook on the mismatched target');
  assert.ok(device.errors.some((line) => /mismatch/.test(line)), 'the refusal is reported: ' + device.errors.join(' | '));
  assert.ok(device.hookAt(device.eglSwapBuffers.value).length === 1, 'the rest still runs');
});

test('the badge draws before any route is known', () => {
  const device = boot();
  device.hookAt(device.eglSwapBuffers.value)[0].callbacks.onEnter([
    new device.Pointer(device, 1), new device.Pointer(device, 2),
  ]);
  assert.strictEqual(device.glCount('glDrawArrays'), 2, 'solids + glyphs');
  assert.strictEqual(device.frida.rpc.exports.state().detection.menu, false);
});

test('a menu route switches the overlay to the full skin', () => {
  const device = boot();
  const bindings = device.hookAt(device.gameBase + parseInt(slotOf('OreUI::View', 'OnReadyForBindings').address, 16))[0];
  const view = device.makeViewWithStrings(['oreui:play', 'vanilla']);
  bindings.callbacks.onEnter([view]);
  const swap = device.hookAt(device.eglSwapBuffers.value)[0];
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  const state = device.frida.rpc.exports.state();
  assert.strictEqual(state.detection.menu, true);
  assert.strictEqual(state.detection.route, 'oreui:play');
  assert.strictEqual(state.overlay, true);
  assert.strictEqual(device.glCount('glDrawArrays'), 2);
  const vertices = device.draws().reduce((total, call) => total + call[3], 0);
  assert.ok(vertices > 200, 'the menu is made of many triangles: ' + vertices);
});

test('the skin uses the game context size and uploads the font once', () => {
  const device = boot();
  const bindings = device.hookAt(device.gameBase + parseInt(slotOf('OreUI::View', 'OnReadyForBindings').address, 16))[0];
  bindings.callbacks.onEnter([device.makeViewWithStrings(['play'])]);
  const swap = device.hookAt(device.eglSwapBuffers.value)[0];
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  const viewports = device.glCalls.filter((call) => call[0] === 'glViewport');
  assert.deepStrictEqual(viewports[0], ['glViewport', 0, 0, 1280, 720]);
  assert.strictEqual(device.glCount('glTexImage2D'), 1, 'font atlas uploaded once, not per frame');
  assert.strictEqual(device.glCount('glCreateShader'), 2, 'shaders compiled once');
});

test('rpc control can force the skin on and off', () => {
  const device = boot();
  const swap = device.hookAt(device.eglSwapBuffers.value)[0];
  assert.strictEqual(device.frida.rpc.exports.override('on'), 'on');
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  assert.strictEqual(device.frida.rpc.exports.state().detection.menu, true);
  assert.strictEqual(device.frida.rpc.exports.override('off'), 'off');
  const before = device.glCount('glDrawArrays');
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  const state = device.frida.rpc.exports.state();
  assert.strictEqual(state.detection.menu, false);
  assert.strictEqual(state.detection.override, 'off');
  assert.ok(device.glCount('glDrawArrays') >= before);
});

test('the compositor hook keeps the frame signal alive', () => {
  const device = boot();
  const render = device.hookAt(device.gameBase + parseInt(slotOf('DefaultUIRendererCompositorStage', 'render').address, 16))[0];
  render.callbacks.onEnter([]);
  const state = device.frida.rpc.exports.state();
  assert.ok(state.detection.frameAgeMs !== null, 'the UI frame was noted');
});

test('a failing GL driver disables the overlay instead of throwing every frame', () => {
  const device = new Device({ gameSize: GAME_SIZE });
  plantSignatures(device);
  device.impls.set(device.exports.get('glGetProgramiv').value, (program, key, out) => {
    out.writeInt(0);
  });
  const frida = device.frida;
  const factory = new Function(
    'Process', 'Module', 'Memory', 'Interceptor', 'NativeFunction', 'console', 'rpc', 'Date', 'setTimeout', 'clearTimeout',
    BUNDLE
  );
  factory(frida.Process, frida.Module, frida.Memory, frida.Interceptor, frida.NativeFunction,
    frida.console, frida.rpc, frida.Date, frida.setTimeout, frida.clearTimeout);
  const swap = device.hookAt(device.eglSwapBuffers.value)[0];
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  const state = device.frida.rpc.exports.state();
  assert.strictEqual(state.broken !== null, true, 'the failure is recorded');
  assert.ok(device.errors.some((line) => /overlay disabled/.test(line)));
  assert.doesNotThrow(() => {
    swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  }, 'later frames are no-ops');
});

test('without eglQuerySurface the size comes from the GL viewport', () => {
  const device = new Device({ gameSize: GAME_SIZE });
  plantSignatures(device);
  device.exports.delete('eglQuerySurface');
  const frida = device.frida;
  const factory = new Function(
    'Process', 'Module', 'Memory', 'Interceptor', 'NativeFunction', 'console', 'rpc', 'Date', 'setTimeout', 'clearTimeout',
    BUNDLE
  );
  factory(frida.Process, frida.Module, frida.Memory, frida.Interceptor, frida.NativeFunction,
    frida.console, frida.rpc, frida.Date, frida.setTimeout, frida.clearTimeout);
  const swap = device.hookAt(device.eglSwapBuffers.value)[0];
  swap.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
  const viewports = device.glCalls.filter((call) => call[0] === 'glViewport');
  assert.deepStrictEqual(viewports[0], ['glViewport', 0, 0, 1280, 720]);
  assert.deepStrictEqual(device.errors, []);
});

test('unload detaches every hook', () => {
  const device = boot();
  device.frida.rpc.exports.unload();
  assert.ok(device.hooks.every((hook) => hook.detached), 'all hooks detached');
});
