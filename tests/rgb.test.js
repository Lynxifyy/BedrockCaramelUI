'use strict';

const test = require('node:test');
const assert = require('node:assert');

const rgb = require('../src/rgb');

function close(actual, expected, tolerance) {
  const limit = tolerance === undefined ? 0.01 : tolerance;
  assert.ok(Math.abs(actual - expected) <= limit, actual + ' !~ ' + expected);
}

test('the hue wheel lands on the primaries', () => {
  assert.deepStrictEqual(rgb.hsvToRgb(0, 1, 1), [1, 0, 0]);
  const green = rgb.hsvToRgb(1 / 3, 1, 1);
  close(green[0], 0);
  close(green[1], 1);
  close(green[2], 0);
  const blue = rgb.hsvToRgb(2 / 3, 1, 1);
  close(blue[0], 0);
  close(blue[2], 1);
});

test('hue wraps in both directions', () => {
  assert.deepStrictEqual(rgb.hsvToRgb(1, 1, 1), rgb.hsvToRgb(0, 1, 1));
  assert.deepStrictEqual(rgb.hsvToRgb(-0.5, 1, 1), rgb.hsvToRgb(0.5, 1, 1));
});

test('the rainbow ramp is ordered and wraps', () => {
  const first = rgb.rainbow(0, 8, 0);
  const second = rgb.rainbow(1, 8, 0);
  assert.notDeepStrictEqual(first, second);
  const wrapped = rgb.rainbow(8, 8, 0);
  assert.deepStrictEqual(wrapped, first);
});

test('time animates the ramp', () => {
  const now = rgb.rainbow(0, 4, 0);
  const later = rgb.rainbow(0, 4, 2);
  assert.notDeepStrictEqual(now, later);
});

test('the panel gradient darkens from top to bottom', () => {
  const [top, middle, bottom] = rgb.panelGradient(0.5, 0);
  const luminance = (color) => color[0] + color[1] + color[2];
  assert.ok(luminance(top) >= luminance(middle));
  assert.ok(luminance(middle) >= luminance(bottom));
});

test('alpha is clamped into range', () => {
  assert.strictEqual(rgb.rgba([1, 1, 1], 4)[3], 1);
  assert.strictEqual(rgb.rgba([1, 1, 1], -1)[3], 0);
});

test('mixing and shading stay inside the colour cube', () => {
  const mixed = rgb.mix([0, 0, 0], [1, 1, 1], 0.5);
  assert.deepStrictEqual(mixed, [0.5, 0.5, 0.5]);
  const brighter = rgb.shade([0.5, 0.5, 0.5], 1.5);
  assert.ok(brighter[0] > 0.5 && brighter[0] <= 1);
  const darker = rgb.shade([0.5, 0.5, 0.5], 0.5);
  assert.ok(darker[0] < 0.5);
});

test('non-finite input never produces NaN colours', () => {
  const color = rgb.hsvToRgb(Number.NaN, Number.NaN, Number.NaN);
  for (const channel of color) {
    assert.ok(Number.isFinite(channel));
    assert.ok(channel >= 0 && channel <= 1);
  }
});
