// node:process — Node.js-compatible process object.
//
// Platform-specific behaviour (Android and POSIX hosts): stdout/stderr are
// written synchronously; stdin integration via epoll arrives with the stream
// modules; signals use a self-pipe (later). Everything is built from the
// __jsrt_process native primitives.
"use strict";

const EventEmitter = require("node:events");
const native = globalThis.__jsrt_process;
const version = "v" + native.versionString;

class Process extends EventEmitter {}

const process = new Process();

process.title = "jsruntime";
process.name = "jsruntime";
process.platform = native.platform();
process.arch = native.arch();
process.pid = native.pid();
process.env = native.env();
process.argv = ["jsruntime"];
process.execPath = "jsruntime";
process.version = version;
process.versions = {
  jsruntime: native.versionString,
  node: native.versionString,
};
process.release = { name: "jsruntime", version: version };
process.exitCode = 0;

process.cwd = function cwd() {
  return native.cwd();
};

process.hrtime = function hrtime(previous) {
  const now = native.hrtimeNs();
  if (previous === undefined) {
    return [Number(now / 1000000000n), Number(now % 1000000000n)];
  }
  if (!Array.isArray(previous) || previous.length !== 2) {
    const error = new TypeError(
      'The "time" argument must be an array of two numbers'
    );
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const previousNs =
    BigInt(previous[0]) * 1000000000n + BigInt(previous[1]);
  const difference = now - previousNs;
  return [
    Number(difference / 1000000000n),
    Number(difference % 1000000000n),
  ];
};

process.hrtime.bigint = function bigint() {
  return native.hrtimeNs();
};

process.uptime = function uptime() {
  return native.uptimeMs() / 1000;
};

process.memoryUsage = function memoryUsage() {
  return {
    rss: 0,
    heapTotal: 0,
    heapUsed: 0,
    external: 0,
    arrayBuffers: 0,
  };
};
process.memoryUsage.rss = function rss() {
  return 0;
};

process.nextTick = function nextTick(callback) {
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be of type function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  native.nextTick(callback, Array.prototype.slice.call(arguments, 1));
};

function write(stream, fd) {
  return function writeToStream(chunk, encoding, callback) {
    native.writeSync(fd, String(chunk));
    const postponed =
      typeof encoding === "function"
        ? encoding
        : typeof callback === "function"
        ? callback
        : null;
    if (postponed !== null) {
      native.nextTick(postponed, []);
    }
    return true;
  };
}

process.stdout = {
  fd: 1,
  isTTY: false,
  write: write(process, 1),
  end: function end() {},
};
process.stderr = {
  fd: 2,
  isTTY: false,
  write: write(process, 2),
  end: function end() {},
};

/* stdin is wired to epoll by the stream/fs milestones; keep a compatible
 * placeholder so programs that reference it do not crash. */
process.stdin = {
  fd: 0,
  isTTY: false,
  readable: false,
  on: function on() {
    return this;
  },
  once: function once() {
    return this;
  },
  pause: function pause() {
    return this;
  },
  resume: function resume() {
    return this;
  },
  setEncoding: function setEncoding() {
    return this;
  },
  destroy: function destroy() {},
};

process.exit = function exit(code) {
  let exitCode =
    code === undefined ? process.exitCode || 0 : Number(code) || 0;
  exitCode = Math.trunc(exitCode);
  process.exitCode = exitCode;
  process.emit("exit", exitCode);
  native.exit(exitCode);
};

process.abort = function abort() {
  native.exit(134);
};

process.umask = function umask() {
  return 0;
};

process.emitWarning = function emitWarning(warning) {
  native.writeSync(2, "Warning: " + String(warning) + "\n");
};

Object.defineProperty(globalThis, "process", {
  value: process,
  writable: true,
  configurable: true,
  enumerable: false,
});

module.exports = process;
