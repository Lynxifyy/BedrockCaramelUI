'use strict';

// A tiny simulation of the Frida runtime (Process, Memory, Interceptor,
// NativeFunction, rpc) good enough to run the built payload end to end in Node.
//
// The game module is a byte region the test fills from the offset pack, so the
// script's signature checks run against the real recorded bytes. GL is a
// recorder that understands the pointer arguments the payload passes.

const GL_HEAP_BASE = 0x10000000;
const GAME_BASE = 0x20000000;
const EXPORT_BASE = 0x30000000;

const PAGE = 4096;
const SPARSE_THRESHOLD = 64 * 1024 * 1024;

/**
 * A byte region that allocates only the pages written to.
 *
 * A real libminecraftpe is ~340 MB while the tests touch a few hundred bytes of
 * it, and the payload only reads the module's `size` from it. The proxy gives
 * the index access the rest of this file uses; everything else is the slice/set
 * pair `Device` relies on.
 */
class PagedBytes {
  constructor(size) {
    this.length = size;
    this.pages = new Map();
    return new Proxy(this, {
      get(target, key, receiver) {
        if (typeof key === 'string' && /^\d+$/.test(key)) {
          return target.readByte(Number(key));
        }
        return Reflect.get(target, key, receiver);
      },
      set(target, key, value, receiver) {
        if (typeof key === 'string' && /^\d+$/.test(key)) {
          target.writeByte(Number(key), value);
          return true;
        }
        return Reflect.set(target, key, value, receiver);
      },
    });
  }

  pageOf(address, create) {
    const index = Math.floor(address / PAGE);
    let page = this.pages.get(index);
    if (page === undefined && create) {
      page = new Uint8Array(PAGE);
      this.pages.set(index, page);
    }
    return page;
  }

  readByte(address) {
    if (address < 0 || address >= this.length) {
      return undefined;
    }
    const page = this.pageOf(address, false);
    return page === undefined ? 0 : page[address % PAGE];
  }

  writeByte(address, value) {
    if (address < 0 || address >= this.length) {
      throw new RangeError('write at 0x' + address.toString(16) + ' is past the region end');
    }
    this.pageOf(address, true)[address % PAGE] = value & 0xff;
  }

  slice(start, end) {
    const from = Math.max(0, start);
    const to = Math.min(end === undefined ? this.length : end, this.length);
    const out = new Uint8Array(Math.max(0, to - from));
    for (let index = from; index < to; index += 1) {
      out[index - from] = this.readByte(index);
    }
    return out;
  }

  set(bytes, offset) {
    const base = offset || 0;
    for (let index = 0; index < bytes.length; index += 1) {
      this.writeByte(base + index, bytes[index]);
    }
    return this;
  }
}

class Pointer {
  constructor(device, address) {
    this.device = device;
    this.value = address >>> 0;
  }

  add(offset) {
    return new Pointer(this.device, this.value + offset);
  }

  sub(offset) {
    return new Pointer(this.device, this.value - offset);
  }

  isNull() {
    return this.value === 0;
  }

  compare(other) {
    return this.value - (other && other.value ? other.value : 0);
  }

  toUInt32() {
    return this.value;
  }

  toString() {
    return '0x' + this.value.toString(16);
  }

  readPointer() {
    return new Pointer(this.device, this.device.readU32(this.value));
  }

  writePointer(pointer) {
    this.device.writeU32(this.value, pointer.value);
    return this;
  }

  readU32() {
    return this.device.readU32(this.value);
  }

  writeU32(value) {
    this.device.writeU32(this.value, value);
    return this;
  }

  readInt() {
    const value = this.device.readU32(this.value);
    return value >= 0x80000000 ? value - 0x100000000 : value;
  }

  writeInt(value) {
    this.device.writeU32(this.value, value < 0 ? value + 0x100000000 : value);
    return this;
  }

  readU8() {
    return this.device.readBytes(this.value, 1)[0];
  }

  readByteArray(length) {
    return this.device.readBytes(this.value, length).buffer;
  }

  writeByteArray(bytes) {
    this.device.writeBytes(this.value, bytes);
    return this;
  }

  readUtf8String(maxLength) {
    return this.device.readUtf8(this.value, maxLength || 256);
  }
}

