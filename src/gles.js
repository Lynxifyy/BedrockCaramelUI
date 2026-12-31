'use strict';

// A small GLES2 renderer for the overlay.
//
// Everything the renderer needs from the platform is injected (`gl.fn` for the
// GL entry points, `gl.scratch` to hand a typed array to GL), so the whole
// drawing pipeline can be exercised in Node against a recorder instead of a GPU.
//
// Two draw calls per frame: one for every solid triangle, one for every glyph.

const rgb = require('./rgb');
const font = require('./font');

const GL = {
  TRIANGLES: 0x0004,
  FLOAT: 0x1406,
  UNSIGNED_BYTE: 0x1401,
  BLEND: 0x0be2,
  DEPTH_TEST: 0x0b71,
  CULL_FACE: 0x0b44,
  SCISSOR_TEST: 0x0c11,
  SRC_ALPHA: 0x0302,
  ONE_MINUS_SRC_ALPHA: 0x0303,
  TEXTURE_2D: 0x0de1,
  TEXTURE0: 0x84c0,
  ALPHA: 0x1906,
  TEXTURE_MIN_FILTER: 0x2801,
  TEXTURE_MAG_FILTER: 0x2800,
  TEXTURE_WRAP_S: 0x2802,
  TEXTURE_WRAP_T: 0x2803,
  NEAREST: 0x2600,
  CLAMP_TO_EDGE: 0x812f,
  VERTEX_SHADER: 0x8b31,
  FRAGMENT_SHADER: 0x8b30,
  COMPILE_STATUS: 0x8b81,
  LINK_STATUS: 0x8b82,
  SAMPLER_2D: 0x8b5e,
  // state the overlay changes and puts back afterwards
  VIEWPORT: 0x0ba2,
  CURRENT_PROGRAM: 0x8b8d,
  ACTIVE_TEXTURE: 0x84e0,
  TEXTURE_BINDING_2D: 0x8069,
  ARRAY_BUFFER: 0x8892,
  ARRAY_BUFFER_BINDING: 0x8894,
  VERTEX_ARRAY_BINDING: 0x85b5,
};

const VERTEX_SHADER = [
  'attribute vec2 aPos;',
  'attribute vec4 aColor;',
  'attribute vec2 aUV;',
  'uniform vec2 uViewport;',
  'varying vec4 vColor;',
  'varying vec2 vUV;',
  'void main() {',
  '  vec2 ndc = vec2(aPos.x / uViewport.x * 2.0 - 1.0, 1.0 - aPos.y / uViewport.y * 2.0);',
  '  gl_Position = vec4(ndc, 0.0, 1.0);',
  '  vColor = aColor;',
  '  vUV = aUV;',
  '}',
].join('\n');

const FRAGMENT_SHADER = [
  'precision mediump float;',
  'varying vec4 vColor;',
  'varying vec2 vUV;',
  'uniform sampler2D uFont;',
  'uniform float uTextured;',
  'void main() {',
  '  float mask = mix(1.0, texture2D(uFont, vUV).a, uTextured);',
  '  gl_FragColor = vec4(vColor.rgb, vColor.a * mask);',
  '}',
].join('\n');

const FLOATS_PER_VERTEX = 8;

/** Accumulates triangles as flat float arrays ready for one glDrawArrays. */
class Batch {
  constructor() {
    this.data = [];
    this.vertices = 0;
  }

  push(x, y, color, u, v) {
    this.data.push(x, y, color[0], color[1], color[2], color[3], u, v);
    this.vertices += 1;
  }

  /** Adds a quad from four corners, each with its own colour. */
  quad(corners, uv) {
    const [a, b, c, d] = corners;
    const [ua, va, ub, vb, uc, vc, ud, vd] = uv;
    this.push(a[0], a[1], a[2], ua, va);
    this.push(b[0], b[1], b[2], ub, vb);
    this.push(c[0], c[1], c[2], uc, vc);
    this.push(a[0], a[1], a[2], ua, va);
    this.push(c[0], c[1], c[2], uc, vc);
    this.push(d[0], d[1], d[2], ud, vd);
  }

