// node:napi — N-API addon loading (implementation in the napi subproject).
"use strict";

const native = globalThis.__jsrt_napi;

function load(filename) {
  return native.load(String(filename));
}

module.exports = { load: load };
