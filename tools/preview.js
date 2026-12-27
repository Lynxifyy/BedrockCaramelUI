#!/usr/bin/env node
'use strict';

// Renders the exact geometry the payload draws into a PNG, on the CPU.
//
// The payload's `buildFrame` is pure, so this tool feeds it a layout and
// rasterises the two vertex batches with the same blending the GLSL does
// (`src_alpha, one_minus_src_alpha`, glyph alpha multiplied by the atlas mask).
// It is how the skin can be reviewed without a device, and it keeps the geometry
// honest: if a panel is misplaced, it is misplaced here too.
//
//   node tools/preview.js                                  # docs/preview-1280x720.png
//   node tools/preview.js --width 2340 --height 1080 --time 3 --out /tmp/tall.png
//   node tools/preview.js --route in_game --out /tmp/badge.png

const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const gles = require('../src/gles');
const layoutOf = require('../src/layout');
const font = require('../src/font');
const CONFIG = require('../payload/config.json');

const ROOT = path.resolve(__dirname, '..');

function parseArgs(argv) {
  const options = { width: 1280, height: 720, time: 2.5, out: path.join(ROOT, 'docs', 'preview-1280x720.png'), route: 'oreui:play', background: 'game' };
  for (let index = 2; index < argv.length; index += 1) {
    const key = argv[index];
    const value = argv[index + 1];
    if (key === '--width') options.width = Number(value), (index += 1);
    else if (key === '--height') options.height = Number(value), (index += 1);
    else if (key === '--time') options.time = Number(value), (index += 1);
    else if (key === '--out') options.out = value, (index += 1);
    else if (key === '--route') options.route = value, (index += 1);
    else if (key === '--background') options.background = value, (index += 1);
  }
  return options;
}

/** A dim stand-in for the game behind the menu, so the alpha reads correctly. */
function paintBackground(buffer, width, height) {
  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const vignette = 1 - 0.5 * (Math.hypot(x / width - 0.5, y / height - 0.5) / 0.7);
      const grain = ((x * 7919 + y * 104729) % 7) / 7 * 6;
      const offset = (y * width + x) * 3;
      buffer[offset] = Math.max(0, Math.min(255, (74 + grain) * vignette));
      buffer[offset + 1] = Math.max(0, Math.min(255, (52 + grain) * vignette));
      buffer[offset + 2] = Math.max(0, Math.min(255, (40 + grain) * vignette));
    }
  }
}

function blendPixel(buffer, width, x, y, red, green, blue, alpha) {
  if (alpha <= 0) {
    return;
  }
  const offset = (y * width + x) * 3;
  const a = Math.min(1, alpha);
  buffer[offset] = Math.round(buffer[offset] * (1 - a) + red * a);
  buffer[offset + 1] = Math.round(buffer[offset + 1] * (1 - a) + green * a);
  buffer[offset + 2] = Math.round(buffer[offset + 2] * (1 - a) + blue * a);
}

const ATLAS = font.atlasData();

/** Samples the glyph atlas with nearest filtering, like the payload's GL_NEAREST. */
function atlasAlpha(u, v) {
  const x = Math.min(font.ATLAS_WIDTH - 1, Math.max(0, Math.floor(u * font.ATLAS_WIDTH)));
  const y = Math.min(font.ATLAS_HEIGHT - 1, Math.max(0, Math.floor(v * font.ATLAS_HEIGHT)));
  return ATLAS[y * font.ATLAS_WIDTH + x] / 255;
}

