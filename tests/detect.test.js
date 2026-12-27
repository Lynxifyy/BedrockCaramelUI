'use strict';

const test = require('node:test');
const assert = require('node:assert');

const detect = require('../src/detect');
const CONFIG = require('../payload/config.json');

function makeClock() {
  let now = 1000;
  const clock = () => now;
  clock.advance = (ms) => {
    now += ms;
  };
  return clock;
}

test('a route containing a menu word puts the menu on screen', () => {
  const clock = makeClock();
  const detector = detect.makeDetector(CONFIG, clock);
  assert.strictEqual(detector.isMenu(), false);
  detector.noteRoute(['oreui:play']);
  assert.strictEqual(detector.isMenu(), true);
  assert.strictEqual(detector.state().route, 'oreui:play');
});

test('routing is case-insensitive and keeps the raw string', () => {
  const clock = makeClock();
  const detector = detect.makeDetector(CONFIG, clock);
  detector.noteRoute(['Main_Menu']);
  assert.strictEqual(detector.state().route, 'Main_Menu');
  assert.strictEqual(detector.isMenu(), true);
});

test('a route that says nothing about the menu does not trigger it', () => {
  const clock = makeClock();
  const detector = detect.makeDetector(CONFIG, clock);
  assert.strictEqual(detector.noteRoute(['hud', 'inventory']), null);
  assert.strictEqual(detector.isMenu(), false);
});

test('the menu goes away once the route is stale, even if the UI keeps drawing', () => {
  const clock = makeClock();
  const detector = detect.makeDetector({ detect: Object.assign({}, CONFIG.detect, { fallbackToUiFrame: false }) }, clock);
  detector.noteRoute(['play']);
  detector.noteUiFrame();
  assert.strictEqual(detector.isMenu(), true);
  clock.advance(2000);
  detector.noteUiFrame();
  assert.strictEqual(detector.isMenu(), false, 'stale route, and no UI fallback');
});

test('the frame fallback keeps the menu up when it is enabled', () => {
  const clock = makeClock();
  const detector = detect.makeDetector({ detect: Object.assign({}, CONFIG.detect, { fallbackToUiFrame: true }) }, clock);
  detector.noteUiFrame();
  assert.strictEqual(detector.isMenu(), true);
  clock.advance(5000);
  assert.strictEqual(detector.isMenu(), false, 'no frame for 5 s');
});

test('the override wins over detection', () => {
  const clock = makeClock();
  const detector = detect.makeDetector(CONFIG, clock);
  assert.strictEqual(detector.setOverride('on'), 'on');
  assert.strictEqual(detector.isMenu(), true);
  assert.strictEqual(detector.setOverride('off'), 'off');
  assert.strictEqual(detector.isMenu(), false);
  assert.strictEqual(detector.setOverride('auto'), 'auto');
  assert.strictEqual(detector.isMenu(), false);
  assert.strictEqual(detector.setOverride('nonsense'), 'auto', 'bad modes are ignored');
});

test('learned routes are deduplicated and readable', () => {
  const clock = makeClock();
  const detector = detect.makeDetector(CONFIG, clock);
  detector.noteRoute(['play', 'play', 'a', 42, 'x'.repeat(200)]);
  const routes = detector.routes();
  assert.deepStrictEqual(routes, ['play'], 'short, long and non-string values are dropped');
});

test('the state snapshot explains why the overlay is up', () => {
  const clock = makeClock();
  const detector = detect.makeDetector(CONFIG, clock);
  detector.noteRoute(['play']);
  clock.advance(250);
  detector.noteUiFrame();
  const state = detector.state();
  assert.strictEqual(state.menu, true);
  assert.strictEqual(state.route, 'play');
  assert.strictEqual(state.routeAgeMs, 250);
  assert.strictEqual(state.frameAgeMs, 0);
});

test('route matching is exported for reuse', () => {
  assert.strictEqual(detect.matchesRoute(['abc', 'xyz'], ['xy']), 'xyz');
  assert.strictEqual(detect.matchesRoute([], ['xy']), null);
});