class Device {
  constructor(options) {
    const settings = options || {};
    this.logs = [];
    this.errors = [];
    this.hooks = [];
    this.regions = [];
    this.heap = new Uint8Array(settings.heapSize || 8 * 1024 * 1024);
    this.heapNext = 0x1000;
    this.regions.push({ base: GL_HEAP_BASE, data: this.heap });
    this.glCalls = [];
    this.moduleApi = settings.moduleApi || 'legacy';
    this.exports = new Map();
    this.impls = new Map();
    this.exportNext = 0;

    const gameSize = settings.gameSize || 0x14000000;
    this.gameBytes = gameSize > SPARSE_THRESHOLD ? new PagedBytes(gameSize) : new Uint8Array(gameSize);
    this.gameBase = GAME_BASE;
    this.regions.push({ base: this.gameBase, data: this.gameBytes });

    // What Frida reports as `module.size` is the span the loader mapped, page
    // aligned and rounded up — never the APK file's length — so the two are kept
    // different here on purpose: a payload that picks a profile by comparing them
    // fails this device, exactly as it failed on a phone.
    this.librarySize = settings.librarySize || gameSize;
    this.moduleSize = settings.moduleSize || (this.librarySize + 0x2f000);
    if (this.moduleSize === this.librarySize) {
      throw new Error('the fake device must report a module span that differs from librarySize');
    }

    if (settings.lib) {
      const copy = settings.lib;
      this.gameBytes.set(copy.subarray(0, Math.min(copy.length, this.gameBytes.length)), 0);
    }

    this.registerGl();
    this.registerEgl();
    this.install();
  }

  // --- memory -------------------------------------------------------
  regionFor(address) {
    for (const region of this.regions) {
      if (address >= region.base && address < region.base + region.data.length) {
        return { region, offset: address - region.base };
      }
    }
    return null;
  }

  readBytes(address, length) {
    const found = this.regionFor(address);
    if (found === null) {
      throw new Error('access violation reading 0x' + address.toString(16));
    }
    return found.region.data.slice(found.offset, found.offset + length);
  }

  writeBytes(address, bytes) {
    const found = this.regionFor(address);
    if (found === null) {
      throw new Error('access violation writing 0x' + address.toString(16));
    }
    found.region.data.set(bytes, found.offset);
  }

  readU32(address) {
    const found = this.regionFor(address);
    if (found === null) {
      throw new Error('access violation reading 0x' + address.toString(16));
    }
    const data = found.region.data;
    return (data[found.offset] | (data[found.offset + 1] << 8) |
      (data[found.offset + 2] << 16) | (data[found.offset + 3] << 24)) >>> 0;
  }

  writeU32(address, value) {
    const found = this.regionFor(address);
    if (found === null) {
      throw new Error('access violation writing 0x' + address.toString(16));
    }
    const data = found.region.data;
    data[found.offset] = value & 0xff;
    data[found.offset + 1] = (value >>> 8) & 0xff;
    data[found.offset + 2] = (value >>> 16) & 0xff;
    data[found.offset + 3] = (value >>> 24) & 0xff;
  }

  readUtf8(address, maxLength) {
    const found = this.regionFor(address);
    if (found === null) {
      throw new Error('access violation reading 0x' + address.toString(16));
    }
    let end = found.offset;
    const data = found.region.data;
    while (end < data.length && end - found.offset < maxLength && data[end] !== 0) {
      end += 1;
    }
    return Buffer.from(data.slice(found.offset, end)).toString('utf8');
  }

  alloc(size) {
    const address = GL_HEAP_BASE + this.heapNext;
    this.heapNext += Math.max(16, size + (8 - (size % 8)));
    return new Pointer(this, address);
  }

  allocUtf8String(text) {
    const bytes = Buffer.from(text, 'utf8');
    const pointer = this.alloc(bytes.length + 1);
    this.writeBytes(pointer.value, bytes);
    this.heap[this.heapNext - (bytes.length + 1) + bytes.length] = 0;
    // zero terminator: write it explicitly
    this.writeBytes(pointer.value + bytes.length, new Uint8Array([0]));
    return pointer;
  }

  writeAt(address, bytes) {
    this.writeBytes(address, bytes);
  }

  /** Writes a pointer into 8 bytes (the fake address space fits in 32). */
  writePointer64(address, pointer) {
    this.writeU32(address, pointer.value);
    this.writeU32(address + 4, 0);
  }

