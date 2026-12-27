'use strict';

// An 8x8 bitmap font, cropped from "font8x8_basic" by Daniel Hepper
// (public domain, after the IBM VGA public-domain fonts). 128 glyphs, one byte
// per row, least significant bit = leftmost pixel. It is embedded so the
// overlay can draw text without asking Minecraft for a font: nothing here
// touches the game's own text pipeline.

const GLYPHS = 128;
const GLYPH_WIDTH = 8;
const GLYPH_HEIGHT = 8;
const ATLAS_WIDTH = GLYPHS * GLYPH_WIDTH;
const ATLAS_HEIGHT = GLYPH_HEIGHT;

// 128 glyphs * 8 rows, base64 so the source stays readable.
const GLYPH_DATA = 'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAGDw8GBgAGAA2NgAAAAAAADY2fzZ/NjYADD4DHjAfDAAAYzMYDGZjABw2HG47M24ABgYDAAAAAAAYDAYGBgwYAAYMGBgYDAYAAGY8/zxmAAAADAw/DAwAAAAAAAAADAwGAAAAPwAAAAAAAAAAAAwMAGAwGAwGAwEAPmNze29nPgAMDgwMDAw/AB4zMBwGMz8AHjMwHDAzHgA4PDYzfzB4AD8DHzAwMx4AHAYDHzMzHgA/MzAYDAwMAB4zMx4zMx4AHjMzPjAYDgAADAwAAAwMAAAMDAAADAwGGAwGAwYMGAAAAD8AAD8AAAYMGDAYDAYAHjMwGAwADAA+Y3t7ewMeAAweMzM/MzMAP2ZmPmZmPwA8ZgMDA2Y8AB82ZmZmNh8Af0YWHhZGfwB/RhYeFgYPADxmAwNzZnwAMzMzPzMzMwAeDAwMDAweAHgwMDAzMx4AZ2Y2HjZmZwAPBgYGRmZ/AGN3f39rY2MAY2dve3NjYwAcNmNjYzYcAD9mZj4GBg8AHjMzMzseOAA/ZmY+NmZnAB4zBw44Mx4APy0MDAwMHgAzMzMzMzM/ADMzMzMzHgwAY2Nja393YwBjYzYcHDZjADMzMx4MDB4Af2MxGExmfwAeBgYGBgYeAAMGDBgwYEAAHhgYGBgYHgAIHDZjAAAAAAAAAAAAAAD/DAwYAAAAAAAAAB4wPjNuAAcGBj5mZjsAAAAeMwMzHgA4MDA+MzNuAAAAHjM/Ax4AHDYGDwYGDwAAAG4zMz4wHwcGNm5mZmcADAAODAwMHgAwADAwMDMzHgcGZjYeNmcADgwMDAwMHgAAADN/f2tjAAAAHzMzMzMAAAAeMzMzHgAAADtmZj4GDwAAbjMzPjB4AAA7bmYGDwAAAD4DHjAfAAgMPgwMLBgAAAAzMzMzbgAAADMzMx4MAAAAY2t/fzYAAABjNhw2YwAAADMzMz4wHwAAPxkMJj8AOAwMBwwMOAAYGBgAGBgYAAcMDDgMDAcAbjsAAAAAAAAAAAAAAAAAAA==';

const BASE64_ALPHABET = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';

/** Decodes base64 without Buffer/atob, neither of which Frida's runtime has. */
function decodeBase64(encoded) {
  let bits = 0;
  let value = 0;
  const out = [];
  for (let index = 0; index < encoded.length; index += 1) {
    const char = encoded[index];
    if (char === '=') {
      break;
    }
    const digit = BASE64_ALPHABET.indexOf(char);
    if (digit < 0) {
      throw new Error('bad base64 character: ' + char);
    }
    value = (value << 6) | digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push((value >> bits) & 0xff);
    }
  }
  return new Uint8Array(out);
}

let glyphs = null;

/** The 128 * 8 raw rows. */
function bitmap() {
  if (glyphs === null) {
    glyphs = decodeBase64(GLYPH_DATA);
    if (glyphs.length !== GLYPHS * GLYPH_HEIGHT) {
      throw new Error('font table is ' + glyphs.length + ' bytes, expected ' + (GLYPHS * GLYPH_HEIGHT));
    }
  }
  return glyphs;
}

/** Maps any code point to a printable glyph (unknown -> '?'). */
function glyphIndex(codePoint) {
  if (!Number.isFinite(codePoint) || codePoint < 32 || codePoint >= GLYPHS) {
    return 63;
  }
  return Math.floor(codePoint);
}

/** One row of one glyph as a byte, bit 0 = leftmost pixel. */
function glyphRow(codePoint, row) {
  if (row < 0 || row >= GLYPH_HEIGHT) {
    return 0;
  }
  return bitmap()[glyphIndex(codePoint) * GLYPH_HEIGHT + row];
}

/**
 * Expands the font into a one-byte-per-pixel alpha atlas, 128 glyphs wide and
 * 8 tall: what `glTexImage2D` gets for `GL_ALPHA`.
 */
function atlasData() {
  const data = new Uint8Array(ATLAS_WIDTH * ATLAS_HEIGHT);
  const rows = bitmap();
  for (let index = 0; index < GLYPHS; index += 1) {
    const glyphX = index * GLYPH_WIDTH;
    for (let row = 0; row < GLYPH_HEIGHT; row += 1) {
      const bits = rows[index * GLYPH_HEIGHT + row];
      const targetRow = row * ATLAS_WIDTH;
      for (let column = 0; column < GLYPH_WIDTH; column += 1) {
        const lit = (bits >> column) & 1;
        data[targetRow + glyphX + column] = lit === 1 ? 255 : 0;
      }
    }
  }
  return data;
}

/** Texture coordinates of one glyph, in 0..1. */
function glyphUV(codePoint) {
  const index = glyphIndex(codePoint);
  const u0 = (index * GLYPH_WIDTH) / ATLAS_WIDTH;
  const u1 = ((index + 1) * GLYPH_WIDTH) / ATLAS_WIDTH;
  return { u0, v0: 0, u1, v1: 1 };
}

/** Width in pixels of `value` drawn at `pixelSize` pixels per glyph cell. */
function textWidth(value, pixelSize) {
  const size = Number.isFinite(pixelSize) ? pixelSize : 1;
  let length = 0;
  for (const _ of String(value)) {
    length += 1;
  }
  return length * GLYPH_WIDTH * size;
}

module.exports = {
  GLYPHS, GLYPH_WIDTH, GLYPH_HEIGHT, ATLAS_WIDTH, ATLAS_HEIGHT,
  decodeBase64, bitmap, glyphIndex, glyphRow, atlasData, glyphUV, textWidth,
};
