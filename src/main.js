'use strict';

// CaramelUI — an RGB main-menu skin for Minecraft Bedrock, delivered as a
// Frida script (run it with frida-server, or bake it into a gadget .so).
//
// It draws into the game's own GL context right before the frame is presented,
// so nothing of the game's render pipeline is replaced: the overlay paints
// exactly over the vanilla main-menu widgets, and taps keep landing on the real
// buttons underneath.
//
// The three hooks come from the offset profile that matches the loaded library:
//   DefaultUIRendererCompositorStage::render  -> "the interface is on screen"
//   OreUI::View::OnReadyForBindings           -> which route is active
//   eglSwapBuffers                            -> our drawing, with a live context
// Every one of them is checked against its recorded byte signature first; a
// mismatch means a different Minecraft build, and the script refuses to hook.

const config = require('./config');
const offsets = require('./offsets');
const sig = require('./sig');
const layoutOf = require('./layout');
const detectOf = require('./detect');
const glModule = require('./gles');
const profilesOf = require('./profiles');

const TAG = '[caramel]';
const EGL_WIDTH = 0x3057;
const EGL_HEIGHT = 0x3056;
const GL_VIEWPORT = 0x0ba2;

function log() {
  if (!config.debug) {
    return;
  }
  console.log(TAG + ' ' + Array.prototype.join.call(arguments, ' '));
}

function fail(message) {
  console.error(TAG + ' ' + message);
}

/** Finds libminecraftpe in the process, or null. */
function findGameModule() {
  const modules = Process.enumerateModules();
  for (const module of modules) {
    if (module.name.indexOf('libminecraftpe') === 0) {
      return module;
    }
  }
  return null;
}

/**
 * Looks up an export on Frida 16 and 17. 16 has `Module.findExportByName`; 17
 * keeps it as a deprecated alias and adds per-module and global getters, so try
 * each in turn rather than pinning the payload to one runtime.
 */
function findExport(moduleName, symbol) {
  if (typeof Module.findExportByName === 'function') {
    const address = Module.findExportByName(moduleName, symbol);
    if (address !== null && address !== undefined) {
      return address;
    }
  }
  if (moduleName === null || moduleName === undefined) {
    if (typeof Module.getGlobalExportByName === 'function') {
      return Module.getGlobalExportByName(symbol);
    }
    if (typeof Module.findGlobalExportByName === 'function') {
      return Module.findGlobalExportByName(symbol);
    }
    return null;
  }
  let module = null;
  try {
    module = Process.getModuleByName(moduleName);
  } catch (error) {
    return null;
  }
  if (typeof module.getExportByName === 'function') {
    return module.getExportByName(symbol);
  }
  if (typeof module.findExportByName === 'function') {
    return module.findExportByName(symbol);
  }
  return null;
}

/** Locates a GL entry point inside whichever GLES library the device loaded. */
function findGlModule() {
  const modules = Process.enumerateModules();
  for (const module of modules) {
    if (/^libGLESv2.*\.so$/.test(module.name) || module.name.indexOf('libGLES') === 0) {
      if (findExport(module.name, 'glDrawArrays') !== null) {
        return module.name;
      }
    }
  }
  return null;
}

/** Reads `length` bytes at `address` as a Uint8Array, or null. */
function readBytes(address, length) {
  try {
    const buffer = Memory.readByteArray(address, length);
    return new Uint8Array(buffer);
  } catch (error) {
    return null;
  }
}

/** Checks a target against its recorded signature. */
function verify(address, signature, label, versionLabel) {
  const pattern = sig.parseSignature(signature);
  if (pattern === null) {
    fail(label + ': no usable signature in the offset pack, refusing to hook');
    return false;
  }
  const bytes = readBytes(address, pattern.length);
  if (bytes === null) {
    fail(label + ': cannot read target bytes');
    return false;
  }
  if (!sig.matchesSignature(bytes, pattern, config.minFixedBytes)) {
    fail(label + ': signature mismatch at ' + address + ' — this is not Minecraft ' +
      versionLabel + ', refusing to hook');
    return false;
  }
  return true;
}

/**
 * Reads the C strings a UI view object points at, so the route name OreUI
 * publishes can be matched without knowing the object's layout.
 */