  /** Adds a rectangle filled with a vertical gradient (top, bottom colours). */
  rect(rect, top, bottom) {
    const left = rect.x;
    const right = rect.x + rect.w;
    const upper = rect.y;
    const lower = rect.y + rect.h;
    this.quad(
      [[left, upper, top], [right, upper, top], [right, lower, bottom], [left, lower, bottom]],
      [0, 0, 0, 0, 0, 0, 0, 0]
    );
  }

  isEmpty() {
    return this.vertices === 0;
  }

  asFloat32() {
    return new Float32Array(this.data);
  }
}

/** Shrinks a pixel size so `value` fits in `maxWidth`. */
function fitPixelSize(value, maxWidth, preferred) {
  const length = Math.max(1, String(value).length);
  const widest = font.GLYPH_WIDTH * length;
  const limit = maxWidth > 0 ? maxWidth / widest : preferred;
  const size = Math.min(preferred, limit * 0.85);
  return Math.max(1, size);
}

/** Adds the glyphs of `value` to `batch`, centred on `centerX` or left at `left`. */
function addText(batch, value, options) {
  const settings = options || {};
  const pixelSize = settings.pixelSize || 1;
  const color = settings.color || [1, 1, 1, 1];
  const text = String(value);
  const cell = font.GLYPH_WIDTH * pixelSize;
  const glyphHeight = font.GLYPH_HEIGHT * pixelSize;
  let x = 0;
  if (settings.align !== 'left') {
    x = (settings.centerX || 0) - (text.length * cell) / 2;
  } else {
    x = settings.left || 0;
  }
  const top = (settings.centerY || 0) - glyphHeight / 2 + (settings.offsetY || 0);
  let added = 0;
  for (const character of text) {
    const code = character.codePointAt(0);
    const uv = font.glyphUV(code);
    const tint = typeof settings.tint === 'function' ? settings.tint(added) : color;
    batch.quad(
      [
        [x, top, tint],
        [x + cell, top, tint],
        [x + cell, top + glyphHeight, tint],
        [x, top + glyphHeight, tint],
      ],
      [uv.u0, uv.v0, uv.u1, uv.v0, uv.u1, uv.v1, uv.u0, uv.v1]
    );
    x += cell;
    added += 1;
  }
  return added;
}

/** Draws `value` with a hard drop shadow, the way the vanilla UI outlines text. */
function addShadowedText(batch, value, options) {
  const settings = options || {};
  const shadow = settings.shadow === undefined ? 0.14 : settings.shadow;
  if (shadow > 0) {
    addText(batch, value, Object.assign({}, settings, {
      color: [0, 0, 0, 0.55],
      tint: undefined,
      offsetY: (settings.offsetY || 0) + (settings.pixelSize || 1) * shadow * 8,
    }));
  }
  return addText(batch, value, settings);
}

class Overlay {
  /**
   * @param {object} gl `{ fn, scratch }`. `fn` holds the GL entry points by name,
   *   `scratch(bytes)` returns a pointer GL can read the bytes from.
   * @param {object} options `{ log }` for diagnostics.
   */
  constructor(gl, options) {
    this.gl = gl;
    this.log = (options && options.log) || function noop() {};
    this.ready = false;
    this.program = null;
    this.atlas = null;
    this.locations = null;
    this.stats = { frames: 0, solidVertices: 0, textVertices: 0 };
  }

  compile(type, source) {
    const fn = this.gl.fn;
    const shader = fn.createShader(type);
    fn.shaderSource(shader, source);
    fn.compileShader(shader);
    const status = fn.getShaderiv(shader, GL.COMPILE_STATUS);
    if (!status) {
      throw new Error('shader compile failed: ' + fn.getShaderInfoLog(shader));
    }
    return shader;
  }