  /**
   * A view object whose fields are libc++ `std::string`s, the layout the game
   * really uses: short strings live inside the object (first byte `size << 1`,
   * characters after it) and long ones keep a heap pointer. `makeViewWithStrings`
   * is the `char *` layout the old detector assumed.
   */
  makeViewWithStdStrings(strings) {
    const field = 24;
    const object = this.alloc(field * (strings.length + 1));
    strings.forEach((text, index) => {
      const at = object.value + index * field;
      const bytes = Buffer.from(text, 'utf8');
      if (bytes.length <= 22) {
        this.writeAt(at, new Uint8Array([bytes.length << 1]));
        this.writeAt(at + 1, bytes);
        this.writeAt(at + 1 + bytes.length, new Uint8Array([0]));
      } else {
        const data = this.allocUtf8String(text);
        this.writeAt(at, new Uint8Array([(bytes.length << 1) | 1, 0, 0, 0, 0, 0, 0, 0]));
        this.writePointer64(at + 8, data);
        this.writeU32(at + 16, bytes.length);
      }
    });
    return object;
  }

  /** Writes the ASCII strings a view object would point at, and returns the object. */
  makeViewWithStrings(strings) {
    const object = this.alloc(8 * 16);
    strings.forEach((text, index) => {
      const pointer = this.allocUtf8String(text);
      this.writeU32(object.value + index * 8, pointer.value);
    });
    return object;
  }

  // --- native exports -----------------------------------------------
  addExport(name, impl) {
    const address = EXPORT_BASE + this.exportNext * 0x10;
    this.exportNext += 1;
    this.exports.set(name, new Pointer(this, address));
    this.impls.set(address, impl);
    return address;
  }

  registerGl() {
    const gl = this;
    const record = (name) => (...args) => {
      gl.glCalls.push([name].concat(args.map((arg) => (arg instanceof Pointer ? arg.value : arg))));
    };
    const byName = {
      glCreateShader: (type) => {
        gl.glCalls.push(['glCreateShader', type]);
        return type === 0x8b31 ? 101 : 102;
      },
      glShaderSource: record('glShaderSource'),
      glCompileShader: record('glCompileShader'),
      glGetShaderiv: (shader, key, out) => {
        out.writeInt(1);
      },
      glGetShaderInfoLog: record('glGetShaderInfoLog'),
      glCreateProgram: () => 201,
      glAttachShader: record('glAttachShader'),
      glLinkProgram: record('glLinkProgram'),
      glGetProgramiv: (program, key, out) => {
        out.writeInt(1);
      },
      glGetProgramInfoLog: record('glGetProgramInfoLog'),
      glUseProgram: record('glUseProgram'),
      glGetAttribLocation: (program, name) => {
        const text = name.readUtf8String();
        return { aPos: 0, aColor: 1, aUV: 2 }[text];
      },
      glGetUniformLocation: (program, name) => {
        const text = name.readUtf8String();
        return { uViewport: 10, uFont: 11, uTextured: 12 }[text];
      },
      glUniform1i: record('glUniform1i'),
      glUniform1f: record('glUniform1f'),
      glUniform2f: record('glUniform2f'),
      glEnableVertexAttribArray: record('glEnableVertexAttribArray'),
      glDisableVertexAttribArray: record('glDisableVertexAttribArray'),
      glVertexAttribPointer: record('glVertexAttribPointer'),
      glGenTextures: (count, out) => {
        out.writeInt(301);
        gl.glCalls.push(['glGenTextures', count]);
      },
      glBindTexture: record('glBindTexture'),
      glTexImage2D: record('glTexImage2D'),
      glTexParameteri: record('glTexParameteri'),
      glActiveTexture: record('glActiveTexture'),
      glDrawArrays: (mode, first, count) => {
        gl.glCalls.push(['glDrawArrays', mode, first, count]);
      },
      glEnable: record('glEnable'),
      glDisable: record('glDisable'),
      glBlendFunc: record('glBlendFunc'),
      glViewport: record('glViewport'),
      glBindBuffer: record('glBindBuffer'),
      glBindVertexArray: record('glBindVertexArray'),
      glGetIntegerv: (key, out) => {
        const values = {
          0x0ba2: [0, 0, 1280, 720], // GL_VIEWPORT
          0x8b8d: [0], // GL_CURRENT_PROGRAM
          0x84e0: [0x84c0], // GL_ACTIVE_TEXTURE
          0x8069: [0], // GL_TEXTURE_BINDING_2D
          0x8894: [0], // GL_ARRAY_BUFFER_BINDING
          0x85b5: [0], // GL_VERTEX_ARRAY_BINDING
        }[key] || [0];
        values.forEach((value, index) => out.add(index * 4).writeInt(value));
      },
      glGetBooleanv: (key, out) => {
        // Blending and the depth test are on in the fake game; culling and the
        // scissor test are off, so a restore has something real to put back.
        const on = key === 0x0be2 || key === 0x0b71;
        gl.glCalls.push(['glGetBooleanv', key]);
        out.writeByteArray(new Uint8Array([on ? 1 : 0]));
      },
    };
    for (const name of Object.keys(byName)) {
      this.addExport(name, byName[name]);
    }
    this.glLibrary = 'libGLESv2.so';
  }

