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
      glGetIntegerv: (key, out) => {
        out.writeInt(0);
        out.add(4).writeInt(0);
        out.add(8).writeInt(1280);
        out.add(12).writeInt(720);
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
          { name: 'libminecraftpe.so', base: new Pointer(device, GAME_BASE), size: device.gameBytes.length },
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
        alloc: (size) => device.alloc(size),
        allocUtf8String: (text) => device.allocUtf8String(text),
        readByteArray: (pointer, length) => device.readBytes(pointer.value, length).buffer,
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
