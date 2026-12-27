'use strict';

// Byte signatures from the offset pack look like
//   "FD ?? ?? A9 F3 03 00 AA"
// where `??` matches any byte. Every hook target is checked against its
// signature before it is attached: a build whose bytes do not match is a
// different Minecraft version, and hooking it would crash the game.

/** Parses "FD ?? ?? A9" into [0xfd, null, null, 0xa9]; returns null on bad input. */
function parseSignature(text) {
  if (typeof text !== 'string' || text.trim() === '') {
    return null;
  }
  const tokens = text.trim().split(/\s+/);
  const pattern = [];
  for (const token of tokens) {
    if (token === '??' || token === '?') {
      pattern.push(null);
      continue;
    }
    if (!/^[0-9A-Fa-f]{2}$/.test(token)) {
      return null;
    }
    pattern.push(parseInt(token, 16));
  }
  return pattern.length === 0 ? null : pattern;
}

/** Number of leading bytes that actually constrain the match. */
function fixedBytes(pattern) {
  let count = 0;
  for (const byte of pattern) {
    if (byte !== null) {
      count += 1;
    }
  }
  return count;
}

/**
 * Compares `bytes` (a Uint8Array/array of numbers) against a parsed pattern.
 *
 * A pattern with only a handful of fixed bytes proves very little, so
 * `minFixed` rejects it: a signature that matches by luck is worse than no
 * signature, because it turns "wrong version" into "hook the wrong function".
 */
function matchesSignature(bytes, pattern, minFixed) {
  if (!pattern || !bytes) {
    return false;
  }
  const minimum = typeof minFixed === 'number' ? minFixed : 8;
  if (fixedBytes(pattern) < minimum) {
    return false;
  }
  if (bytes.length < pattern.length) {
    return false;
  }
  for (let i = 0; i < pattern.length; i += 1) {
    if (pattern[i] !== null && bytes[i] !== pattern[i]) {
      return false;
    }
  }
  return true;
}

module.exports = { parseSignature, matchesSignature, fixedBytes };
