'use strict';

// Runs the real bundle (dist/caramelui.js) against a simulated Frida runtime and
// a recorder for GL. This is the closest thing to a device test that can run in
// CI: it proves the hook addresses verify, the hooks fire, the GL pipeline
// compiles and draws, and a wrong build is refused instead of crashing.
//
// The suite runs once per shipped profile: the payload picks a profile from the
// loaded library's size, so every profile in offsets/ has to drive the overlay
// on its own.

const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const { Device } = require('./fakedevice');

const ROOT = path.resolve(__dirname, '..');
const BUNDLE = fs.readFileSync(path.join(ROOT, 'dist', 'caramelui.js'), 'utf8');
const PROFILES = fs.readdirSync(path.join(ROOT, 'offsets'))
  .filter((name) => /^mcpe-.*\.json$/.test(name))
  .sort()
  .map((name) => JSON.parse(fs.readFileSync(path.join(ROOT, 'offsets', name), 'utf8')));

function slotOf(profile, className, role) {
  return profile.classes[className].slots.filter((slot) => slot.role === role)[0];
}

/** Writes the recorded signature bytes of every hook target into the fake module. */
function plantSignatures(device, profile, breakAt) {
  const targets = [
    ['DefaultUIRendererCompositorStage', 'render'],
    ['OreUI::View', 'OnReadyForBindings'],
  ];
  for (const [className, role] of targets) {
    const slot = slotOf(profile, className, role);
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

function run(device) {
  const frida = device.frida;
  const factory = new Function(
    'Process', 'Module', 'Memory', 'Interceptor', 'NativeFunction', 'console', 'rpc', 'Date', 'setTimeout', 'clearTimeout',
    BUNDLE
  );
  factory(frida.Process, frida.Module, frida.Memory, frida.Interceptor, frida.NativeFunction,
    frida.console, frida.rpc, frida.Date, frida.setTimeout, frida.clearTimeout);
  return device;
}

function boot(profile, options) {
  const settings = options || {};
  const device = new Device({ gameSize: profile.game.librarySize, moduleApi: settings.moduleApi });
  plantSignatures(device, profile, settings.breakAt);
  return run(device);
}

function swap(device) {
  return device.hookAt(device.eglSwapBuffers.value)[0];
}

function swapOnce(device) {
  swap(device).callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
}

test('every shipped profile is picked by its own signature, not by a size', () => {
  assert.ok(PROFILES.length >= 2, 'more than one build is supported');
  const sizes = PROFILES.map((profile) => profile.game.librarySize);
  assert.strictEqual(new Set(sizes).size, sizes.length, 'no two profiles share a size');
  for (const profile of PROFILES) {
    const device = boot(profile);
    const state = device.frida.rpc.exports.state();
    assert.strictEqual(state.game, profile.game.versionLabel);
    assert.strictEqual(state.librarySize, profile.game.librarySize);
    // Frida reports the mapped span, which is not the APK file's length: the
    // payload has to pick the profile without ever comparing the two.
    assert.notStrictEqual(device.moduleSize, profile.game.librarySize,
      'the fake device reports a span that differs from the file size');
    assert.strictEqual(state.librarySpan, device.moduleSize);
  }
});

test('a module span that matches no library size still selects the right profile', () => {
  for (const profile of PROFILES) {
    const device = new Device({
      gameSize: profile.game.librarySize,
      moduleSize: profile.game.librarySize + 12345,
    });
    plantSignatures(device, profile);
    run(device);
    assert.strictEqual(device.frida.rpc.exports.state().game, profile.game.versionLabel,
      'the bytes decided, not the span');
    assert.deepStrictEqual(device.errors, []);
  }
});

test('the payload reads its bytes through the pointer, as Frida 17 requires', () => {
  const device = boot(PROFILES[0]);
  assert.strictEqual(device.frida.Memory.readByteArray, undefined,
    'the old Memory.readByteArray(pointer, length) is not available');
  assert.strictEqual(device.frida.rpc.exports.state().game, PROFILES[0].game.versionLabel,
    'and the signatures were still verified');
});

for (const profile of PROFILES) {
  const label = profile.game.versionLabel;
  const renderRva = parseInt(slotOf(profile, 'DefaultUIRendererCompositorStage', 'render').address, 16);
  const bindingsRva = parseInt(slotOf(profile, 'OreUI::View', 'OnReadyForBindings').address, 16);

  test('on ' + label + ': the payload hooks every documented target', () => {
    const device = boot(profile);
    assert.strictEqual(device.hookAt(device.gameBase + renderRva).length, 1, 'compositor stage hooked');
    assert.strictEqual(device.hookAt(device.gameBase + bindingsRva).length, 1, 'OreUI view hooked');
    assert.ok(device.hookAt(device.eglSwapBuffers.value).length === 1, 'eglSwapBuffers hooked');
    assert.strictEqual(device.hookAt(device.eglSwapBuffersWithDamageKHR.value).length, 0,
      'and only that one: a second swap hook would draw every frame twice');
    assert.strictEqual(device.hooks.length, 3, 'two game hooks and one swap hook');
    assert.deepStrictEqual(device.errors, []);
  });

  test('on ' + label + ': without eglSwapBuffers the damage-aware one is used instead', () => {
    const device = new Device({ gameSize: profile.game.librarySize });
    plantSignatures(device, profile);
    device.exports.delete('eglSwapBuffers');
    run(device);
    assert.strictEqual(device.hookAt(device.eglSwapBuffersWithDamageKHR.value).length, 1);
    const hook = device.hookAt(device.eglSwapBuffersWithDamageKHR.value)[0];
    hook.callbacks.onEnter([new device.Pointer(device, 1), new device.Pointer(device, 2)]);
    assert.strictEqual(device.glCount('glDrawArrays'), 2, 'one frame: solids + glyphs, not four');
  });

  test('on ' + label + ': a route held in a libc++ std::string is still read', () => {
    const device = boot(profile);
    const hook = device.hookAt(device.gameBase + bindingsRva)[0];
    // Short strings live inside the object (size << 1, then the characters), so
    // there is no pointer to follow; the heap layout is the other case.
    hook.callbacks.onEnter([device.makeViewWithStdStrings(['oreui:play'])]);
    assert.strictEqual(device.frida.rpc.exports.state().detection.route, 'oreui:play');
    const second = boot(profile);
    second.hookAt(second.gameBase + bindingsRva)[0]
      .callbacks.onEnter([second.makeViewWithStdStrings(['oreui:play', 'a-string-far-too-long-for-sso'])]);
    assert.strictEqual(second.frida.rpc.exports.state().detection.route, 'oreui:play');
  });

  test('on ' + label + ': the payload runs on the Frida 17 module API too', () => {
    const device = boot(profile, { moduleApi: 'modern' });
    assert.strictEqual(device.frida.Module.findExportByName, undefined, 'no legacy lookup available');
    assert.ok(device.hookAt(device.eglSwapBuffers.value).length === 1, 'still hooks the swap');
    swapOnce(device);
    assert.strictEqual(device.glCount('glDrawArrays'), 2, 'and still draws');
    assert.deepStrictEqual(device.errors, []);
  });

  test('on ' + label + ': a build whose bytes do not match is refused, not hooked', () => {
    const device = boot(profile, { breakAt: renderRva });
    assert.strictEqual(device.hookAt(device.gameBase + renderRva).length, 0, 'no hook on the mismatched target');
    assert.ok(device.errors.some((line) => /mismatch/.test(line)),
      'the refusal is reported: ' + device.errors.join(' | '));
    assert.deepStrictEqual(device.hooks, [],
      'and nothing is hooked at all: an unrecognised build is not ours to draw over');
    assert.strictEqual(device.glCount('glDrawArrays'), 0, 'nothing is drawn either');
  });

  test('on ' + label + ': the badge draws before any route is known', () => {
    const device = boot(profile);
    swapOnce(device);
    assert.strictEqual(device.glCount('glDrawArrays'), 2, 'solids + glyphs');
    assert.strictEqual(device.frida.rpc.exports.state().detection.menu, false);
  });

  test('on ' + label + ': a menu route switches the overlay to the full skin', () => {
    const device = boot(profile);
    device.hookAt(device.gameBase + bindingsRva)[0]
      .callbacks.onEnter([device.makeViewWithStrings(['oreui:play', 'vanilla'])]);
    swapOnce(device);
    const state = device.frida.rpc.exports.state();
    assert.strictEqual(state.detection.menu, true);
    assert.strictEqual(state.detection.route, 'oreui:play');
    assert.strictEqual(state.overlay, true);
    assert.strictEqual(device.glCount('glDrawArrays'), 2);
    const vertices = device.draws().reduce((total, call) => total + call[3], 0);
    assert.ok(vertices > 200, 'the menu is made of many triangles: ' + vertices);
  });

  test('on ' + label + ': the skin uses the game context size and uploads the font once', () => {
    const device = boot(profile);
    device.hookAt(device.gameBase + bindingsRva)[0].callbacks.onEnter([device.makeViewWithStrings(['play'])]);
    swapOnce(device);
    swapOnce(device);
    const viewports = device.glCalls.filter((call) => call[0] === 'glViewport');
    assert.deepStrictEqual(viewports[0], ['glViewport', 0, 0, 1280, 720]);
    assert.strictEqual(device.glCount('glTexImage2D'), 1, 'font atlas uploaded once, not per frame');
    assert.strictEqual(device.glCount('glCreateShader'), 2, 'shaders compiled once');
  });

  test('on ' + label + ': rpc control can force the skin on and off', () => {
    const device = boot(profile);
    assert.strictEqual(device.frida.rpc.exports.override('on'), 'on');
    swapOnce(device);
    assert.strictEqual(device.frida.rpc.exports.state().detection.menu, true);
    assert.strictEqual(device.frida.rpc.exports.override('off'), 'off');
    const before = device.glCount('glDrawArrays');
    swapOnce(device);
    const state = device.frida.rpc.exports.state();
    assert.strictEqual(state.detection.menu, false);
    assert.strictEqual(state.detection.override, 'off');
    assert.ok(device.glCount('glDrawArrays') >= before);
  });

  test('on ' + label + ': the compositor hook keeps the frame signal alive', () => {
    const device = boot(profile);
    device.hookAt(device.gameBase + renderRva)[0].callbacks.onEnter([]);
    const state = device.frida.rpc.exports.state();
    assert.ok(state.detection.frameAgeMs !== null, 'the UI frame was noted');
  });

  test('on ' + label + ': a failing GL driver disables the overlay instead of throwing every frame', () => {
    const device = new Device({ gameSize: profile.game.librarySize });
    plantSignatures(device, profile);
    device.impls.set(device.exports.get('glGetProgramiv').value, (program, key, out) => {
      out.writeInt(0);
    });
    run(device);
    swapOnce(device);
    const state = device.frida.rpc.exports.state();
    assert.strictEqual(state.broken !== null, true, 'the failure is recorded');
    assert.ok(device.errors.some((line) => /overlay disabled/.test(line)));
    assert.doesNotThrow(() => swapOnce(device), 'later frames are no-ops');
  });

  test('on ' + label + ': without eglQuerySurface the size comes from the GL viewport', () => {
    const device = new Device({ gameSize: profile.game.librarySize });
    plantSignatures(device, profile);
    device.exports.delete('eglQuerySurface');
    run(device);
    swapOnce(device);
    const viewports = device.glCalls.filter((call) => call[0] === 'glViewport');
    assert.deepStrictEqual(viewports[0], ['glViewport', 0, 0, 1280, 720]);
    assert.deepStrictEqual(device.errors, []);
  });

  test('on ' + label + ': unload detaches every hook', () => {
    const device = boot(profile);
    device.frida.rpc.exports.unload();
    assert.ok(device.hooks.every((hook) => hook.detached), 'all hooks detached');
  });
}

test('a library no profile knows is reported instead of guessed at', () => {
  const device = new Device({ gameSize: 0x0ac40000 + 0x1000 });
  run(device);
  assert.deepStrictEqual(device.hooks, [], 'nothing is hooked');
  assert.strictEqual(device.frida.rpc.exports.state().game, null, 'and state() says so');
  assert.ok(device.errors.some((line) => /not a supported build/.test(line)),
    'the refusal lists the supported builds: ' + device.errors.join(' | '));
  for (const profile of PROFILES) {
    assert.ok(device.errors[0].includes(profile.game.versionLabel),
      'the error names ' + profile.game.versionLabel);
  }
});
