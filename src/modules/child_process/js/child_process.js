// node:child_process — spawn-style child processes through Java Runtime.exec().
//
// Processes are created on the Java side (ChildProcessBridge) via JNI; reads,
// stdin writes and waits are asynchronous and use the general thread pool.
// fork() is not implementable on Android and reports ERR_METHOD_NOT_IMPLEMENTED.
"use strict";

const { EventEmitter } = require("node:events");
const { Readable, Writable } = require("node:stream");
const process = require("node:process");
const { Buffer } = require("node:buffer");
const native = globalThis.__jsrt_child_process;

function invalidArg(name, expected, actual) {
  const error = new TypeError(
    'The "' + name + '" argument must be of type ' + expected + ". Received " +
      (actual === null ? "null" : "type " + typeof actual)
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  return error;
}

function environmentArray(environment) {
  if (environment === undefined || environment === null) {
    return undefined;
  }
  if (Array.isArray(environment)) {
    return environment.map(String);
  }
  if (typeof environment === "object") {
    const entries = [];
    for (const key of Object.keys(environment)) {
      if (environment[key] === undefined) {
        continue;
      }
      entries.push(key + "=" + environment[key]);
    }
    return entries;
  }
  throw invalidArg("env", "object", environment);
}

function makeReadable() {
  let waiter = null;
  const stream = new Readable({
    read() {
      if (waiter !== null) {
        const resolve = waiter;
        waiter = null;
        resolve();
      }
    },
  });
  stream._waitReadable = function () {
    return new Promise(function (resolve) {
      waiter = resolve;
    });
  };
  return stream;
}

class ChildProcess extends EventEmitter {
  constructor(command, args, options) {
    super();
    this.spawnfile = command;
    this.spawnargs = args.slice();
    this.pid = undefined;
    this.exitCode = null;
    this.signalCode = null;
    this.killed = false;
    this.connected = false;
    this._handle = 0;
    this.stdout = makeReadable();
    this.stderr = makeReadable();
    this.stdin = new Writable({
      write: (chunk, encoding, callback) => {
        native.write(this._handle, Buffer.from(chunk)).then(
          () => callback(),
          (error) => callback(error)
        );
      },
    });
    this.stdin.on("finish", () => {
      if (this._handle) {
        native.closeStdin(this._handle);
      }
    });
    this.stdio = [this.stdin, this.stdout, this.stderr];
    this._start(command, args, options || {});
  }

  _start(command, args, options) {
    let commandLine = [String(command)].concat(args.map(String));
    if (options.shell) {
      const shell = typeof options.shell === "string" ? options.shell : "/bin/sh";
      const joined = commandLine.join(" ");
      commandLine = [shell, "-c", joined];
    }
    try {
      this._handle = native.spawn(
        commandLine,
        environmentArray(options.env),
        options.cwd === undefined ? undefined : String(options.cwd)
      );
    } catch (error) {
      process.nextTick(() => this.emit("error", error));
      return;
    }
    process.nextTick(() => this.emit("spawn"));
    if (options.ipc === true ||
        (Array.isArray(options.stdio) && options.stdio.indexOf("ipc") !== -1)) {
      this._startIpc();
    }
    if (options.signal !== undefined && options.signal !== null) {
      const signal = options.signal;
      const self = this;
      const onAbort = function () {
        if (self._exited) {
          return;
        }
        const error = new Error("The operation was aborted");
        error.name = "AbortError";
        error.code = "ABORT_ERR";
        self.kill("SIGTERM");
        self.emit("error", error);
      };
      this._abortSignal = signal;
      this._abortListener = onAbort;
      if (signal.aborted) {
        process.nextTick(onAbort);
      } else {
        signal.addEventListener("abort", onAbort, { once: true });
      }
    }
    this._pump(1, this.stdout);
    this._pump(2, this.stderr);
    // Exit detection uses the loop's epoll timers (no thread-pool blocking).
    this._exitTimer = setInterval(() => {
      if (!this._handle) {
        return;
      }
      const code = native.exitValue(this._handle);
      if (code !== -2147483648) {
        clearInterval(this._exitTimer);
        this._exitTimer = null;
        this.disconnect();
        this.exitCode = code;
        this._exited = true;
        if (this._abortSignal !== undefined) {
          this._abortSignal.removeEventListener("abort", this._abortListener);
          this._abortSignal = undefined;
        }
        this.emit("exit", code, null);
        this.emit("close", code, null);
      }
    }, 20);
  }

  async _pump(stream, readable) {
    try {
      for (;;) {
        const chunk = native.readAvailable(this._handle, stream, 65536);
        if (chunk === null) {
          readable.push(null);
          return;
        }
        if (chunk !== undefined && !readable.push(Buffer.from(chunk))) {
          await readable._waitReadable();
          continue;
        }
        if (chunk === undefined) {
          await new Promise((resolve) => setTimeout(resolve, 1));
        }
      }
    } catch (error) {
      if (readable.listenerCount("error") > 0) {
        readable.destroy(error);
      } else {
        readable.push(null);
      }
    }
  }

  kill(signal) {
    if (this._handle) {
      native.kill(this._handle);
      this.killed = true;
    }
    return true;
  }

  send(message, callback) {
    if (!this.connected || this._ipcHandle === undefined) {
      const error = new Error("IPC channel is closed");
      error.code = "ERR_IPC_DISCONNECTED";
      if (typeof callback === "function") {
        process.nextTick(callback, error);
        return false;
      }
      throw error;
    }
    const self = this;
    const ipc = this._ipcHandle;
    try {
      native.ipcSend(ipc, JSON.stringify(message));
    } catch (error) {
      if (typeof callback === "function") {
        process.nextTick(callback, error);
        return false;
      }
      throw error;
    }
    if (typeof callback === "function") {
      process.nextTick(callback, null);
    }
    return true;
  }

  disconnect() {
    if (this.connected && this._ipcHandle !== undefined) {
      native.ipcClose(this._ipcHandle);
      this._ipcHandle = undefined;
      this.connected = false;
      this.emit("disconnect");
    }
    return this;
  }

  _startIpc() {
    const self = this;
    this._ipcHandle = native.ipcCreate(function (text) {
      const line = String(text).trim();
      if (line === "") {
        return;
      }
      let message;
      try {
        message = JSON.parse(line);
      } catch (error) {
        self.emit("error", error);
        return;
      }
      self.emit("message", message);
    });
    this.connected = true;
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }
}

function spawn(command, args, options) {
  if (typeof command !== "string") {
    throw invalidArg("command", "string", command);
  }
  if (Array.isArray(args)) {
    options = options || {};
  } else if (args !== null && typeof args === "object") {
    options = args;
    args = [];
  } else {
    args = [];
    options = options || {};
  }
  if (!Array.isArray(args)) {
    throw invalidArg("args", "Array", args);
  }
  return new ChildProcess(command, args, options);
}

function collectChild(child, options, callback) {
  const maxBuffer = options.maxBuffer !== undefined ? Number(options.maxBuffer) : 1024 * 1024;
  const stdoutChunks = [];
  const stderrChunks = [];
  let stdoutLength = 0;
  let stderrLength = 0;
  let finished = false;
  function finish(error) {
    if (finished) {
      return;
    }
    finished = true;
    const stdout = Buffer.concat(stdoutChunks);
    const stderr = Buffer.concat(stderrChunks);
    callback(error || null, stdout, stderr);
  }
  child.stdout.on("data", (chunk) => {
    stdoutLength += chunk.length;
    if (stdoutLength > maxBuffer) {
      child.kill();
      finish(Object.assign(new Error("maxBuffer length exceeded"), { code: "ERR_CHILD_PROCESS_STDIO_MAXBUFFER" }));
      return;
    }
    stdoutChunks.push(chunk);
  });
  child.stderr.on("data", (chunk) => {
    stderrLength += chunk.length;
    if (stderrLength > maxBuffer) {
      child.kill();
      finish(Object.assign(new Error("maxBuffer length exceeded"), { code: "ERR_CHILD_PROCESS_STDIO_MAXBUFFER" }));
      return;
    }
    stderrChunks.push(chunk);
  });
  child.on("error", (error) => finish(error));
  child.on("close", (code, signal) => {
    if (code === 0) {
      finish(null);
      return;
    }
    const error = new Error(
      "Command failed: " + child.spawnfile + " " + child.spawnargs.slice(1).join(" ")
    );
    error.code = code;
    error.killed = child.killed;
    error.signal = signal;
    error.stdout = Buffer.concat(stdoutChunks);
    error.stderr = Buffer.concat(stderrChunks);
    finish(error);
  });
}

function exec(command, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    throw invalidArg("callback", "function", callback);
  }
  options = options || {};
  const child = spawn(command, [], { shell: true, cwd: options.cwd, env: options.env });
  collectChild(child, options, callback);
  return child;
}

