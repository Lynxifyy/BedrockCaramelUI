'use strict';

// A recorder standing in for GLES. `gles.js` only ever sees this interface, so
// the whole draw pipeline is exercised without a GPU: the assertions are about
// which calls happen, in which order, with which state.
//
// It is also strict where real GL is strict. Frida marshals `uint32` arguments
// through a `NativeFunction`, and `null` is not a number it can convert: the call
// throws instead of binding 0. Passing `null` to `useProgram` or `bindTexture`
// therefore failed every frame on a device while a permissive mock here said it
// was fine, so the recorder refuses it too.

/** Argument positions declared `uint32` in src/main.js's NativeFunction tables. */
const UINT32_ARGUMENTS = {
  createShader: [0],
  useProgram: [0],
  bindTexture: [0, 1],
  enable: [0],
  disable: [0],
  blendFunc: [0, 1],
  activeTexture: [0],
  bindBuffer: [0, 1],
  bindVertexArray: [0],
  enableVertexAttribArray: [0],
  disableVertexAttribArray: [0],
  drawArrays: [0],
  texParameteri: [0, 1],
  getIntegerv: [0],
  getBooleanv: [0],
};

/** GL state the fake game starts with, so a restore has values to put back. */
const GL_STATE = {
  0x8b8d: 777, // GL_CURRENT_PROGRAM
  0x8069: 888, // GL_TEXTURE_BINDING_2D
  0x84e0: 0x84c0, // GL_ACTIVE_TEXTURE
  0x8894: 999, // GL_ARRAY_BUFFER_BINDING
  0x85b5: 42, // GL_VERTEX_ARRAY_BINDING
};

const GL_ENABLED = {
  0x0be2: true, // GL_BLEND
  0x0b71: true, // GL_DEPTH_TEST
  0x0b44: false, // GL_CULL_FACE
  0x0c11: false, // GL_SCISSOR_TEST
};

function makeGl() {
  const calls = [];
  const checkNulls = (name, args) => {
    for (const position of UINT32_ARGUMENTS[name] || []) {
      if (args[position] === null || args[position] === undefined) {
        throw new TypeError(name + ': null passed for a uint32 argument at ' + position);
      }
    }
  };
  const record = (name) => (...args) => {
    checkNulls(name, args);
    calls.push([name].concat(args));
  };
  const fn = {
    createShader: (type) => {
      checkNulls('createShader', [type]);
      calls.push(['createShader', type]);
      return type === 0x8b31 ? 101 : 102;
    },
    shaderSource: record('shaderSource'),
    compileShader: record('compileShader'),
    getShaderiv: () => 1,
    getShaderInfoLog: () => '',
    createProgram: () => {
      calls.push(['createProgram']);
      return 201;
    },
    attachShader: record('attachShader'),
    linkProgram: record('linkProgram'),
    getProgramiv: () => 1,
    getProgramInfoLog: () => '',
    useProgram: record('useProgram'),
    getAttribLocation: (program, name) => ({ aPos: 0, aColor: 1, aUV: 2 }[name]),
    getUniformLocation: (program, name) => ({ uViewport: 10, uFont: 11, uTextured: 12 }[name]),
    uniform1i: record('uniform1i'),
    uniform1f: record('uniform1f'),
    uniform2f: record('uniform2f'),
    enableVertexAttribArray: record('enableVertexAttribArray'),
    disableVertexAttribArray: record('disableVertexAttribArray'),
    vertexAttribPointer: record('vertexAttribPointer'),
    genTextures: () => {
      calls.push(['genTextures', 1]);
      return 301;
    },
    bindTexture: record('bindTexture'),
    bindBuffer: record('bindBuffer'),
    bindVertexArray: record('bindVertexArray'),
    texImage2D: record('texImage2D'),
    texParameteri: record('texParameteri'),
    activeTexture: record('activeTexture'),
    drawArrays: (mode, first, count) => {
      checkNulls('drawArrays', [mode]);
      calls.push(['drawArrays', mode, first, count]);
    },
    enable: record('enable'),
    disable: record('disable'),
    blendFunc: record('blendFunc'),
    viewport: record('viewport'),
    getIntegerv: (key) => {
      checkNulls('getIntegerv', [key]);
      return key === 0x0ba2 ? [0, 0, 1280, 720] : [GL_STATE[key] || 0];
    },
    getInteger: (key) => (key === 0x0ba2 ? 0 : GL_STATE[key] || 0),
    getBooleanv: (key) => {
      checkNulls('getBooleanv', [key]);
      return GL_ENABLED[key] === true;
    },
  };

  const scratch = (typedArray) => ({
    bytes: typedArray.length,
    add(offset) {
      return { offset };
    },
  });

  return {
    fn,
    scratch,
    calls,
    countOf(name) {
      return calls.filter((call) => call[0] === name).length;
    },
    draws() {
      return calls.filter((call) => call[0] === 'drawArrays');
    },
    names() {
      return calls.map((call) => call[0]);
    },
  };
}

module.exports = { makeGl };
