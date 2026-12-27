'use strict';

const test = require('node:test');
const assert = require('node:assert');

const layout = require('../src/layout');
const CONFIG = require('../payload/config.json');

function inside(rect, width, height) {
  return rect.x >= 0 && rect.y >= 0 && rect.x + rect.w <= width + 0.001 && rect.y + rect.h <= height + 0.001;
}

test('the layout mirrors the shipped 26.60 menu on a 1280x720 screen', () => {
  const menu = layout.menuLayout(1280, 720, CONFIG.menu);
  // 297 px wide, 62 px tall, first row at y=478, 12 px apart.
  assert.ok(Math.abs(menu.buttons[0].w - 297) < 1, 'button width ' + menu.buttons[0].w);
  assert.ok(Math.abs(menu.buttons[0].h - 62) < 1, 'button height ' + menu.buttons[0].h);
  const gap = menu.buttons[1].y - (menu.buttons[0].y + menu.buttons[0].h);
  assert.ok(Math.abs(gap - 12.2) < 1, 'gap ' + gap);
  assert.ok(Math.abs((menu.buttons[0].x + menu.buttons[0].w / 2) - 640) < 1, 'centred');
});

test('the stack never runs off the bottom of the screen', () => {
  const menu = layout.menuLayout(1280, 720, CONFIG.menu);
  const last = menu.buttons[menu.buttons.length - 1];
  assert.ok(last.y + last.h <= 720, 'last row ends at ' + (last.y + last.h));
  assert.ok(menu.buttons[0].y > 720 * 0.5, 'still in the lower half');
});

test('the buttons keep the same fractions on a tall phone screen', () => {
  const width = 2340;
  const height = 1080;
  const menu = layout.menuLayout(width, height, CONFIG.menu);
  assert.strictEqual(menu.buttons.length, 4);
  for (const button of menu.buttons) {
    assert.ok(inside(button, width, height));
    assert.ok(Math.abs(button.x + button.w / 2 - width / 2) < 1, 'centred');
    assert.ok(Math.abs(button.w - width * 0.232) < 1);
  }
});

test('buttons stack downwards without overlapping', () => {
  const menu = layout.menuLayout(1280, 720, CONFIG.menu);
  for (let index = 1; index < menu.buttons.length; index += 1) {
    const previous = menu.buttons[index - 1];
    assert.ok(menu.buttons[index].y >= previous.y + previous.h, 'no overlap at ' + index);
  }
});

test('every label from the config is carried through', () => {
  const menu = layout.menuLayout(1280, 720, CONFIG.menu);
  assert.deepStrictEqual(menu.buttons.map((button) => button.label),
    ['PLAY', 'SETTINGS', 'REALMS', 'MARKETPLACE']);
});

test('text sizes scale with the viewport', () => {
  const small = layout.menuLayout(1280, 720, CONFIG.menu);
  const large = layout.menuLayout(2560, 1440, CONFIG.menu);
  assert.ok(Math.abs(large.title.pixelSize - small.title.pixelSize * 2) < 0.001);
});

test('a viewport too small to draw on yields nothing', () => {
  assert.strictEqual(layout.menuLayout(0, 0, CONFIG.menu), null);
  assert.strictEqual(layout.menuLayout(10, 10, CONFIG.menu), null);
  assert.strictEqual(layout.menuLayout(Number.NaN, 720, CONFIG.menu), null);
});

test('bad config values fall back to the defaults', () => {
  const menu = layout.menuLayout(1280, 720, {
    title: { text: '', centerX: 'nope', width: null },
    buttons: { labels: [], gap: Number.NaN },
    footer: { text: 42 },
  });
  assert.strictEqual(menu.title.text, layout.DEFAULT_MENU.title.text);
  assert.ok(Math.abs((menu.title.x + menu.title.w / 2) - 1280 * layout.DEFAULT_MENU.title.centerX) < 1);
  assert.deepStrictEqual(menu.buttons.map((button) => button.label), layout.DEFAULT_MENU.buttons.labels);
  assert.strictEqual(menu.footer.text, layout.DEFAULT_MENU.footer.text);
  assert.ok(Number.isFinite(menu.buttons[1].y));
});

test('the badge sits in the corner and never leaves the screen', () => {
  const badge = layout.badgeLayout(1280, 720, 'play');
  assert.ok(badge.rect.x < 1280 * 0.05);
  assert.ok(inside(badge.rect, 1280, 720));
  assert.match(badge.subtitle, /play/);
  assert.match(layout.badgeLayout(1280, 720, null).subtitle, /\?/);
  assert.strictEqual(layout.badgeLayout(0, 0, null), null);
});
