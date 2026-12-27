'use strict';

const test = require('node:test');
const assert = require('node:assert');

const sig = require('../src/sig');
const offsets = require('../offsets/mcpe-26.60.4.json');

function bytesFrom(hex) {
  return new Uint8Array(hex.trim().split(/\s+/).map((value) => parseInt(value, 16)));
}

test('a signature parses into fixed bytes and wildcards', () => {
  const pattern = sig.parseSignature('FD ?? 03 A9');
  assert.deepStrictEqual(pattern, [0xfd, null, 0x03, 0xa9]);
});

test('junk is rejected instead of matching everything', () => {
  assert.strictEqual(sig.parseSignature(''), null);
  assert.strictEqual(sig.parseSignature('ZZ 00'), null);
  assert.strictEqual(sig.parseSignature('   '), null);
});

test('a wildcard signature with too few fixed bytes never matches', () => {
  const pattern = sig.parseSignature('FD ?? ?? ??');
  assert.strictEqual(sig.matchesSignature(bytesFrom('FD 00 00 00'), pattern, 8), false);
  assert.strictEqual(sig.matchesSignature(bytesFrom('FD 00 00 00'), pattern, 1), true);
});

test('the match compares the fixed bytes and ignores wildcards', () => {
  const pattern = sig.parseSignature('FD ?? 03 A9');
  assert.strictEqual(sig.matchesSignature(bytesFrom('FD 99 03 A9'), pattern, 2), true);
  assert.strictEqual(sig.matchesSignature(bytesFrom('FD 99 04 A9'), pattern, 2), false);
});

test('a short read cannot satisfy a long signature', () => {
  const pattern = sig.parseSignature('FD 03 03 A9');
  assert.strictEqual(sig.matchesSignature(bytesFrom('FD 03'), pattern, 2), false);
});

test('every hook target in the pack carries a usable signature', () => {
  const targets = [
    ['DefaultUIRendererCompositorStage', 'render'],
    ['OreUI::View', 'OnReadyForBindings'],
  ];
  for (const [className, role] of targets) {
    const klass = offsets.classes[className];
    assert.ok(klass, className + ' is in the pack');
    const slot = klass.slots.filter((entry) => entry.role === role)[0];
    assert.ok(slot, className + ' has a ' + role + ' slot');
    const pattern = sig.parseSignature(slot.signature);
    assert.ok(pattern, className + '.' + role + ' has a signature');
    assert.ok(sig.fixedBytes(pattern) >= 8, className + '.' + role + ' pins at least 8 bytes');
    assert.ok(parseInt(slot.address, 16) > 0, className + '.' + role + ' has an address');
  }
});

test('the pack describes the build the mod targets', () => {
  assert.strictEqual(offsets.game.package, 'com.mojang.minecraftpe');
  assert.strictEqual(offsets.game.versionName, '1.26.60.04');
  assert.strictEqual(offsets.game.abi, 'arm64-v8a');
  assert.match(offsets.game.librarySha256, /^[0-9a-f]{64}$/);
});