function stringsOn(pointer, maxSlots, maxLength) {
  const found = [];
  if (pointer.isNull()) {
    return found;
  }
  const slotCount = maxSlots || 48;
  const limit = maxLength || 96;
  for (let index = 0; index < slotCount; index += 1) {
    let candidate;
    try {
      candidate = pointer.add(index * 8).readPointer();
    } catch (error) {
      break;
    }
    if (candidate.isNull()) {
      continue;
    }
    let range;
    try {
      range = Process.findRangeByAddress(candidate);
    } catch (error) {
      range = null;
    }
    if (range === null || !range.readable) {
      continue;
    }
    let text;
    try {
      text = candidate.readUtf8String(limit);
    } catch (error) {
      continue;
    }
    if (text === null || text.length < 3) {
      continue;
    }
    if (!/^[\x20-\x7e]+$/.test(text)) {
      continue;
    }
    found.push(text);
    if (found.length >= 24) {
      break;
    }
  }
  return found;
}

/** Builds the GL entry points as NativeFunctions on top of `library`. */
function bindGl(library) {
  const bind = (name, ret, args) => {
    const address = findExport(library, name);
    if (address === null) {
      throw new Error('missing GL export: ' + name);
    }
    return new NativeFunction(address, ret, args);
  };
  return {
    createShader: bind('glCreateShader', 'uint32', ['uint32']),
    shaderSource: bind('glShaderSource', 'void', ['uint32', 'int', 'pointer', 'pointer']),
    compileShader: bind('glCompileShader', 'void', ['uint32']),
    getShaderiv: bind('glGetShaderiv', 'void', ['uint32', 'uint32', 'pointer']),
    getShaderInfoLog: bind('glGetShaderInfoLog', 'void', ['uint32', 'int', 'pointer', 'pointer']),
    createProgram: bind('glCreateProgram', 'uint32', []),
    attachShader: bind('glAttachShader', 'void', ['uint32', 'uint32']),
    linkProgram: bind('glLinkProgram', 'void', ['uint32']),
    getProgramiv: bind('glGetProgramiv', 'void', ['uint32', 'uint32', 'pointer']),
    getProgramInfoLog: bind('glGetProgramInfoLog', 'void', ['uint32', 'int', 'pointer', 'pointer']),
    useProgram: bind('glUseProgram', 'void', ['uint32']),
    getAttribLocation: bind('glGetAttribLocation', 'int', ['uint32', 'pointer']),
    getUniformLocation: bind('glGetUniformLocation', 'int', ['uint32', 'pointer']),
    uniform1i: bind('glUniform1i', 'void', ['int', 'int']),
    uniform1f: bind('glUniform1f', 'void', ['int', 'float']),
    uniform2f: bind('glUniform2f', 'void', ['int', 'float', 'float']),
    enableVertexAttribArray: bind('glEnableVertexAttribArray', 'void', ['uint32']),
    disableVertexAttribArray: bind('glDisableVertexAttribArray', 'void', ['uint32']),
    vertexAttribPointer: bind('glVertexAttribPointer', 'void',
      ['uint32', 'int', 'uint32', 'uint8', 'int', 'pointer']),
    genTextures: bind('glGenTextures', 'void', ['int', 'pointer']),
    bindTexture: bind('glBindTexture', 'void', ['uint32', 'uint32']),
    texImage2D: bind('glTexImage2D', 'void',
      ['uint32', 'int', 'int', 'int', 'int', 'int', 'uint32', 'uint32', 'pointer']),
    texParameteri: bind('glTexParameteri', 'void', ['uint32', 'uint32', 'int']),
    activeTexture: bind('glActiveTexture', 'void', ['uint32']),
    drawArrays: bind('glDrawArrays', 'void', ['uint32', 'int', 'int']),
    enable: bind('glEnable', 'void', ['uint32']),
    disable: bind('glDisable', 'void', ['uint32']),
    blendFunc: bind('glBlendFunc', 'void', ['uint32', 'uint32']),
    viewport: bind('glViewport', 'void', ['int', 'int', 'int', 'int']),
    getIntegerv: bind('glGetIntegerv', 'void', ['uint32', 'pointer']),
  };
}

/** A scratch allocator that grows on demand and hands GL stable pointers. */
function makeScratch() {
  let block = null;
  let size = 0;
  return function scratch(typedArray) {
    const needed = typedArray.byteLength;
    if (needed > size) {
      size = Math.max(needed, 64 * 1024);
      block = Memory.alloc(size);
    }
    block.writeByteArray(new Uint8Array(typedArray.buffer, typedArray.byteOffset, needed));
    return block;
  };
}