  /** Builds the program and the font texture once; throws with the driver log on failure. */
  ensure() {
    if (this.ready) {
      return true;
    }
    const fn = this.gl.fn;
    const vertex = this.compile(GL.VERTEX_SHADER, VERTEX_SHADER);
    const fragment = this.compile(GL.FRAGMENT_SHADER, FRAGMENT_SHADER);
    const program = fn.createProgram();
    fn.attachShader(program, vertex);
    fn.attachShader(program, fragment);
    fn.linkProgram(program);
    if (!fn.getProgramiv(program, GL.LINK_STATUS)) {
      throw new Error('program link failed: ' + fn.getProgramInfoLog(program));
    }
    this.program = program;
    this.locations = {
      pos: fn.getAttribLocation(program, 'aPos'),
      color: fn.getAttribLocation(program, 'aColor'),
      uv: fn.getAttribLocation(program, 'aUV'),
      viewport: fn.getUniformLocation(program, 'uViewport'),
      font: fn.getUniformLocation(program, 'uFont'),
      textured: fn.getUniformLocation(program, 'uTextured'),
    };
    const texture = fn.genTextures(1);
    fn.activeTexture(GL.TEXTURE0);
    fn.bindTexture(GL.TEXTURE_2D, texture);
    fn.texParameteri(GL.TEXTURE_2D, GL.TEXTURE_MIN_FILTER, GL.NEAREST);
    fn.texParameteri(GL.TEXTURE_2D, GL.TEXTURE_MAG_FILTER, GL.NEAREST);
    fn.texParameteri(GL.TEXTURE_2D, GL.TEXTURE_WRAP_S, GL.CLAMP_TO_EDGE);
    fn.texParameteri(GL.TEXTURE_2D, GL.TEXTURE_WRAP_T, GL.CLAMP_TO_EDGE);
    const pixels = font.atlasData();
    fn.texImage2D(GL.TEXTURE_2D, 0, GL.ALPHA, font.ATLAS_WIDTH, font.ATLAS_HEIGHT, 0,
      GL.ALPHA, GL.UNSIGNED_BYTE, this.gl.scratch(pixels));
    this.atlas = texture;
    this.ready = true;
    this.log('overlay program ready');
    return true;
  }

  /** One scalar GL integer, or null when the injected bindings cannot read it. */
  integerState(key) {
    const fn = this.gl.fn;
    if (typeof fn.getInteger === 'function') {
      const value = fn.getInteger(key);
      return Number.isFinite(value) ? value : null;
    }
    if (typeof fn.getIntegerv === 'function') {
      const values = fn.getIntegerv(key);
      return Array.isArray(values) && Number.isFinite(values[0]) ? values[0] : null;
    }
    return null;
  }

  /** One GL boolean (an enable flag), or null when it cannot be read. */
  booleanState(key) {
    const fn = this.gl.fn;
    if (typeof fn.getBooleanv !== 'function') {
      return null;
    }
    const value = fn.getBooleanv(key);
    return typeof value === 'boolean' ? value : null;
  }

  /**
   * Everything the overlay is about to change, so it can be put back.
   *
   * Drawing into someone else's context without restoring it is what makes an
   * overlay work in isolation and break the game it is drawn over: the next
   * frame the game draws arrives with our program bound, our texture on unit 0,
   * a viewport we set and blending on. Every value is read defensively — a
   * driver, or the injected bindings, may simply not answer.
   */
  captureState() {
    const fn = this.gl.fn;
    const viewport = typeof fn.getIntegerv === 'function' ? fn.getIntegerv(GL.VIEWPORT) : null;
    return {
      program: this.integerState(GL.CURRENT_PROGRAM),
      arrayBuffer: this.integerState(GL.ARRAY_BUFFER_BINDING),
      texture: this.integerState(GL.TEXTURE_BINDING_2D),
      activeTexture: this.integerState(GL.ACTIVE_TEXTURE),
      viewport: Array.isArray(viewport) && viewport.length === 4 ? viewport.slice(0, 4) : null,
      blend: this.booleanState(GL.BLEND),
      depthTest: this.booleanState(GL.DEPTH_TEST),
      cullFace: this.booleanState(GL.CULL_FACE),
      scissor: this.booleanState(GL.SCISSOR_TEST),
      vertexArray: typeof fn.bindVertexArray === 'function'
        ? this.integerState(GL.VERTEX_ARRAY_BINDING)
        : null,
    };
  }