function execFile(file, args, options, callback) {
  if (typeof args === "function") {
    callback = args;
    args = [];
    options = {};
  } else if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    throw invalidArg("callback", "function", callback);
  }
  const child = spawn(file, args || [], options || {});
  collectChild(child, options || {}, callback);
  return child;
}

function fork(modulePath, args, options) {
  if (!Array.isArray(args)) {
    options = args;
    args = [];
  }
  options = options || {};
  args = args || [];
  const execPath = options.execPath !== undefined
    ? String(options.execPath)
    : process.execPath;
  const execArgv = Array.isArray(options.execArgv) ? options.execArgv.map(String) : [];
  const spawnOptions = Object.assign({}, options);
  delete spawnOptions.execArgv;
  delete spawnOptions.execPath;
  if (Array.isArray(spawnOptions.stdio) && spawnOptions.stdio[3] === "ipc") {
    spawnOptions.ipc = true;
    spawnOptions.stdio = spawnOptions.stdio.slice(0, 3);
  } else if (spawnOptions.stdio === undefined) {
    spawnOptions.stdio = ["pipe", "pipe", "pipe"];
  }
  return spawn(execPath, execArgv.concat([String(modulePath)], args.map(String)),
               spawnOptions);
}

function environmentArray(environment) {
  if (environment === undefined || environment === null) {
    return undefined;
  }
  if (Array.isArray(environment)) {
    return environment.map(String);
  }
  return Object.keys(environment).map(function (name) {
    return name + "=" + String(environment[name]);
  });
}