  registerEgl() {
    this.eglSwapBuffers = new Pointer(this, this.addExport('eglSwapBuffers', () => 1));
    this.eglSwapBuffersWithDamageKHR = new Pointer(this, this.addExport('eglSwapBuffersWithDamageKHR', () => 1));
    this.addExport('eglQuerySurface', (display, surface, attribute, out) => {
      if (attribute === 0x3057) {
        out.writeInt(1280);
      } else {
        out.writeInt(720);
      }
      return 1;
    });
  }

  // --- frida surface -------------------------------------------------
  install() {
    const device = this;
    this.frida = {
      Process: {
        pointerSize: 8,
        enumerateModules: () => [
          { name: 'libminecraftpe.so', base: new Pointer(device, GAME_BASE), size: device.moduleSize },
          { name: 'libGLESv2.so', base: new Pointer(device, 0x40000000), size: 0x100000 },
          { name: 'libEGL.so', base: new Pointer(device, 0x41000000), size: 0x100000 },
        ],
        getModuleByName: (name) => {
          const module = device.frida.Process.enumerateModules().filter((entry) => entry.name === name)[0];
          if (module === undefined) {
            throw new Error('unable to find module ' + name);
          }
          return Object.assign({}, module, {
            findExportByName: (symbol) => {
              const found = device.exports.get(symbol);
              return found === undefined ? null : found;
            },
            getExportByName: (symbol) => {
              const found = device.exports.get(symbol);
              if (found === undefined) {
                throw new Error('unable to find export ' + symbol);
              }
              return found;
            },
          });
        },
        findRangeByAddress: (pointer) => {
          const found = device.regionFor(pointer.value);
          return found === null ? null : { base: new Pointer(device, found.region.base), size: found.region.data.length, readable: true };
        },
      },
      Module: device.moduleApi === 'modern'
        ? {
          // Frida 17: no Module.findExportByName, only the getters.
          getGlobalExportByName: (name) => {
            const found = device.exports.get(name);
            return found === undefined ? null : found;
          },
        }
        : {
          findExportByName: (library, name) => {
            if (library !== null && library !== device.glLibrary) {
              return null;
            }
            const found = device.exports.get(name);
            return found === undefined ? null : found;
          },
        },
      Memory: {
        // Deliberately no `readByteArray(pointer, length)`: Frida 17 reads bytes
        // through the pointer (`pointer.readByteArray(length)`), and the payload
        // has to survive with nothing else to fall back on.
        alloc: (size) => device.alloc(size),
        allocUtf8String: (text) => device.allocUtf8String(text),
      },
      Interceptor: {
        attach: (address, callbacks) => {
          const hook = { address: address.value, callbacks, detached: false };
          device.hooks.push(hook);
          return {
            detach: () => {
              hook.detached = true;
            },
          };
        },
      },
      // A plain function, not an arrow: the payload calls it with `new`, and a
      // returned function object then replaces the instance.
      NativeFunction: function NativeFunction(address, returnType, argumentTypes) {
        const target = address instanceof Pointer ? address.value : address;
        const impl = device.impls.get(target);
        if (impl === undefined) {
          throw new Error('NativeFunction on unmapped address 0x' + target.toString(16));
        }
        return function invoke() {
          return impl.apply(null, arguments);
        };
      },
      console: {
        log: (...args) => device.logs.push(args.join(' ')),
        error: (...args) => device.errors.push(args.join(' ')),
      },
      rpc: { exports: {} },
      Date,
      setTimeout,
      clearTimeout,
    };
    this.Pointer = Pointer;
  }

  hookAt(address) {
    return this.hooks.filter((hook) => hook.address === address);
  }

  glCount(name) {
    return this.glCalls.filter((call) => call[0] === name).length;
  }

  draws() {
    return this.glCalls.filter((call) => call[0] === 'glDrawArrays');
  }
}

module.exports = { Device, Pointer, GL_HEAP_BASE, GAME_BASE };