function rasterise(buffer, width, height, batch, textured) {
  const data = batch.data;
  const stride = 8;
  for (let index = 0; index + 3 * stride <= data.length; index += 3 * stride) {
    const vertices = [0, 1, 2].map((corner) => {
      const base = index + corner * stride;
      return {
        x: data[base],
        y: data[base + 1],
        r: data[base + 2],
        g: data[base + 3],
        b: data[base + 4],
        a: data[base + 5],
        u: data[base + 6],
        v: data[base + 7],
      };
    });
    const [a, b, c] = vertices;
    const area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (Math.abs(area) < 1e-9) {
      continue;
    }
    const minX = Math.max(0, Math.floor(Math.min(a.x, b.x, c.x)));
    const maxX = Math.min(width - 1, Math.ceil(Math.max(a.x, b.x, c.x)));
    const minY = Math.max(0, Math.floor(Math.min(a.y, b.y, c.y)));
    const maxY = Math.min(height - 1, Math.ceil(Math.max(a.y, b.y, c.y)));
    for (let y = minY; y <= maxY; y += 1) {
      for (let x = minX; x <= maxX; x += 1) {
        const px = x + 0.5;
        const py = y + 0.5;
        const w0 = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) / area;
        const w1 = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) / area;
        const w2 = 1 - w0 - w1;
        if (w0 < 0 || w1 < 0 || w2 < 0) {
          continue;
        }
        let alpha = w0 * a.a + w1 * b.a + w2 * c.a;
        if (textured) {
          const u = w0 * a.u + w1 * b.u + w2 * c.u;
          const v = w0 * a.v + w1 * b.v + w2 * c.v;
          alpha *= atlasAlpha(u, v);
        }
        blendPixel(buffer, width, x, y,
          255 * (w0 * a.r + w1 * b.r + w2 * c.r),
          255 * (w0 * a.g + w1 * b.g + w2 * c.g),
          255 * (w0 * a.b + w1 * b.b + w2 * c.b),
          alpha);
      }
    }
  }
}

const CRC_TABLE = (() => {
  const table = new Int32Array(256);
  for (let n = 0; n < 256; n += 1) {
    let c = n;
    for (let k = 0; k < 8; k += 1) {
      c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[n] = c;
  }
  return table;
})();

function crc32(buffer) {
  let crc = 0xffffffff;
  for (const byte of buffer) {
    crc = CRC_TABLE[(crc ^ byte) & 0xff] ^ (crc >>> 8);
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function chunk(type, data) {
  const length = Buffer.alloc(4);
  length.writeUInt32BE(data.length, 0);
  const body = Buffer.concat([Buffer.from(type, 'ascii'), data]);
  const crc = Buffer.alloc(4);
  crc.writeUInt32BE(crc32(body), 0);
  return Buffer.concat([length, body, crc]);
}

function encodePng(buffer, width, height) {
  const header = Buffer.alloc(13);
  header.writeUInt32BE(width, 0);
  header.writeUInt32BE(height, 4);
  header[8] = 8;   // bit depth
  header[9] = 2;   // colour type: truecolour
  const raw = Buffer.alloc((width * 3 + 1) * height);
  for (let y = 0; y < height; y += 1) {
    raw[y * (width * 3 + 1)] = 0;
    buffer.copy ? buffer.copy(raw, y * (width * 3 + 1) + 1, y * width * 3, (y + 1) * width * 3)
      : Buffer.from(buffer.slice(y * width * 3, (y + 1) * width * 3)).copy(raw, y * (width * 3 + 1) + 1);
  }
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk('IHDR', header),
    chunk('IDAT', zlib.deflateSync(raw, { level: 9 })),
    chunk('IEND', Buffer.alloc(0)),
  ]);
}

function main() {
  const options = parseArgs(process.argv);
  const pixelBuffer = Buffer.alloc(options.width * options.height * 3);
  if (options.background === 'game') {
    paintBackground(pixelBuffer, options.width, options.height);
  }

  const menu = options.route === 'in_game' ? null : layoutOf.menuLayout(options.width, options.height, CONFIG.menu);
  const badge = menu === null
    ? layoutOf.badgeLayout(options.width, options.height, options.route === 'in_game' ? null : options.route)
    : null;
  const frame = {
    width: options.width,
    height: options.height,
    layout: menu || { viewport: { width: options.width, height: options.height }, title: null, buttons: [], stripe: null, footer: null },
    badge,
    timeSeconds: options.time,
    theme: CONFIG.theme,
  };

  const batches = gles.buildFrame(frame);
  rasterise(pixelBuffer, options.width, options.height, batches.solid, false);
  rasterise(pixelBuffer, options.width, options.height, batches.glyphs, true);

  fs.mkdirSync(path.dirname(options.out), { recursive: true });
  fs.writeFileSync(options.out, encodePng(pixelBuffer, options.width, options.height));
  console.log('wrote ' + options.out + ' (' + options.width + 'x' + options.height +
    ', ' + batches.solid.vertices + ' solid vertices, ' + batches.glyphs.vertices + ' glyph vertices)');
}

main();