  /** Puts back what `captureState()` recorded; whatever could not be read is left alone. */
  restoreState(state) {
    if (state === null || state === undefined) {
      return;
    }
    const fn = this.gl.fn;
    const setFlag = (key, wanted) => {
      if (wanted === true) {
        fn.enable(key);
      } else if (wanted === false) {
        fn.disable(key);
      }
    };
    if (state.viewport !== null) {
      fn.viewport(state.viewport[0], state.viewport[1], state.viewport[2], state.viewport[3]);
    }
    setFlag(GL.BLEND, state.blend);
    setFlag(GL.DEPTH_TEST, state.depthTest);
    setFlag(GL.CULL_FACE, state.cullFace);
    setFlag(GL.SCISSOR_TEST, state.scissor);
    if (state.program !== null) {
      fn.useProgram(state.program);
    }
    if (state.activeTexture !== null) {
      fn.activeTexture(state.activeTexture);
    }
    if (state.texture !== null) {
      fn.bindTexture(GL.TEXTURE_2D, state.texture);
    }
    if (state.arrayBuffer !== null) {
      fn.bindBuffer(GL.ARRAY_BUFFER, state.arrayBuffer);
    }
    if (state.vertexArray !== null) {
      fn.bindVertexArray(state.vertexArray);
    }
  }

  begin(width, height) {
    const fn = this.gl.fn;
    fn.viewport(0, 0, width, height);
    fn.disable(GL.DEPTH_TEST);
    fn.disable(GL.CULL_FACE);
    fn.disable(GL.SCISSOR_TEST);
    fn.enable(GL.BLEND);
    fn.blendFunc(GL.SRC_ALPHA, GL.ONE_MINUS_SRC_ALPHA);
    fn.useProgram(this.program);
    fn.uniform2f(this.locations.viewport, width, height);
    fn.activeTexture(GL.TEXTURE0);
    fn.bindTexture(GL.TEXTURE_2D, this.atlas);
    fn.uniform1i(this.locations.font, 0);
    for (const attribute of [this.locations.pos, this.locations.color, this.locations.uv]) {
      fn.enableVertexAttribArray(attribute);
    }
  }

  submit(batch, textured) {
    if (batch.isEmpty()) {
      return 0;
    }
    const fn = this.gl.fn;
    fn.uniform1f(this.locations.textured, textured ? 1 : 0);
    const pointer = this.gl.scratch(batch.asFloat32());
    const stride = FLOATS_PER_VERTEX * 4;
    // A client-side vertex array is only legal with no buffer bound: with a VBO
    // still bound from the game, `vertexAttribPointer` reads our CPU pointer as a
    // buffer offset and the draw either reads garbage or faults.
    if (typeof fn.bindBuffer === 'function') {
      fn.bindBuffer(GL.ARRAY_BUFFER, 0);
    }
    fn.vertexAttribPointer(this.locations.pos, 2, GL.FLOAT, false, stride, pointer.add(0));
    fn.vertexAttribPointer(this.locations.color, 4, GL.FLOAT, false, stride, pointer.add(8));
    fn.vertexAttribPointer(this.locations.uv, 2, GL.FLOAT, false, stride, pointer.add(24));
    fn.drawArrays(GL.TRIANGLES, 0, batch.vertices);
    return 1;
  }

  /**
   * Ends the frame and puts the caller's state back.
   *
   * `0`, never `null`: Frida's `uint32` marshalling throws on `null`, so
   * `bindTexture(GL.TEXTURE_2D, null)` and `useProgram(null)` failed the whole
   * frame on a device, which is why a frame drew once and then stopped.
   */
  end(state) {
    const fn = this.gl.fn;
    for (const attribute of [this.locations.pos, this.locations.color, this.locations.uv]) {
      fn.disableVertexAttribArray(attribute);
    }
    this.restoreState(state);
  }