/** Wraps the GL bindings so JS strings become the pointers GL expects. */
function wrapGl(raw, scratch) {
  const withString = (value) => {
    const buffer = Memory.allocUtf8String(value);
    return buffer;
  };
  return {
    scratch,
    fn: {
      createShader: raw.createShader,
      shaderSource: (shader, source) => {
        const text = withString(source);
        const length = Memory.alloc(4);
        length.writeInt(source.length);
        const array = Memory.alloc(Process.pointerSize);
        array.writePointer(text);
        raw.shaderSource(shader, 1, array, length);
      },
      compileShader: raw.compileShader,
      getShaderiv: (shader, key) => {
        const out = Memory.alloc(4);
        raw.getShaderiv(shader, key, out);
        return out.readInt();
      },
      getShaderInfoLog: (shader) => {
        const out = Memory.alloc(1024);
        raw.getShaderInfoLog(shader, 1024, Memory.alloc(4), out);
        return out.readUtf8String();
      },
      createProgram: raw.createProgram,
      attachShader: raw.attachShader,
      linkProgram: raw.linkProgram,
      getProgramiv: (program, key) => {
        const out = Memory.alloc(4);
        raw.getProgramiv(program, key, out);
        return out.readInt();
      },
      getProgramInfoLog: (program) => {
        const out = Memory.alloc(1024);
        raw.getProgramInfoLog(program, 1024, Memory.alloc(4), out);
        return out.readUtf8String();
      },
      useProgram: raw.useProgram,
      getAttribLocation: (program, name) => raw.getAttribLocation(program, withString(name)),
      getUniformLocation: (program, name) => raw.getUniformLocation(program, withString(name)),
      uniform1i: raw.uniform1i,
      uniform1f: raw.uniform1f,
      uniform2f: raw.uniform2f,
      enableVertexAttribArray: raw.enableVertexAttribArray,
      disableVertexAttribArray: raw.disableVertexAttribArray,
      vertexAttribPointer: raw.vertexAttribPointer,
      genTextures: () => {
        const out = Memory.alloc(4);
        raw.genTextures(1, out);
        return out.readU32();
      },
      bindTexture: raw.bindTexture,
      texImage2D: raw.texImage2D,
      texParameteri: raw.texParameteri,
      activeTexture: raw.activeTexture,
      drawArrays: raw.drawArrays,
      enable: raw.enable,
      disable: raw.disable,
      blendFunc: raw.blendFunc,
      viewport: raw.viewport,
      getIntegerv: (key) => {
        const out = Memory.alloc(16);
        raw.getIntegerv(key, out);
        return [out.readInt(), out.add(4).readInt(), out.add(8).readInt(), out.add(12).readInt()];
      },
    },
  };
}

