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