function inputBuffer(input) {
  if (input === undefined || input === null) {
    return undefined;
  }
  const bytes = Buffer.isBuffer(input) ? input : Buffer.from(input);
  return bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
}

function spawnSync(command, args, options) {
  if (!Array.isArray(args)) {
    options = args || {};
    args = [];
  }
  options = options || {};
  const commandArray = [String(command)].concat(args.map(String));
  const result = native.runSync(
    commandArray,
    environmentArray(options.env),
    options.cwd !== undefined ? String(options.cwd) : undefined,
    inputBuffer(options.input)
  );
  const stdout = Buffer.from(result.stdoutBase64, "base64");
  const stderr = Buffer.from(result.stderrBase64, "base64");
  return {
    pid: 0,
    output: [null, stdout, stderr],
    stdout: stdout,
    stderr: stderr,
    status: result.status,
    signal: null,
    error: null,
  };
}

function syncError(command, result) {
  const error = new Error("Command failed: " + command);
  error.status = result.status;
  error.signal = null;
  error.stdout = result.stdout;
  error.stderr = result.stderr;
  return error;
}

function execSync(command, options) {
  options = options || {};
  const shell = options.shell !== undefined ? String(options.shell) : "/bin/sh";
  const result = spawnSync(shell, ["-c", String(command)], options);
  if (result.status !== 0 && options.ignoreErrors !== true) {
    throw syncError(command, result);
  }
  if (options.encoding !== undefined && options.encoding !== null) {
    return result.stdout.toString(options.encoding);
  }
  return result.stdout;
}

function execFileSync(file, args, options) {
  if (!Array.isArray(args)) {
    options = args || {};
    args = [];
  }
  options = options || {};
  const result = spawnSync(file, args, options);
  if (result.status !== 0 && options.ignoreErrors !== true) {
    throw syncError(String(file), result);
  }
  if (options.encoding !== undefined && options.encoding !== null) {
    return result.stdout.toString(options.encoding);
  }
  return result.stdout;
}

module.exports = {
  spawn: spawn,
  spawnSync: spawnSync,
  execSync: execSync,
  execFileSync: execFileSync,
  exec: exec,
  execFile: execFile,
  fork: fork,
  ChildProcess: ChildProcess,
};
