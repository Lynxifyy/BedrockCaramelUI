'use strict';

const test = require('node:test');
const assert = require('node:assert');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const ROOT = path.resolve(__dirname, '..');
const DIST = path.join(ROOT, 'dist', 'caramelui.js');

test('the committed bundle matches the sources', () => {
  const output = execFileSync(process.execPath, [path.join(ROOT, 'tools', 'build.js'), '--check'], {
    cwd: ROOT,
    encoding: 'utf8',
  });
  assert.match(output, /is current/);
});

test('the bundle is a single self-contained script', () => {
  const source = fs.readFileSync(DIST, 'utf8');
  assert.match(source, /^\/\/ CaramelUI 26\.33, 26\.60\.4/);
  assert.ok(source.includes("raw.indexOf('./') === 0"), 'the require shim resolves relative ids');
  const sources = fs.readdirSync(path.join(ROOT, 'src'))
    .filter((name) => name.endsWith('.js'))
    .map((name) => name.slice(0, -3));
  for (const name of sources) {
    assert.ok(source.includes('modules[' + JSON.stringify(name) + '] = function'), 'module ' + name + ' is bundled');
  }
  for (const generated of ['config', 'offsets']) {
    assert.ok(source.includes('modules.' + generated + ' = function'), generated + ' is generated into the bundle');
  }
  for (const symbol of ['MinecraftUIRenderContext', 'OreUI::View', 'DefaultUIRendererCompositorStage',
    'eglSwapBuffers', 'menuLayout', 'atlasData']) {
    assert.ok(source.includes(symbol), 'bundle mentions ' + symbol);
  }
  assert.ok(source.trimEnd().endsWith('})();'), 'the bundle is one closed function');
  assert.ok(!source.includes('module.exports = require'), 'no external module system');
});

test('the bundle carries the config it was built with', () => {
  const source = fs.readFileSync(DIST, 'utf8');
  const config = JSON.parse(fs.readFileSync(path.join(ROOT, 'payload', 'config.json'), 'utf8'));
  for (const label of config.menu.buttons.labels) {
    assert.ok(source.includes(label), 'label ' + label);
  }
  assert.ok(source.includes(config.menu.title.text));
});

test('the bundle parses as JavaScript', () => {
  const source = fs.readFileSync(DIST, 'utf8');
  assert.doesNotThrow(() => new Function(source));
});
