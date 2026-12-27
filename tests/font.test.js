'use strict';

const test = require('node:test');
const assert = require('node:assert');

const font = require('../src/font');

test('the glyph table decodes to 128 rows of 8 bytes', () => {
  const data = font.bitmap();
  assert.strictEqual(data.length, 128 * 8);
  assert.strictEqual(font.bitmap(), data, 'decoded once and cached');
});

test('a known glyph keeps its shape', () => {
  // font8x8_basic, U+0041 (A)
  const rows = [0x0c, 0x1e, 0x33, 0x33, 0x3f, 0x33, 0x33, 0x00];
  for (let row = 0; row < 8; row += 1) {
    assert.strictEqual(font.glyphRow(0x41, row), rows[row], 'row ' + row);
  }
});

test('unknown and control characters fall back to "?"', () => {
  const question = [0x1e, 0x33, 0x30, 0x18, 0x0c, 0x00, 0x0c, 0x00];
  for (const code of [0x150, 0, 10, Number.NaN]) {
    assert.strictEqual(font.glyphIndex(code), 63);
    assert.strictEqual(font.glyphRow(code, 0), question[0]);
  }
});

test('rows outside the glyph are blank instead of crashing', () => {
  assert.strictEqual(font.glyphRow(0x41, -1), 0);
  assert.strictEqual(font.glyphRow(0x41, 8), 0);
});

test('the atlas is one byte per pixel, 128 glyphs wide', () => {
  const atlas = font.atlasData();
  assert.strictEqual(atlas.length, font.ATLAS_WIDTH * font.ATLAS_HEIGHT);
  assert.strictEqual(font.ATLAS_WIDTH, 1024);
  assert.strictEqual(font.ATLAS_HEIGHT, 8);
  const litPixels = atlas.reduce((total, value) => total + (value === 255 ? 1 : 0), 0);
  assert.ok(litPixels > 1500 && litPixels < 30000, 'lit pixels: ' + litPixels);
});

test('bit 0 of a row is the leftmost pixel', () => {
  const atlas = font.atlasData();
  const glyphX = 0x41 * font.GLYPH_WIDTH;
  // 0x0C = 0b00001100 -> pixels 2 and 3.
  assert.strictEqual(atlas[glyphX + 0], 0);
  assert.strictEqual(atlas[glyphX + 1], 0);
  assert.strictEqual(atlas[glyphX + 2], 255);
  assert.strictEqual(atlas[glyphX + 3], 255);
  assert.strictEqual(atlas[glyphX + 4], 0);
});

test('glyph uv coordinates tile the atlas without gaps', () => {
  const a = font.glyphUV(0x41);
  assert.ok(Math.abs(a.u0 - (65 * 8) / 1024) < 1e-9);
  assert.ok(Math.abs(a.u1 - (66 * 8) / 1024) < 1e-9);
  assert.strictEqual(a.v0, 0);
  assert.strictEqual(a.v1, 1);
  assert.deepStrictEqual(font.glyphUV(0x2000), font.glyphUV(0x3f), 'unknown -> ?');
});

test('text width scales with the pixel size', () => {
  assert.strictEqual(font.textWidth('PLAY', 1), 4 * 8);
  assert.strictEqual(font.textWidth('PLAY', 3), 4 * 8 * 3);
  assert.strictEqual(font.textWidth('', 4), 0);
  assert.strictEqual(font.textWidth('AB', Number.NaN), 2 * 8);
});

test('the base64 decoder matches the encoder for known inputs', () => {
  assert.deepStrictEqual(Array.from(font.decodeBase64('QUJD')), [65, 66, 67]);
  assert.deepStrictEqual(Array.from(font.decodeBase64('AA==')), [0]);
  assert.deepStrictEqual(Array.from(font.decodeBase64('')), []);
  assert.throws(() => font.decodeBase64('!!!!'), /bad base64/);
});