function main() {
  const game = findGameModule();
  if (game === null) {
    fail('libminecraftpe.so is not loaded; start Minecraft first');
    return;
  }
  log('game module', game.name, 'base', game.base, 'size', game.size);

  const profile = profilesOf.pickBySize(offsets.profiles, game.size);
  if (profile === null) {
    fail('libminecraftpe.so is ' + game.size + ' bytes, which is not a supported build; this ' +
      'script knows ' + profilesOf.describe(offsets.profiles));
    return;
  }
  const targets = profilesOf.hooksOf(profile);
  if (targets === null) {
    fail('the ' + profile.game.versionLabel + ' offset profile does not hold the hooks this ' +
      'script needs');
    return;
  }
  const versionLabel = profile.game.versionLabel;
  const renderSlot = targets.render.slot;
  const bindingsSlot = targets.bindings.slot;

  const renderAddress = game.base.add(targets.render.address);
  const bindingsAddress = game.base.add(targets.bindings.address);

  const detector = detectOf.makeDetector(config);
  const hooks = [];
  let overlay = null;
  let drawing = false;
  let broken = null;
  let glLibrary = null;
  let scratch = null;
  let surfaceWidth = 0;
  let surfaceHeight = 0;

  // --- GL -------------------------------------------------------------
  function ensureOverlay() {
    if (overlay !== null) {
      return overlay;
    }
    glLibrary = glLibrary || findGlModule();
    if (glLibrary === null) {
      throw new Error('no GLES library found');
    }
    scratch = scratch || makeScratch();
    const raw = bindGl(glLibrary);
    overlay = new glModule.Overlay(wrapGl(raw, scratch), { log: log });
    log('GL bindings from', glLibrary);
    return overlay;
  }

  function surfaceSize() {
    if (surfaceWidth > 0 && surfaceHeight > 0) {
      return { width: surfaceWidth, height: surfaceHeight };
    }
    const raw = overlay ? overlay.gl.fn.getIntegerv(GL_VIEWPORT) : null;
    if (raw !== null && raw[2] > 0 && raw[3] > 0) {
      surfaceWidth = raw[2];
      surfaceHeight = raw[3];
    }
    return { width: surfaceWidth, height: surfaceHeight };
  }

  function draw() {
    if (drawing || broken !== null) {
      return;
    }
    drawing = true;
    try {
      const engine = ensureOverlay();
      if (!(surfaceWidth > 0 && surfaceHeight > 0)) {
        const viewport = engine.gl.fn.getIntegerv(GL_VIEWPORT);
        if (viewport[2] > 0 && viewport[3] > 0) {
          surfaceWidth = viewport[2];
          surfaceHeight = viewport[3];
        }
      }
      const size = surfaceSize();
      const menu = detector.isMenu();
      const badge = config.badge && config.badge.show !== false
        ? layoutOf.badgeLayout(size.width, size.height, detector.state().route)
        : null;
      if (!menu && badge === null) {
        return;
      }
      const layout = menu ? layoutOf.menuLayout(size.width, size.height, config.menu) : null;
      if (layout === null && badge === null) {
        return;
      }
      engine.frame({
        width: size.width,
        height: size.height,
        layout: layout || { viewport: size, title: null, buttons: [], stripe: null, footer: null },
        badge: menu ? null : badge,
        timeSeconds: Date.now() / 1000,
        theme: config.theme,
      });
    } catch (error) {
      broken = String(error);
      fail('overlay disabled: ' + broken);
    } finally {
      drawing = false;
    }
  }

  // --- hooks ----------------------------------------------------------
  function attach(address, callbacks) {
    const listener = Interceptor.attach(address, callbacks);
    hooks.push(listener);
    return listener;
  }

  if (verify(renderAddress, renderSlot.signature, 'DefaultUIRendererCompositorStage::render',
    versionLabel)) {
    attach(renderAddress, {
      onEnter() {
        detector.noteUiFrame();
      },
    });
    log('hooked the UI compositor stage at', renderAddress);
  }

  if (verify(bindingsAddress, bindingsSlot.signature, 'OreUI::View::OnReadyForBindings',
    versionLabel)) {
    attach(bindingsAddress, {
      onEnter(args) {
        const strings = stringsOn(args[0], 48, 96);
        if (strings.length > 0) {
          const match = detector.noteRoute(strings);
          if (match !== null) {
            log('menu route:', match);
          }
        }
      },
    });
    log('hooked the OreUI view bindings at', bindingsAddress);
  }

  const swapNames = ['eglSwapBuffers', 'eglSwapBuffersWithDamageKHR'];
  for (const name of swapNames) {
    const address = findExport(null, name);
    if (address === null) {
      continue;
    }
    attach(address, {
      onEnter(args) {
        if (!config.enabled) {
          return;
        }
        const size = readSurfaceSize(args[0], args[1]);
        if (size !== null) {
          surfaceWidth = size.width;
          surfaceHeight = size.height;
        }
        draw();
      },
    });
    log('hooked', name);
  }

  // --- surface size ---------------------------------------------------
  let querySurface = null;
  const egl = findExport(null, 'eglQuerySurface');
  if (egl !== null) {
    querySurface = new NativeFunction(egl, 'int', ['pointer', 'pointer', 'int', 'pointer']);
  }
  function readSurfaceSize(display, surface) {
    if (querySurface === null || display.isNull() || surface.isNull()) {
      return null;
    }
    try {
      const out = Memory.alloc(4);
      if (querySurface(display, surface, EGL_WIDTH, out) === 0) {
        return null;
      }
      const width = out.readInt();
      if (querySurface(display, surface, EGL_HEIGHT, out) === 0) {
        return null;
      }
      const height = out.readInt();
      if (width <= 0 || height <= 0) {
        return null;
      }
      return { width, height };
    } catch (error) {
      return null;
    }
  }

  // --- control --------------------------------------------------------
  rpc.exports = {
    state() {
      return {
        game: versionLabel,
        librarySize: profile.game.librarySize,
        gl: glLibrary,
        overlay: overlay !== null && overlay.ready,
        broken,
        detection: detector.state(),
        stats: overlay ? overlay.stats : null,
      };
    },
    routes() {
      return detector.routes();
    },
    override(mode) {
      return detector.setOverride(mode);
    },
    setTheme(theme) {
      if (theme && typeof theme === 'object') {
        Object.assign(config.theme, theme);
      }
      return config.theme;
    },
    unload() {
      for (const listener of hooks) {
        try {
          listener.detach();
        } catch (error) {
          // already gone
        }
      }
      hooks.length = 0;
      overlay = null;
    },
  };

  log('ready for Minecraft', profile.game.versionName, '(' + versionLabel + ')');
}

main();
