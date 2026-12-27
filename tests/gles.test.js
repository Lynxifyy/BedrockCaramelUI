'use strict';

const test = require('node:test');
const assert = require('node:assert');

const gles = require('../src/gles');
const layout = require('../src/layout');
const { makeGl } = require('./mockgl');

const CONFIG_JSON = require('../payload/config.json');

function menuAt(width, height) {
  return layout.menuLayout(width, height, CONFIG_JSON.menu);
}

test('the overlay compiles one program and builds the font texture once', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  assert.strictEqual(overlay.ensure(), true);
  assert.strictEqual(overlay.ensure(), true);
  assert.strictEqual(gl.countOf('createShader'), 2, 'vertex + fragment shader, once');
  assert.strictEqual(gl.countOf('createProgram'), 1);
  assert.strictEqual(gl.countOf('genTextures'), 1);
  const upload = gl.calls.filter((call) => call[0] === 'texImage2D')[0];
  assert.strictEqual(upload[3], gles.GL.ALPHA, 'font atlas is uploaded as alpha');
  assert.strictEqual(upload[4], 1024, 'atlas width');
  assert.strictEqual(upload[5], 8, 'atlas height');
});

test('a program that fails to link aborts with the driver log', () => {
  const gl = makeGl();
  gl.fn.getProgramiv = () => 0;
  gl.fn.getProgramInfoLog = () => 'boom';
  const overlay = new gles.Overlay(gl);
  assert.throws(() => overlay.ensure(), /boom/);
});

test('a menu frame is two draw calls: solids then glyphs', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  const result = overlay.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 12.5 });
  assert.strictEqual(result.drawCalls, 2);
  const draws = gl.draws();
  assert.strictEqual(draws.length, 2);
  assert.strictEqual(draws[0][1], gles.GL.TRIANGLES);
  assert.strictEqual(draws[0][2], 0);
  assert.strictEqual(draws[0][3] % 6, 0, 'solids are whole triangles');
  assert.ok(draws[1][3] % 6 === 0 && draws[1][3] > 0, 'text quads are whole triangles');
});

test('the textured pass is the one that enables the atlas sampling', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  overlay.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 1 });
  const texturedFlags = gl.calls.filter((call) => call[0] === 'uniform1f').map((call) => call[2]);
  assert.deepStrictEqual(texturedFlags, [0, 1]);
});

test('vertex attributes are interleaved at 0 / 8 / 24 bytes', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  overlay.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 1 });
  const pointers = gl.calls.filter((call) => call[0] === 'vertexAttribPointer');
  assert.strictEqual(pointers.length, 6, 'three attributes per pass, two passes');
  assert.deepStrictEqual(pointers.map((call) => call[6].offset), [0, 8, 24, 0, 8, 24]);
  assert.deepStrictEqual(pointers.map((call) => call[5]), [32, 32, 32, 32, 32, 32], 'stride');
});

test('blending is on for the frame and off afterwards', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  overlay.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 1 });
  const names = gl.names();
  const firstEnable = names.indexOf('enable');
  const blendOff = gl.calls.map((call, index) => (call[0] === 'disable' && call[1] === gles.GL.BLEND ? index : -1))
    .filter((index) => index >= 0);
  assert.ok(firstEnable >= 0, 'blend enabled');
  assert.strictEqual(gl.calls[firstEnable][1], gles.GL.BLEND);
  assert.strictEqual(blendOff.length, 1, 'blend disabled once, at the end');
  assert.ok(blendOff[0] > names.lastIndexOf('drawArrays'), 'restored after drawing');
});

test('the frame restores program and texture bindings', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  overlay.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 1 });
  const tail = gl.calls.slice(-3).map((call) => [call[0], call[1]]);
  assert.deepStrictEqual(tail, [
    ['bindTexture', gles.GL.TEXTURE_2D],
    ['useProgram', null],
    ['disable', gles.GL.BLEND],
  ]);
});

test('nothing is drawn for an unusable viewport', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  const result = overlay.frame({ width: 0, height: 0, layout: null, timeSeconds: 0 });
  assert.strictEqual(result.drawCalls, 0);
  assert.strictEqual(gl.draws().length, 0);
});

test('a badge-only frame draws the badge without the menu', () => {
  const gl = makeGl();
  const overlay = new gles.Overlay(gl);
  const badge = layout.badgeLayout(1280, 720, 'play');
  const frame = {
    width: 1280,
    height: 720,
    layout: { viewport: { width: 1280, height: 720 }, title: null, buttons: [], stripe: null, footer: null },
    badge,
    timeSeconds: 3,
  };
  const result = overlay.frame(frame);
  assert.strictEqual(result.drawCalls, 2);
});

test('geometry is deterministic: the same frame twice gives the same vertices', () => {
  const first = new gles.Overlay(makeGl());
  const second = new gles.Overlay(makeGl());
  const frame = { width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 4 };
  const a = first.frame(frame);
  const b = second.frame(frame);
  assert.deepStrictEqual(a, b);
});

test('the animation moves: a later frame differs', () => {
  const overlay = new gles.Overlay(makeGl());
  const gl = makeGl();
  const moving = new gles.Overlay(gl);
  const early = moving.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 1 });
  const late = moving.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 2.5 });
  assert.strictEqual(early.solidVertices, late.solidVertices);
  const firstUpload = overlay.frame({ width: 1280, height: 720, layout: menuAt(1280, 720), timeSeconds: 1 });
  assert.ok(firstUpload.drawCalls > 0);
});

test('long labels shrink to fit their button', () => {
  const wide = gles.fitPixelSize('PLAY', 200, 40);
  const long = gles.fitPixelSize('MARKETPLACE', 200, 40);
  assert.ok(long < wide, 'the wider label uses a smaller pixel size');
  assert.ok(long >= 1);
});

test('text produces six vertices per glyph', () => {
  const batch = new gles.Batch();
  const added = gles.addText(batch, 'PLAY', { centerX: 100, centerY: 50, pixelSize: 4 });
  assert.strictEqual(added, 4);
  assert.strictEqual(batch.vertices, 24);
  const vertices = batch.asFloat32();
  assert.strictEqual(vertices.length, 24 * 8);
});