  /**
   * Builds (and draws) one frame.
   *
   * @param {object} frame `{ width, height, layout, badge, timeSeconds, theme }`.
   * @returns {object} counters for tests and diagnostics.
   */
  frame(frame) {
    const layout = frame && frame.layout;
    const badgeEnabled = Boolean(frame && frame.badge);
    if ((!layout || !layout.viewport) && !badgeEnabled) {
      return { drawCalls: 0, solidVertices: 0, textVertices: 0 };
    }
    // Captured before `ensure()`: building the program and uploading the atlas
    // also bind and enable things, and they are the game's to get back.
    const saved = this.captureState();
    if (!this.ensure()) {
      this.restoreState(saved);
      return { drawCalls: 0, solidVertices: 0, textVertices: 0 };
    }
    const batches = buildFrame(frame);
    let solidCalls = 0;
    let textCalls = 0;
    this.begin(frame.width, frame.height);
    try {
      solidCalls = this.submit(batches.solid, false);
      textCalls = this.submit(batches.glyphs, true);
    } finally {
      // Even a driver error on one call must not leave the game's GL state ours.
      this.end(saved);
    }

    this.stats.frames += 1;
    this.stats.solidVertices = batches.solid.vertices;
    this.stats.textVertices = batches.glyphs.vertices;
    return {
      drawCalls: solidCalls + textCalls,
      solidVertices: batches.solid.vertices,
      textVertices: batches.glyphs.vertices,
    };
  }
}

/**
 * Turns a frame description into the two vertex batches the renderer submits.
 * Pure: no GL, no clock, no globals — which is what lets the preview tool and
 * the tests reason about the exact same geometry the device draws.
 */
