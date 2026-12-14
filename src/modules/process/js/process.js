// node:process — Node.js-compatible process object.
//
// Platform-specific behaviour (Android and POSIX hosts): stdout/stderr are
// written synchronously; stdin integration via epoll arrives with the stream
// modules; signals use a self-pipe (later). Everything is built from the
// __jsrt_process native primitives.
"use strict";

const EventEmitter = require("node:events");
const native = globalThis.__jsrt_process;
const runtimeVersion = native.versionString;
const version = "v" + runtimeVersion;
const NODE_VERSION = "22.0.0";

const SIGNAL_NUMBERS = {
  SIGHUP: 1,
  SIGINT: 2,
  SIGQUIT: 3,
  SIGTERM: 15,
  SIGUSR1: 10,
  SIGUSR2: 12,
};
const SIGNAL_NAMES = {};
for (const name of Object.keys(SIGNAL_NUMBERS)) {
  SIGNAL_NAMES[SIGNAL_NUMBERS[name]] = name;
}

let signalsStarted = false;

function isSignalName(name) {
  return typeof name === "string" && name.slice(0, 3) === "SIG";
}

function defaultSignal(name) {
  const codes = { SIGHUP: 129, SIGINT: 130, SIGQUIT: 131, SIGTERM: 143 };
  if (codes[name] !== undefined) {
    process.exit(codes[name]);
  }
}

function ensureSignals() {
  if (signalsStarted) {
    return;
  }
  signalsStarted = true;
  native.signalsStart(function (signum) {
    const name = SIGNAL_NAMES[signum] || "SIG" + signum;
    if (process.listenerCount(name) > 0) {
      process.emit(name, signum);
    } else {
      defaultSignal(name);
    }
  });
}

class Process extends EventEmitter {
  on(name, listener) {
    if (isSignalName(name)) {
      ensureSignals();
    }
    return super.on(name, listener);
  }

  addListener(name, listener) {
    return this.on(name, listener);
  }
}

const process = new Process();

process.title = "jsruntime";
process.name = "jsruntime";
process.platform = native.platform();
process.arch = native.arch();
process.pid = native.pid();
process.ppid = native.ppid();
process.env = native.env();
process.argv = ["jsruntime"];
process.execPath = "jsruntime";
process.argv0 = process.execPath;
process.version = "v" + NODE_VERSION;
process.versions = {
  node: NODE_VERSION,
  jsruntime: native.versionString,
  modules: "127",
  napi: "9",
  v8: "",
  uv: "",
  openssl: "",
};
process.release = { name: "node", version: process.version };
process.features = {
  inspector: false,
  debug: false,
  uv: false,
  ipv6: true,
  tls: true,
  cached_builtins: false,
  require_module: true,
  typescript: "strip",
};
process.exitCode = 0;

process.chdir = function chdir(directory) {
  native.chdir(String(directory));
};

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

process.cpuUsage = function cpuUsage(previous) {
  const usage = native.cpuUsage();
  if (previous !== undefined && previous !== null) {
    usage.user -= Number(previous.user) || 0;
    usage.system -= Number(previous.system) || 0;
  }
  return usage;
};

process.resourceUsage = function resourceUsage() {
  return native.resourceUsage();
};

process.uptime = function uptime() {
  return native.uptimeMs() / 1000;
};

process.getuid = function getuid() {
  return native.getuid();
};

process.geteuid = function geteuid() {
  return native.geteuid();
};

process.getgid = function getgid() {
  return native.getgid();
};

process.getegid = function getegid() {
  return native.getegid();
};

process.availableMemory = function availableMemory() {
  return native.availableMemory();
};

process.constrainedMemory = function constrainedMemory() {
  return native.constrainedMemory();
};

process.memoryUsage = function memoryUsage() {
  return native.memoryUsage();
};
process.memoryUsage.rss = function rss() {
  return native.memoryUsage().rss;
};

