'use strict';

const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const profilesOf = require('../src/profiles');
const sig = require('../src/sig');

const ROOT = path.resolve(__dirname, '..');
const PROFILES = fs.readdirSync(path.join(ROOT, 'offsets'))
  .filter((name) => /^mcpe-.*\.json$/.test(name))
  .sort()
  .map((name) => JSON.parse(fs.readFileSync(path.join(ROOT, 'offsets', name), 'utf8')));

const sample = {
  game: { versionLabel: 'test', librarySize: 1000 },
  classes: {
    DefaultUIRendererCompositorStage: { slots: [{ slot: 6, address: '0x10', role: 'render', signature: '' }] },
    'OreUI::View': { slots: [{ slot: 26, address: '0x20', role: 'OnReadyForBindings', signature: '' }] },
  },
};

test('the profile is chosen by the exact library size', () => {
  assert.strictEqual(profilesOf.pickBySize([sample], 1000), sample);
  assert.strictEqual(profilesOf.pickBySize([sample], 999), null);
  assert.strictEqual(profilesOf.pickBySize([sample], 1001), null);
});

test('a missing or junk size picks nothing instead of throwing', () => {
  assert.strictEqual(profilesOf.pickBySize([sample], undefined), null);
  assert.strictEqual(profilesOf.pickBySize([sample], NaN), null);
  assert.strictEqual(profilesOf.pickBySize(null, 1000), null);
  assert.strictEqual(profilesOf.pickBySize([], 1000), null);
  assert.strictEqual(profilesOf.pickBySize([{ game: null }], 1000), null);
});

test('the hooks are the two role-named slots, as addresses', () => {
  const hooks = profilesOf.hooksOf(sample);
  assert.deepStrictEqual(hooks.render.address, 0x10);
  assert.deepStrictEqual(hooks.bindings.address, 0x20);
  assert.strictEqual(hooks.render.slot.slot, 6);
});

test('a profile without both roles has no hooks', () => {
  const noRender = JSON.parse(JSON.stringify(sample));
  noRender.classes.DefaultUIRendererCompositorStage.slots[0].role = null;
  assert.strictEqual(profilesOf.hooksOf(noRender), null);
  const noView = JSON.parse(JSON.stringify(sample));
  delete noView.classes['OreUI::View'];
  assert.strictEqual(profilesOf.hooksOf(noView), null);
  assert.strictEqual(profilesOf.hooksOf(null), null);
});

test('the supported builds are listed for the refusal message', () => {
  assert.strictEqual(profilesOf.describe([]), 'none');
  assert.strictEqual(profilesOf.describe([sample]), 'test (1000 bytes)');
  assert.match(profilesOf.describe(PROFILES), /26\.33/);
  assert.match(profilesOf.describe(PROFILES), /26\.60\.4/);
});

test('every shipped profile carries both hooks and a strong signature on each', () => {
  for (const profile of PROFILES) {
    const hooks = profilesOf.hooksOf(profile);
    assert.notStrictEqual(hooks, null, profile.game.versionLabel + ' has both hook roles');
    for (const target of [hooks.render, hooks.bindings]) {
      const pattern = sig.parseSignature(target.slot.signature);
      assert.notStrictEqual(pattern, null, profile.game.versionLabel + ' signature parses');
      assert.ok(sig.fixedBytes(pattern) >= 8,
        profile.game.versionLabel + ' signature has ' + sig.fixedBytes(pattern) + ' fixed bytes');
    }
  }
});

test('every shipped profile names its own build', () => {
  const seen = new Set();
  for (const profile of PROFILES) {
    const game = profile.game;
    assert.strictEqual(game.package, 'com.mojang.minecraftpe');
    assert.strictEqual(game.abi, 'arm64-v8a');
    assert.match(game.versionName, /^1\.26\.\d+\.\d+$/);
    assert.match(game.librarySha256, /^[0-9a-f]{64}$/);
    assert.ok(game.librarySize > 300 * 1024 * 1024, game.versionLabel + ' is a full library');
    const key = game.versionLabel;
    assert.ok(!seen.has(key), 'no duplicate label ' + key);
    seen.add(key);
    for (const [name, klass] of Object.entries(profile.classes)) {
      assert.strictEqual(klass.slots.length, klass.slotCount, name + ' slot count matches its rows');
      assert.match(klass.vtable, /^0x[0-9a-f]+$/);
    }
  }
});
