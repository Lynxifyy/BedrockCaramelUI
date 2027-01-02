// The library's export table is declared in three places — the code that defines
// the symbols, the version script that keeps everything else local, and the CI
// step that reads `readelf --dyn-syms` — and a launcher only sees the result. These
// tests keep the first two in step, so the exported ABI is one list, not three.

const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const ROOT = path.dirname(__dirname);

test('the version script lists every entry point entry.cpp defines', () => {
  const script = fs.readFileSync(path.join(ROOT, 'native', 'libcaramelui.map'), 'utf8');
  const listed = [...script.matchAll(/^\s{4}([A-Za-z_][\w]*);$/gm)].map((m) => m[1]).sort();

  const source = fs.readFileSync(path.join(ROOT, 'mod', 'android', 'entry.cpp'), 'utf8');
  const defined = [
    ...source.matchAll(
      /extern "C" __attribute__\(\(visibility\("default"\)\)\)[\s\S]*?\b(\w+)\s*\(/g,
    ),
  ]
    .map((m) => m[1])
    .sort();

  assert.deepStrictEqual(listed, defined);
  assert.ok(listed.length >= 10, `only ${listed.length} exports listed`);
});

test('every loader entry point a launcher asks for is exported', () => {
  const script = fs.readFileSync(path.join(ROOT, 'native', 'libcaramelui.map'), 'utf8');
  // preloader-android asks for these in this order and stops at the first it finds.
  for (const symbol of [
    'PLGetModRegistration',
    'PLMod_Load',
    'PLMod_Enable',
    'PLMod_Disable',
    'PLMod_Unload',
    'LeviMod_Load',
    'JNI_OnLoad',
  ]) {
    assert.ok(script.includes(`${symbol};`), `${symbol} is not in native/libcaramelui.map`);
  }
  assert.ok(!/shadowhook/.test(script), 'a ShadowHook symbol is exported');
});

test('every exported entry point logs before it decides anything', () => {
  // The 2.0.2 device run left no caramel.log at all, and there was no way to tell
  // "the loader never loaded us" from "we loaded and chose to do nothing". Every
  // entry point now calls log_entry() first, so its presence is checkable here.
  const source = fs.readFileSync(path.join(ROOT, 'mod', 'android', 'entry.cpp'), 'utf8');
  const bodies = [
    ...source.matchAll(
      /extern "C" __attribute__\(\(visibility\("default"\)\)\)[^;{]*\{([\s\S]*?)\n\}/g,
    ),
  ].map((m) => m[1]);

  assert.ok(bodies.length >= 10, `only ${bodies.length} entry points found`);
  for (const body of bodies) {
    assert.ok(
      /log_entry\("(PLMod_Load|PLMod_Enable|PLMod_Disable|PLMod_Unload|LeviMod_Load|PLGetModRegistration|JNI_OnLoad|universe_init|universe_tick|universe_shutdown)"/.test(
        body,
      ),
      `an entry point does not call log_entry(): ${body.trim().split('\n')[0]}`,
    );
  }

  // And the C++ registration's four lifecycle callbacks do too.
  for (const phase of ['load', 'enable', 'disable', 'unload']) {
    assert.ok(
      source.includes(`log_entry("PLGetModRegistration.${phase}")`),
      `PLGetModRegistration.${phase} does not log`,
    );
  }
});