function buildFrame(frame) {
  const layout = frame.layout || { viewport: frame.viewport };
  const theme = frame.theme || {};
  const time = Number.isFinite(frame.timeSeconds) ? frame.timeSeconds : 0;
  const alpha = Number.isFinite(theme.alpha) ? theme.alpha : 0.94;
  const speed = Number.isFinite(theme.speed) ? theme.speed : 0.12;
  const saturation = Number.isFinite(theme.saturation) ? theme.saturation : 0.85;
  const solid = new Batch();
  const glyphs = new Batch();
  const buttonCount = layout.buttons ? layout.buttons.length : 0;

  if (layout.title) {
    // Title banner: covers the vanilla logo, so the menu reads as ours.
    const drop = Math.max(3, layout.title.h * 0.06);
    solid.rect({
      x: layout.title.x + drop, y: layout.title.y + drop, w: layout.title.w, h: layout.title.h,
    }, [0, 0, 0, 0.45], [0, 0, 0, 0.45]);
    // A rainbow banner rather than one flat fill: 32 vertical slices, each with
    // its own hue and its own top-to-bottom ramp.
    const slices = 32;
    const sliceWidth = layout.title.w / slices;
    for (let index = 0; index < slices; index += 1) {
      const hue = index / slices + 0.62 + time * speed;
      const stops = rgb.panelGradient(hue, time, { sheenSpeed: 0.2 });
      solid.rect({
        x: layout.title.x + index * sliceWidth,
        y: layout.title.y,
        w: sliceWidth + 1,
        h: layout.title.h,
      }, rgb.rgba(stops[0], alpha), rgb.rgba(stops[2], alpha));
    }
    const border = Math.max(1, layout.title.h * 0.08);
    const topBorder = rgb.rainbow(0, 2, time, { speed, saturation, value: 1 });
    const bottomBorder = rgb.rainbow(1, 2, time, { speed, saturation, value: 1 });
    solid.rect({ x: layout.title.x, y: layout.title.y, w: layout.title.w, h: border },
      rgb.rgba(topBorder, 1), rgb.rgba(topBorder, 1));
    solid.rect({ x: layout.title.x, y: layout.title.y + layout.title.h - border, w: layout.title.w, h: border },
      rgb.rgba(bottomBorder, 1), rgb.rgba(bottomBorder, 1));
    addShadowedText(glyphs, layout.title.text, {
      centerX: layout.title.x + layout.title.w / 2,
      centerY: layout.title.y + layout.title.h / 2,
      pixelSize: fitPixelSize(layout.title.text, layout.title.w * 0.86, layout.title.pixelSize),
      color: [1, 1, 1, 1],
      tint: (index) => rgb.rgba(rgb.rainbow(index, layout.title.text.length, time, { speed, saturation: 0.95, value: 1 }), 1),
    });
  }

  if (layout.stripe) {
    // Rainbow stripe under the title.
    for (let index = 0; index < 24; index += 1) {
      const sliceWidth = layout.stripe.w / 24;
      const color = rgb.rainbow(index, 24, time, { speed, saturation, value: 1 });
      solid.rect({
        x: layout.stripe.x + index * sliceWidth,
        y: layout.stripe.y,
        w: sliceWidth + 1,
        h: layout.stripe.h,
      }, rgb.rgba(color, 1), rgb.rgba(rgb.shade(color, 0.7), 1));
    }
  }

  // Buttons: one panel each, with two accent bars and a per-button hue.
  for (const button of layout.buttons || []) {
    const hue = 0.05 + button.index / Math.max(1, buttonCount) * 0.85 + time * speed;
    const stops = rgb.panelGradient(hue, time, { sheenSpeed: 0.35 });
    solid.rect(button, rgb.rgba(stops[0], alpha), rgb.rgba(stops[2], alpha));
    const accent = rgb.rainbow(button.index, buttonCount, time, { speed, saturation, value: 1 });
    const accentWidth = Math.max(2, button.w * 0.012);
    solid.rect({ x: button.x, y: button.y, w: accentWidth, h: button.h },
      rgb.rgba(accent, 1), rgb.rgba(rgb.shade(accent, 0.6), 1));
    solid.rect({ x: button.x + button.w - accentWidth, y: button.y, w: accentWidth, h: button.h },
      rgb.rgba(accent, 1), rgb.rgba(rgb.shade(accent, 0.6), 1));
    // Bevel: a bright top edge and a dark bottom edge make the panel read as a button.
    const bevel = Math.max(1, button.h * 0.05);
    const glow = rgb.shade(stops[0], 1.35);
    solid.rect({ x: button.x, y: button.y, w: button.w, h: bevel },
      rgb.rgba(glow, 0.9), rgb.rgba(glow, 0.5));
    solid.rect({ x: button.x, y: button.y + button.h - bevel, w: button.w, h: bevel },
      [0, 0, 0, 0.35], [0, 0, 0, 0.35]);
    addShadowedText(glyphs, button.label, {
      centerX: button.x + button.w / 2,
      centerY: button.y + button.h / 2,
      pixelSize: fitPixelSize(button.label, button.w * 0.7, button.pixelSize),
      color: [1, 1, 1, 0.98],
    });
  }

  if (layout.footer) {
    // Footer: the RGB badge.
    addShadowedText(glyphs, layout.footer.text, {
      centerX: layout.footer.centerX,
      centerY: layout.footer.centerY,
      pixelSize: fitPixelSize(layout.footer.text, layout.viewport.width * 0.4, layout.footer.pixelSize),
      color: [1, 1, 1, 0.9],
      tint: (index) => rgb.rgba(rgb.rainbow(index, layout.footer.text.length, time, { speed, saturation: 1, value: 1 }), 0.95),
    });
  }

  if (frame.badge) {
    const badge = frame.badge;
    const stops = rgb.panelGradient(0.08 + time * speed, time, { sheenSpeed: 0.3 });
    solid.rect(badge.rect, rgb.rgba(stops[0], 0.85), rgb.rgba(stops[2], 0.85));
    const inner = { x: badge.rect.x, y: badge.rect.y, w: Math.max(2, badge.rect.w * 0.02), h: badge.rect.h };
    const accent = rgb.rainbow(0, 3, time, { speed, saturation: 1, value: 1 });
    solid.rect(inner, rgb.rgba(accent, 1), rgb.rgba(rgb.shade(accent, 0.5), 1));
    addText(glyphs, badge.title, {
      left: badge.rect.x + inner.w + badge.pixelSize * 2,
      centerY: badge.rect.y + badge.rect.h * 0.34,
      pixelSize: badge.pixelSize,
      align: 'left',
      color: [1, 1, 1, 1],
      tint: (index) => rgb.rgba(rgb.rainbow(index, badge.title.length, time, { speed, saturation: 1, value: 1 }), 1),
    });
    addText(glyphs, badge.subtitle, {
      left: badge.rect.x + inner.w + badge.pixelSize * 2,
      centerY: badge.rect.y + badge.rect.h * 0.72,
      pixelSize: badge.pixelSize * 0.62,
      align: 'left',
      color: [1, 1, 1, 0.75],
    });
  }

  return { solid, glyphs };
}

module.exports = {
  GL, Overlay, Batch, addText, fitPixelSize, buildFrame, VERTEX_SHADER, FRAGMENT_SHADER,
};
