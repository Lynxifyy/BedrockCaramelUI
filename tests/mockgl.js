'use strict';

// A recorder standing in for GLES. `gles.js` only ever sees this interface, so
// the whole draw pipeline is exercised without a GPU: the assertions are about
// which calls happen, in which order, with which state.

function makeGl() {
  const calls = [];
  const record = (name) => (...args) => {
    calls.push([name].concat(args));
  };
  const fn = {
    createShader: (type) => {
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
    texImage2D: record('texImage2D'),
    texParameteri: record('texParameteri'),
    activeTexture: record('activeTexture'),
    drawArrays: (mode, first, count) => {
      calls.push(['drawArrays', mode, first, count]);
    },
    enable: record('enable'),
    disable: record('disable'),
    blendFunc: record('blendFunc'),
    viewport: record('viewport'),
    getIntegerv: () => [0, 0, 1280, 720],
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