process.nextTick = function nextTick(callback) {
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be of type function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const args = Array.prototype.slice.call(arguments, 1);
  const asyncHooks = globalThis.__jsrt_async_hooks;
  if (!asyncHooks) {
    native.nextTick(callback, args);
    return;
  }
  const asyncId = asyncHooks.init("TickObject");
  native.nextTick(function tickCallback() {
    asyncHooks.before(asyncId);
    try {
      callback.apply(this, args);
    } finally {
      asyncHooks.after(asyncId);
      asyncHooks.destroy(asyncId);
    }
  }, []);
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
let stdinStream = null;
Object.defineProperty(process, "stdin", {
  configurable: true,
  enumerable: true,
  get: function () {
    if (stdinStream !== null) {
      return stdinStream;
    }
    const { Readable } = require("node:stream");
    let started = false;
    stdinStream = new Readable({
      read: function () {
        if (started) {
          return;
        }
        started = true;
        native.stdinStart(function (chunk) {
          if (chunk === null) {
            native.stdinStop();
            stdinStream.push(null);
            return;
          }
          stdinStream.push(Buffer.from(chunk));
        });
      },
      destroy: function (error, callback) {
        native.stdinStop();
        callback(error);
      },
    });
    stdinStream.fd = 0;
    stdinStream.isTTY = native.isTTY();
    return stdinStream;
  },
});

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

process.kill = function kill(pid, signal) {
  let number = 0;
  if (signal !== undefined) {
    if (typeof signal === "number") {
      number = signal;
    } else if (SIGNAL_NUMBERS[signal] !== undefined) {
      number = SIGNAL_NUMBERS[signal];
    } else {
      throw new TypeError("Unknown signal: " + signal);
    }
  }
  native.kill(Number(pid) || 0, number);
};

process.loadEnvFile = function loadEnvFile(path) {
  const fs = require("node:fs");
  const util = require("node:util");
  const target = path === undefined ? ".env" : String(path);
  const parsed = util.parseEnv(fs.readFileSync(target, "utf8"));
  for (const key of Object.keys(parsed)) {
    process.env[key] = parsed[key];
  }
};

process.execArgv = [];
process.title = "jsruntime";
process.allowedNodeEnvironmentFlags = new Set();

process.report = {
  getReport: function getReport() {
    return {
      reportVersion: 3,
      header: {
        reportType: "Diagnostic report",
        trigger: "getReport",
        processId: process.pid,
        cwd: process.cwd(),
        executablePath: process.execPath,
        version: process.version,
        nodeVersion: process.versions.node,
        platform: process.platform,
        arch: process.arch,
      },
      javascriptStack: (function () {
        const frames = [];
        try {
          throw new Error();
        } catch (error) {
          const lines = String(error.stack || "").split("\n");
          for (let i = 1; i < lines.length; i++) {
            const text = lines[i].trim();
            if (text.indexOf("at ") === 0) {
              frames.push({ functionName: text.slice(3).split(" (")[0],
                            fileName: "", lineNumber: 0, columnNumber: 0,
                            isNative: false, source: text });
            }
          }
        }
        return frames;
      })(),
      resourceUsage: process.resourceUsage(),
      memoryUsage: process.memoryUsage(),
      environmentVariables: Object.assign({}, process.env),
      uv: [],
      workers: [],
      networkInterfaces: require("node:os").networkInterfaces(),
    };
  },
  writeReport: function writeReport(filename) {
    const report = this.getReport();
    if (filename !== undefined && filename !== null) {
      require("node:fs").writeFileSync(String(filename), JSON.stringify(report, null, 2));
    }
    return String(filename === undefined || filename === null
      ? "report.json" : filename);
  },
  compact: false,
  destination: "",
  filename: "",
  reportOnFatalError: false,
  reportOnSignal: false,
  reportOnUncaughtException: false,
  signal: "SIGUSR2",
  exclEnv: "",
  exclNetwork: "",
};

process.getBuiltinModule = function getBuiltinModule(id) {
  const moduleBuiltin = require("node:module");
  const name = String(id);
  if (!moduleBuiltin.isBuiltin(name)) {
    return undefined;
  }
  return require(name);
};

process.getActiveResourcesInfo = function getActiveResourcesInfo() {
  return [];
};

process._getActiveHandles = function _getActiveHandles() {
  return [];
};

process._getActiveRequests = function _getActiveRequests() {
  return [];
};

process.umask = function umask(mask) {
  if (mask === undefined) {
    return native.umask();
  }
  return native.umask(Number(mask));
};

let captureCallback = null;
process.setUncaughtExceptionCaptureCallback = function setUncaughtExceptionCaptureCallback(callback) {
  if (callback !== null && callback !== undefined && typeof callback !== "function") {
    throw new TypeError("The callback must be a function or null");
  }
  captureCallback = typeof callback === "function" ? callback : null;
  return undefined;
};
process.hasUncaughtExceptionCaptureCallback = function hasUncaughtExceptionCaptureCallback() {
  return captureCallback !== null;
};
Object.defineProperty(process, "_uncaughtExceptionCapture", {
  configurable: true,
  enumerable: false,
  get: function () { return captureCallback; },
});

process.setSourceMapsEnabled = function setSourceMapsEnabled(enabled) {
  const mod = require("node:module");
  if (typeof mod.setSourceMapsEnabled === "function") {
    mod.setSourceMapsEnabled(enabled);
  }
  return undefined;
};

process.emitWarning = function emitWarning(warning, options) {
  let name = "Warning";
  let code;
  let detail;
  if (typeof options === "string") {
    name = options;
  } else if (options !== null && typeof options === "object") {
    if (options.type !== undefined) name = String(options.type);
    if (options.code !== undefined) code = String(options.code);
    if (options.detail !== undefined) detail = String(options.detail);
  }
  const error = warning instanceof Error ? warning : new Error(String(warning));
  error.name = name || error.name || "Warning";
  if (code !== undefined) {
    error.code = code;
  }
  if (detail !== undefined) {
    error.detail = detail;
  }
  if (process.listenerCount("warning") > 0) {
    process.emit("warning", error);
    return;
  }
  let text = "(" + error.name + ") " + error.message;
  if (code !== undefined) {
    text += " [" + code + "]";
  }
  native.writeSync(2, text + "\n");
};

Object.defineProperty(globalThis, "process", {
  value: process,
  writable: true,
  configurable: true,
  enumerable: false,
});

module.exports = process;
