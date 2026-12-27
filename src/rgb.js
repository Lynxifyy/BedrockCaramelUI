'use strict';

// Colour maths for the RGB theme. Everything is kept in 0..1 floats so the
// renderer can hand the values straight to GL as vertex colours.

/** Clamps a number into 0..1. */
function clamp01(value) {
  if (!Number.isFinite(value)) {
    return 0;
  }
  if (value < 0) {
    return 0;
  }
  if (value > 1) {
    return 1;
  }
  return value;
}

/** HSV (h in turns, s and v in 0..1) to RGB in 0..1. */
function hsvToRgb(hue, saturation, value) {
  const h = ((Number.isFinite(hue) ? hue : 0) % 1 + 1) % 1;
  const s = clamp01(saturation);
  const v = clamp01(value);
  const sector = h * 6;
  const index = Math.floor(sector);
  const fraction = sector - index;
  const p = v * (1 - s);
  const q = v * (1 - s * fraction);
  const t = v * (1 - s * (1 - fraction));
  switch (index % 6) {
    case 0:
      return [v, t, p];
    case 1:
      return [q, v, p];
    case 2:
      return [p, v, t];
    case 3:
      return [p, q, v];
    case 4:
      return [t, p, v];
    default:
      return [v, p, q];
  }
}

/** Hue for a position in a rainbow ramp, offset by the clock. */
function rampHue(index, count, timeSeconds, cyclesPerSecond, offset) {
  const steps = Math.max(1, count);
  const speed = typeof cyclesPerSecond === 'number' ? cyclesPerSecond : 0.12;
  const base = typeof offset === 'number' ? offset : 0;
  return base + index / steps + timeSeconds * speed;
}

/** Rainbow colour for `index` of `count`, animated at `speed` cycles per second. */
function rainbow(index, count, timeSeconds, options) {
  const settings = options || {};
  const hue = rampHue(index, count, timeSeconds, settings.speed, settings.offset);
  return hsvToRgb(hue, settings.saturation === undefined ? 0.82 : settings.saturation,
    settings.value === undefined ? 1 : settings.value);
}

/** Adds an alpha channel to an RGB triple. */
function rgba(color, alpha) {
  return [clamp01(color[0]), clamp01(color[1]), clamp01(color[2]), clamp01(alpha)];
}

/** Linear blend of two RGB triples. */
function mix(left, right, amount) {
  const t = clamp01(amount);
  return [
    left[0] + (right[0] - left[0]) * t,
    left[1] + (right[1] - left[1]) * t,
    left[2] + (right[2] - left[2]) * t,
  ];
}

/** Scales a colour towards black (factor < 1) or white (factor > 1). */
function shade(color, factor) {
  if (factor <= 1) {
    return [color[0] * factor, color[1] * factor, color[2] * factor];
  }
  const boost = factor - 1;
  return [
    color[0] + (1 - color[0]) * boost,
    color[1] + (1 - color[1]) * boost,
    color[2] + (1 - color[2]) * boost,
  ];
}

/**
 * Vertical gradient stops for one panel: a bright edge, a dark body and an
 * animated sheen that travels with the clock.
 */
function panelGradient(hue, timeSeconds, options) {
  const settings = options || {};
  const top = hsvToRgb(hue, 0.85, 0.98);
  const middle = hsvToRgb(hue + 0.02, 0.82, 0.66);
  const bottom = hsvToRgb(hue + 0.04, 0.78, 0.42);
  const sheen = ((timeSeconds * (settings.sheenSpeed || 0.25)) % 1);
  const glint = hsvToRgb(hue + sheen * 0.5, 0.35, 1);
  return [mix(top, glint, 0.35), middle, mix(bottom, glint, 0.15)];
}

module.exports = { clamp01, hsvToRgb, rampHue, rainbow, rgba, mix, shade, panelGradient };
