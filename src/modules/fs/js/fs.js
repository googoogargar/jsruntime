// node:fs — POSIX file system API.
//
// Asynchronous operations run on the fs subproject's dedicated 8-thread I/O
// pool (never the general pool). This layer provides Node.js shapes: callback
// APIs, the promises namespace, encoding handling, Stats/Dirent and error
// mapping (errors come from the native layer with code/errno/syscall/path).
"use strict";

const { Buffer } = require("node:buffer");
const native = globalThis.__jsrt_fs;

const F_OK = 0;
const R_OK = 4;
const W_OK = 2;
const X_OK = 1;

const constants = {
  F_OK: F_OK,
  R_OK: R_OK,
  W_OK: W_OK,
  X_OK: X_OK,
  COPYFILE_EXCL: 1,
  COPYFILE_FICLONE: 2,
  COPYFILE_FICLONE_FORCE: 4,
  O_RDONLY: 0,
  O_WRONLY: 1,
  O_RDWR: 2,
  O_CREAT: 64,
  O_EXCL: 128,
  O_TRUNC: 512,
  O_APPEND: 1024,
};

function invalidArg(name, expected, actual) {
  const error = new TypeError(
    'The "' + name + '" argument must be of type ' + expected + ". Received " +
      (actual === null ? "null" : "type " + typeof actual)
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  return error;
}

function toPath(path) {
  if (typeof path === "string") {
    return path;
  }
  if (Buffer.isBuffer(path)) {
    return path.toString("utf8");
  }
  if (path instanceof Uint8Array) {
    return Buffer.from(path).toString("utf8");
  }
  if (path !== null && typeof path === "object" && typeof path.href === "string") {
    const { fileURLToPath } = require("node:url");
    return fileURLToPath(path);
  }
  throw invalidArg("path", "string, Buffer, or URL", path);
}

function toBuffer(data, encoding) {
  if (typeof data === "string") {
    return Buffer.from(data, encoding || "utf8");
  }
  if (Buffer.isBuffer(data)) {
    return data;
  }
  if (data instanceof Uint8Array) {
    return Buffer.from(data.buffer, data.byteOffset, data.byteLength);
  }
  throw invalidArg("data", "string or Buffer", data);
}

function normalizeOptions(options) {
  if (options === undefined || options === null) {
    return {};
  }
  if (typeof options === "string") {
    return { encoding: options };
  }
  if (typeof options === "object") {
    return options;
  }
  throw invalidArg("options", "string or object", options);
}

function abortError() {
  const error = new Error("The operation was aborted");
  error.name = "AbortError";
  error.code = "ABORT_ERR";
  return error;
}

function withAbort(promise, signal) {
  if (signal === undefined || signal === null) {
    return promise;
  }
  if (signal.aborted) {
    return Promise.reject(abortError());
  }
  return new Promise(function (resolve, reject) {
    let settled = false;
    function onAbort() {
      if (settled) {
        return;
      }
      settled = true;
      signal.removeEventListener("abort", onAbort);
      reject(abortError());
    }
    signal.addEventListener("abort", onAbort, { once: true });
    promise.then(
      function (value) {
        if (settled) {
          return;
        }
        settled = true;
        signal.removeEventListener("abort", onAbort);
        resolve(value);
      },
      function (error) {
        if (settled) {
          return;
        }
        settled = true;
        signal.removeEventListener("abort", onAbort);
        reject(error);
      }
    );
  });
}

function decodeBuffer(buffer, options) {
  const encoding = options.encoding;
  if (encoding === undefined || encoding === "buffer" || encoding === null) {
    return buffer;
  }
  return buffer.toString(encoding);
}

class Stats {
  constructor(raw) {
    Object.assign(this, raw);
  }
  get atime() { return new Date(this.atimeMs); }
  get mtime() { return new Date(this.mtimeMs); }
  get ctime() { return new Date(this.ctimeMs); }
  get birthtime() { return new Date(this.birthtimeMs); }
  isFile() {
    return (this.mode & 0o170000) === 0o100000;
  }
  isDirectory() {
    return (this.mode & 0o170000) === 0o040000;
  }
  isSymbolicLink() {
    return (this.mode & 0o170000) === 0o120000;
  }
  isFIFO() {
    return (this.mode & 0o170000) === 0o010000;
  }
  isSocket() {
    return (this.mode & 0o170000) === 0o140000;
  }
  isCharacterDevice() {
    return (this.mode & 0o170000) === 0o020000;
  }
  isBlockDevice() {
    return (this.mode & 0o170000) === 0o060000;
  }
}

class Dirent {
  constructor(raw) {
    this.name = raw.name;
    this.type = raw.type;
    this.parentPath = raw.parentPath !== undefined ? String(raw.parentPath) : "";
    this.path = this.parentPath;
  }
  isFile() {
    return this.type === 0;
  }
  isDirectory() {
    return this.type === 1;
  }
  isSymbolicLink() {
    return this.type === 2;
  }
  isFIFO() {
    return this.type === 3;
  }
  isSocket() {
    return this.type === 4;
  }
  isCharacterDevice() {
    return this.type === 5;
  }
  isBlockDevice() {
    return this.type === 6;
  }
}

function wrapStats(raw) {
  return raw instanceof Stats ? raw : new Stats(raw);
}

function readdirResult(entries, options, parentPath) {
  const withFileTypes = options.withFileTypes === true;
  const encoding = options.encoding;
  if (withFileTypes) {
    const directory = parentPath !== undefined ? String(parentPath) : "";
    return entries.map((entry) => {
      entry.parentPath = directory;
      return new Dirent(entry);
    });
  }
  if (encoding === "buffer") {
    return entries.map((entry) => Buffer.from(entry.name));
  }
  if (encoding !== undefined && encoding !== null && encoding !== "utf8" && encoding !== "utf-8") {
    return entries.map((entry) => Buffer.from(entry.name).toString(encoding));
  }
  return entries.map((entry) => entry.name);
}

function requireCallback(callback) {
  if (typeof callback !== "function") {
    throw invalidArg("cb", "function", callback);
  }
}

function reportAsyncError(error) {
  const proc = globalThis.process;
  if (proc !== undefined && proc !== null && typeof proc.emit === "function" &&
      typeof proc.listenerCount === "function" &&
      proc.listenerCount("uncaughtException") > 0) {
    proc.emit("uncaughtException", error);
    return;
  }
  const logger = globalThis.console;
  if (logger !== undefined && logger !== null && typeof logger.error === "function") {
    logger.error(error !== null && error !== undefined && error.stack
      ? error.stack : String(error));
  }
}

function invokeCallback(callback, args) {
  try {
    return callback.apply(null, args);
  } catch (error) {
    reportAsyncError(error);
    return undefined;
  }
}

function settle(promise, transform, callback) {
  const hooks = globalThis.__jsrt_async_hooks;
  const resource = hooks ? { hooks: hooks, id: hooks.init("FSREQ") } : null;
  promise.then(
    (value) => {
      let result;
      if (resource) {
        resource.hooks.before(resource.id);
      }
      try {
        result = transform(value);
      } catch (error) {
        if (resource) {
          resource.hooks.after(resource.id);
          resource.hooks.destroy(resource.id);
        }
        invokeCallback(callback, [error]);
        return;
      }
      try {
        invokeCallback(callback, [null, result]);
      } finally {
        if (resource) {
          resource.hooks.after(resource.id);
          resource.hooks.destroy(resource.id);
        }
      }
    },
    (error) => {
      if (resource) {
        resource.hooks.before(resource.id);
      }
      try {
        invokeCallback(callback, [error]);
      } finally {
        if (resource) {
          resource.hooks.after(resource.id);
          resource.hooks.destroy(resource.id);
        }
      }
    }
  );
}

/* ------------------------------------------------------------------------- */
/* readFile / writeFile / appendFile                                          */
/* ------------------------------------------------------------------------- */

function readFileSync(path, options) {
  const opts = normalizeOptions(options);
  const buffer = Buffer.from(native.readFileSync(toPath(path)));
  return decodeBuffer(buffer, opts);
}

function readFile(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  const promise = native.readFile(toPath(path));
  settle(promise, (value) => decodeBuffer(Buffer.from(value), opts), callback);
}

function writeFileSync(path, data, options) {
  const opts = normalizeOptions(options);
  const append = typeof opts.flag === "string" && opts.flag.indexOf("a") !== -1;
  native.writeFileSync(toPath(path), toBuffer(data, opts.encoding), append);
}

function writeFile(path, data, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  const append = typeof opts.flag === "string" && opts.flag.indexOf("a") !== -1;
  const promise = native.writeFile(toPath(path), toBuffer(data, opts.encoding), append);
  settle(promise, () => undefined, callback);
}

function appendFileSync(path, data, options) {
  const opts = normalizeOptions(options);
  writeFileSync(path, data, Object.assign({}, opts, { flag: "a" }));
}

function appendFile(path, data, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  const promise = native.writeFile(toPath(path), toBuffer(data, opts.encoding), true);
  settle(promise, () => undefined, callback);
}

/* ------------------------------------------------------------------------- */
/* stat / lstat / access / realpath                                           */
/* ------------------------------------------------------------------------- */

function statSync(path) {
  return wrapStats(native.statSync(toPath(path), false));
}

function lstatSync(path) {
  return wrapStats(native.statSync(toPath(path), true));
}

function stat(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.stat(toPath(path), false), wrapStats, callback);
}

function lstat(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.stat(toPath(path), true), wrapStats, callback);
}

function accessSync(path, mode) {
  native.accessSync(toPath(path), typeof mode === "number" ? mode : F_OK);
}

function access(path, mode, callback) {
  if (typeof mode === "function") {
    callback = mode;
    mode = F_OK;
  }
  requireCallback(callback);
  settle(native.access(toPath(path), typeof mode === "number" ? mode : F_OK), () => undefined, callback);
}

function existsSync(path) {
  try {
    native.accessSync(toPath(path), F_OK);
    return true;
  } catch (ignored) {
    return false;
  }
}

function realpathSync(path) {
  return native.realpathSync(toPath(path));
}

realpathSync.native = function realpathNative(path, options) {
  return realpathSync(path);
};

function realpath(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.realpath(toPath(path)), (value) => value, callback);
}

realpath.native = function realpathNative(path, options, callback) {
  return realpath(path, options, callback);
};

/* ------------------------------------------------------------------------- */
/* mkdir / readdir / unlink / rename                                          */
/* ------------------------------------------------------------------------- */

function mkdirSync(path, options) {
  const opts = normalizeOptions(options);
  native.mkdirSync(toPath(path), opts.recursive === true);
}

function mkdir(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  settle(native.mkdir(toPath(path), opts.recursive === true), () => undefined, callback);
}

function readdirRecursiveSync(root, relative, opts) {
  const path = require("node:path");
  const directory = relative === "" ? root : path.join(root, relative);
  const entries = native.readdirSync(directory) || [];
  const result = [];
  for (const entry of entries) {
    const childRelative = relative === ""
      ? entry.name
      : path.join(relative, entry.name);
    if (opts.withFileTypes === true) {
      const dirent = new Dirent(Object.assign({}, entry, {
        parentPath: relative === "" ? root : path.join(root, relative),
      }));
      dirent.name = childRelative;
      result.push(dirent);
    } else {
      result.push(childRelative);
    }
    if (entry.type === 1) {
      for (const nested of readdirRecursiveSync(root, childRelative, opts)) {
        result.push(nested);
      }
    }
  }
  return result;
}

function readdirSync(path, options) {
  const opts = normalizeOptions(options);
  if (opts.recursive === true) {
    return readdirRecursiveSync(toPath(path), "", opts);
  }
  return readdirResult(native.readdirSync(toPath(path)), opts, toPath(path));
}

function readdir(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  if (opts.recursive === true) {
    settle(Promise.resolve().then(() => readdirRecursiveSync(toPath(path), "", opts)),
           (value) => value, callback);
    return;
  }
  settle(native.readdir(toPath(path)),
         (value) => readdirResult(value, opts, toPath(path)), callback);
}

class Dir {
  constructor(entries, path) {
    this.path = path;
    this._entries = entries;
    this._index = 0;
    this._closed = false;
  }

  readSync() {
    if (this._closed || this._index >= this._entries.length) {
      return null;
    }
    return this._entries[this._index++];
  }

  async read() {
    return this.readSync();
  }

  closeSync() {
    this._closed = true;
  }

  async close() {
    this.closeSync();
  }

  [Symbol.asyncDispose]() {
    return this.close();
  }

  [Symbol.asyncIterator]() {
    const directory = this;
    return {
      next: async function () {
        const entry = directory.readSync();
        if (entry === null) {
          return { value: undefined, done: true };
        }
        return { value: entry, done: false };
      },
      [Symbol.asyncIterator]: function () {
        return this;
      },
    };
  }
}

function opendirSync(path, options) {
  const resolved = toPath(path);
  const entries = readdirResult(native.readdirSync(resolved),
                                { withFileTypes: true }, resolved);
  return new Dir(entries, resolved);
}

function opendir(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const resolved = toPath(path);
  settle(native.readdir(resolved),
         (value) => new Dir(readdirResult(value, { withFileTypes: true }, resolved),
                            resolved),
         callback);
}

function unlinkSync(path) {
  native.unlinkSync(toPath(path));
}

function rmdirSync(path, options) {
  const opts = normalizeOptions(options);
  if (opts.recursive === true) {
    rmSync(path, { recursive: true, force: true });
    return;
  }
  native.rmdirSync(toPath(path));
}

function rmdir(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  if (opts.recursive === true) {
    rm(path, { recursive: true, force: true }, callback);
    return;
  }
  const promise = native.rmdir(toPath(path));
  settle(promise, () => undefined, callback);
}

function rmSync(path, options) {
  const opts = normalizeOptions(options);
  native.rmSync(toPath(path), opts.recursive === true, opts.force === true);
}

function rm(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  const opts = normalizeOptions(options);
  const promise = native.rm(toPath(path), opts.recursive === true,
                            opts.force === true);
  settle(promise, () => undefined, callback);
}

function unlink(path, callback) {
  requireCallback(callback);
  settle(native.unlink(toPath(path)), () => undefined, callback);
}

function renameSync(oldPath, newPath) {
  native.renameSync(toPath(oldPath), toPath(newPath));
}

function rename(oldPath, newPath, callback) {
  requireCallback(callback);
  settle(native.rename(toPath(oldPath), toPath(newPath)), () => undefined, callback);
}

/* ------------------------------------------------------------------------- */
/* Promises API                                                               */
/* ------------------------------------------------------------------------- */

const promises = {
  readv: function (fd, buffers, position) {
    return new Promise((resolve, reject) => {
      readv(fd, buffers, position, (error, result) => {
        if (error) reject(error); else resolve(result);
      });
    });
  },
  writev: function (fd, buffers, position) {
    return new Promise((resolve, reject) => {
      writev(fd, buffers, position, (error, result) => {
        if (error) reject(error); else resolve(result);
      });
    });
  },
  glob: async function* globPromise(pattern, options) {
    const matches = await globAsync(pattern, options);
    for (const match of matches) {
      yield match;
    }
  },
  readFile: async function readFile(path, options) {
    const opts = normalizeOptions(options);
    const result = await withAbort(native.readFile(toPath(path)), opts.signal);
    return decodeBuffer(Buffer.from(result), opts);
  },
  writeFile: async function writeFile(path, data, options) {
    const opts = normalizeOptions(options);
    const append = typeof opts.flag === "string" && opts.flag.indexOf("a") !== -1;
    await withAbort(native.writeFile(toPath(path), toBuffer(data, opts.encoding),
                                     append), opts.signal);
  },
  appendFile: async function appendFile(path, data, options) {
    const opts = normalizeOptions(options);
    await withAbort(native.writeFile(toPath(path), toBuffer(data, opts.encoding),
                                     true), opts.signal);
  },
  stat: async function stat(path) {
    return wrapStats(await native.stat(toPath(path), false));
  },
  lstat: async function lstat(path) {
    return wrapStats(await native.stat(toPath(path), true));
  },
  mkdir: async function mkdir(path, options) {
    const opts = normalizeOptions(options);
    await native.mkdir(toPath(path), opts.recursive === true);
  },
  readdir: async function readdir(path, options) {
    const opts = normalizeOptions(options);
    if (opts.recursive === true) {
      return readdirRecursiveSync(toPath(path), "", opts);
    }
    return readdirResult(await native.readdir(toPath(path)), opts, toPath(path));
  },
  unlink: async function unlink(path) {
    await native.unlink(toPath(path));
  },
  rm: async function rmPromise(path, options) {
    const opts = normalizeOptions(options);
    await native.rm(toPath(path), opts.recursive === true,
                    opts.force === true);
  },
  rmdir: async function rmdirPromise(path, options) {
    const opts = normalizeOptions(options);
    if (opts.recursive === true) {
      await native.rm(toPath(path), true, true);
      return;
    }
    await native.rmdir(toPath(path));
  },
  rename: async function rename(oldPath, newPath) {
    await native.rename(toPath(oldPath), toPath(newPath));
  },
  access: async function access(path, mode) {
    await native.access(toPath(path), typeof mode === "number" ? mode : F_OK);
  },
  realpath: async function realpath(path) {
    return native.realpath(toPath(path));
  },
};



/* ------------------------------------------------------------------------- */
/* File descriptors                                                          */
/* ------------------------------------------------------------------------- */

const FLAG_MAP = {
  r: constants.O_RDONLY,
  "r+": constants.O_RDWR,
  rs: constants.O_RDONLY,
  w: constants.O_WRONLY | constants.O_CREAT | constants.O_TRUNC,
  wx: constants.O_WRONLY | constants.O_CREAT | constants.O_TRUNC | constants.O_EXCL,
  "w+": constants.O_RDWR | constants.O_CREAT | constants.O_TRUNC,
  a: constants.O_WRONLY | constants.O_CREAT | constants.O_APPEND,
  ax: constants.O_WRONLY | constants.O_CREAT | constants.O_APPEND | constants.O_EXCL,
  "a+": constants.O_RDWR | constants.O_CREAT | constants.O_APPEND,
};

function toFlags(flags) {
  if (flags === undefined || flags === null) {
    return constants.O_RDONLY;
  }
  if (typeof flags === "number") {
    return flags;
  }
  const mapped = FLAG_MAP[String(flags)];
  if (mapped === undefined) {
    throw new TypeError('Unknown file open flag: ' + flags);
  }
  return mapped;
}

function openSync(path, flags, mode) {
  return native.openSync(toPath(path), toFlags(flags), mode === undefined ? 0o666 : mode);
}


function readv(fd, buffers, position, callback) {
  if (typeof position === "function") {
    callback = position;
    position = null;
  }
  if (!Array.isArray(buffers)) {
    const error = new TypeError("buffers must be an array");
    error.code = "ERR_INVALID_ARG_TYPE";
    if (typeof callback === "function") {
      process.nextTick(callback, error, { bytesRead: 0, buffers: buffers });
      return;
    }
    throw error;
  }
  const total = buffers.reduce(function (sum, buffer) {
    return sum + (buffer.byteLength !== undefined ? buffer.byteLength : 0);
  }, 0);
  const combined = Buffer.alloc(total);
  settle(native.read(fd, combined, 0, total,
                     position === undefined ? null : position),
    function (bytesRead) {
      let offset = 0;
      for (const buffer of buffers) {
        if (offset >= bytesRead) {
          break;
        }
        const length = Math.min(buffer.byteLength || 0, bytesRead - offset);
        combined.copy(buffer, 0, offset, offset + length);
        offset += buffer.byteLength || 0;
      }
      return { bytesRead: bytesRead, buffers: buffers };
    }, callback);
}

function writev(fd, buffers, position, callback) {
  if (typeof position === "function") {
    callback = position;
    position = null;
  }
  if (!Array.isArray(buffers)) {
    const error = new TypeError("buffers must be an array");
    error.code = "ERR_INVALID_ARG_TYPE";
    if (typeof callback === "function") {
      process.nextTick(callback, error, { bytesWritten: 0, buffers: buffers });
      return;
    }
    throw error;
  }
  const combined = Buffer.concat(buffers.map(function (buffer) {
    return Buffer.isBuffer(buffer) ? buffer : Buffer.from(buffer);
  }));
  settle(native.write(fd, combined, 0, combined.length,
                      position === undefined ? null : position),
    function (bytesWritten) {
      return { bytesWritten: bytesWritten, buffers: buffers };
    }, callback);
}

function open(path, flags, mode, callback) {
  if (typeof flags === "function") {
    callback = flags;
    flags = undefined;
    mode = undefined;
  } else if (typeof mode === "function") {
    callback = mode;
    mode = undefined;
  }
  requireCallback(callback);
  settle(
    native.open(toPath(path), toFlags(flags), mode === undefined ? 0o666 : mode),
    (fd) => fd,
    callback
  );
}

function closeSync(fd) {
  native.closeSync(fd);
}

function close(fd, callback) {
  requireCallback(callback);
  settle(native.close(fd), () => undefined, callback);
}

function readSync(fd, buffer, offset, length, position) {
  return native.readSync(
    fd,
    buffer,
    offset === undefined ? 0 : offset,
    length === undefined ? buffer.length - (offset || 0) : length,
    position === undefined ? null : position
  );
}

function read(fd, buffer, offset, length, position, callback) {
  if (typeof offset === "function") {
    callback = offset;
    offset = 0;
    length = buffer.length;
    position = null;
  } else if (typeof length === "function") {
    callback = length;
    length = buffer.length - offset;
    position = null;
  } else if (typeof position === "function") {
    callback = position;
    position = null;
  }
  requireCallback(callback);
  const start = offset === undefined ? 0 : offset;
  const count = length === undefined ? buffer.length - start : length;
  settle(
    native.read(fd, buffer, start, count, position === undefined ? null : position),
    (bytesRead) => bytesRead,
    callback
  );
}

function writeSync(fd, buffer, offset, length, position) {
  const data = typeof buffer === "string" ? Buffer.from(buffer) : buffer;
  if (typeof buffer === "string") {
    return native.writeSync(fd, data, 0, data.length, offset === undefined ? null : offset);
  }
  return native.writeSync(
    fd,
    data,
    offset === undefined ? 0 : offset,
    length === undefined ? data.length - (offset || 0) : length,
    position === undefined ? null : position
  );
}

function write(fd, buffer, offset, length, position, callback) {
  if (typeof offset === "function") {
    callback = offset;
    offset = 0;
    length = buffer.length;
    position = null;
  } else if (typeof length === "function") {
    callback = length;
    length = buffer.length - offset;
    position = null;
  } else if (typeof position === "function") {
    callback = position;
    position = null;
  }
  requireCallback(callback);
  const data = typeof buffer === "string" ? Buffer.from(buffer) : buffer;
  const start = typeof buffer === "string" ? 0 : offset === undefined ? 0 : offset;
  const count = typeof buffer === "string" ? data.length : length === undefined ? data.length - start : length;
  const positionValue = typeof buffer === "string" ? (offset === undefined ? null : offset) : position === undefined ? null : position;
  settle(native.write(fd, data, start, count, positionValue), (written) => written, callback);
}

function fstatSync(fd) {
  return wrapStats(native.fstatSync(fd));
}

function fstat(fd, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.fstat(fd), wrapStats, callback);
}

function fsyncSync(fd) {
  native.fsyncSync(fd);
}

function fsync(fd, callback) {
  requireCallback(callback);
  settle(native.fsync(fd), () => undefined, callback);
}

/* ------------------------------------------------------------------------- */
/* copyFile / chmod / truncate / mkdtemp                                     */
/* ------------------------------------------------------------------------- */

function copyFileSync(source, destination, mode) {
  native.copyFileSync(toPath(source), toPath(destination), mode === undefined ? 0 : mode);
}

function copyFile(source, destination, mode, callback) {
  if (typeof mode === "function") {
    callback = mode;
    mode = 0;
  }
  requireCallback(callback);
  settle(native.copyFile(toPath(source), toPath(destination), mode === undefined ? 0 : mode), () => undefined, callback);
}

async function openAsBlob(path, options) {
  options = options || {};
  const data = await promises.readFile(toPath(path));
  const BlobConstructor = typeof globalThis.Blob === "function"
    ? globalThis.Blob
    : require("node:global").Blob;
  return new BlobConstructor([data], {
    type: options.type !== undefined ? String(options.type) : "",
  });
}

function globMatcher(patterns, dot) {
  const minimatch = require("node:minimatch").minimatch;
  const list = Array.isArray(patterns) ? patterns.map(String) : [String(patterns)];
  return function (relative) {
    for (const pattern of list) {
      if (minimatch(relative, pattern, { dot: dot === true })) {
        return true;
      }
    }
    return false;
  };
}

function globExcluded(exclude, relative) {
  if (exclude === undefined || exclude === null) {
    return false;
  }
  if (typeof exclude === "function") {
    return exclude(relative) === true;
  }
  const patterns = Array.isArray(exclude) ? exclude : [exclude];
  const minimatch = require("node:minimatch").minimatch;
  for (const pattern of patterns) {
    if (minimatch(relative, String(pattern), { dot: true })) {
      return true;
    }
  }
  return false;
}

function globResult(relative, entry, withFileTypes) {
  if (!withFileTypes) {
    return relative;
  }
  const type = entry.isDirectory() ? 1 : entry.isFile() ? 0
    : entry.isSymbolicLink() ? 2 : 3;
  const dirent = new Dirent({ name: entry.name, type: type });
  dirent.parentPath = require("node:path").dirname(relative);
  dirent.path = dirent.parentPath;
  return dirent;
}

function globWalkSync(root, relative, matches, excluded, out, withFileTypes) {
  const directory = relative === "" ? root : require("node:path").join(root, relative);
  let entries;
  try {
    entries = readdirSync(directory, { withFileTypes: true });
  } catch (error) {
    return;
  }
  for (const entry of entries) {
    const entryRelative = relative === "" ? entry.name
      : relative + "/" + entry.name;
    const full = require("node:path").join(directory, entry.name);
    if (!excluded(entryRelative) && matches(entryRelative)) {
      out.push(globResult(entryRelative, entry, withFileTypes));
    }
    if (entry.isDirectory()) {
      globWalkSync(root, entryRelative, matches, excluded, out, withFileTypes);
    }
  }
}

function globSync(pattern, options) {
  options = options || {};
  const cwd = options.cwd !== undefined ? toPath(options.cwd) : process.cwd();
  const matches = globMatcher(pattern, options.dot);
  const excluded = (relative) => globExcluded(options.exclude, relative);
  const out = [];
  globWalkSync(cwd, "", matches, excluded, out, options.withFileTypes === true);
  return out;
}

async function globWalkAsync(root, relative, matches, excluded, out, withFileTypes) {
  const directory = relative === "" ? root : require("node:path").join(root, relative);
  let entries;
  try {
    entries = await promises.readdir(directory, { withFileTypes: true });
  } catch (error) {
    return;
  }
  for (const entry of entries) {
    const entryRelative = relative === "" ? entry.name
      : relative + "/" + entry.name;
    if (!excluded(entryRelative) && matches(entryRelative)) {
      out.push(globResult(entryRelative, entry, withFileTypes));
    }
    if (entry.isDirectory()) {
      await globWalkAsync(root, entryRelative, matches, excluded, out,
                          withFileTypes);
    }
  }
}

async function globAsync(pattern, options) {
  options = options || {};
  const cwd = options.cwd !== undefined ? toPath(options.cwd) : process.cwd();
  const matches = globMatcher(pattern, options.dot);
  const excluded = (relative) => globExcluded(options.exclude, relative);
  const out = [];
  await globWalkAsync(cwd, "", matches, excluded, out,
                      options.withFileTypes === true);
  return out;
}

function glob(pattern, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  globAsync(pattern, options).then(
    (matches) => callback(null, matches),
    (error) => callback(error)
  );
}

function cpOptions(options) {
  options = options || {};
  if (options.recursive !== true) {
    const error = new TypeError('The "options.recursive" property must be true');
    error.code = "ERR_INVALID_ARG_VALUE";
    throw error;
  }
  return {
    recursive: true,
    force: options.force !== false,
    errorOnExist: options.errorOnExist === true,
    dereference: options.dereference !== false,
    filter: typeof options.filter === "function" ? options.filter : null,
  };
}

function cpEntrySync(source, destination, options) {
  if (options.filter !== null && options.filter(source, destination) === false) {
    return;
  }
  const stats = options.dereference ? statSync(source) : lstatSync(source);
  if (stats.isDirectory()) {
    mkdirSync(destination, { recursive: true });
    for (const entry of readdirSync(source, { withFileTypes: true })) {
      cpEntrySync(require("node:path").join(source, entry.name),
                  require("node:path").join(destination, entry.name), options);
    }
    return;
  }
  if (stats.isSymbolicLink() && !options.dereference) {
    const target = readlinkSync(source);
    try {
      symlinkSync(target, destination);
    } catch (error) {
      if (options.errorOnExist) {
        throw error;
      }
    }
    return;
  }
  copyFileSync(source, destination,
               options.force ? 0 : constants.COPYFILE_EXCL);
}

function cpSync(source, destination, options) {
  cpEntrySync(toPath(source), toPath(destination), cpOptions(options));
}

async function cpEntryAsync(source, destination, options) {
  if (options.filter !== null &&
      (await options.filter(source, destination)) === false) {
    return;
  }
  const stats = options.dereference ? await promises.stat(source)
                                     : await promises.lstat(source);
  if (stats.isDirectory()) {
    await promises.mkdir(destination, { recursive: true });
    const entries = await promises.readdir(source, { withFileTypes: true });
    for (const entry of entries) {
      await cpEntryAsync(require("node:path").join(source, entry.name),
                         require("node:path").join(destination, entry.name),
                         options);
    }
    return;
  }
  if (stats.isSymbolicLink() && !options.dereference) {
    const target = await promises.readlink(source);
    try {
      await promises.symlink(target, destination);
    } catch (error) {
      if (options.errorOnExist) {
        throw error;
      }
    }
    return;
  }
  await promises.copyFile(source, destination,
                          options.force ? 0 : constants.COPYFILE_EXCL);
}

async function cpAsync(source, destination, options) {
  await cpEntryAsync(toPath(source), toPath(destination), cpOptions(options));
}

function cp(source, destination, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  cpAsync(source, destination, options).then(
    () => callback(null),
    (error) => callback(error)
  );
}

function chmodSync(path, mode) {
  native.chmodSync(toPath(path), mode);
}

function chmod(path, mode, callback) {
  requireCallback(callback);
  settle(native.chmod(toPath(path), mode), () => undefined, callback);
}

function truncateSync(path, length) {
  native.truncateSync(toPath(path), length === undefined ? 0 : length);
}

function truncate(path, length, callback) {
  if (typeof length === "function") {
    callback = length;
    length = 0;
  }
  requireCallback(callback);
  settle(native.truncate(toPath(path), length === undefined ? 0 : length), () => undefined, callback);
}

function mkdtempSync(prefix) {
  return native.mkdtempSync(toPath(prefix));
}

function mkdtemp(prefix, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.mkdtemp(toPath(prefix)), (value) => value, callback);
}

/* ------------------------------------------------------------------------- */
/* FileHandle (promises API)                                                 */
/* ------------------------------------------------------------------------- */

class FileHandle {
  constructor(fd, path) {
    this.fd = fd;
    this.path = path === undefined ? "" : String(path);
    this._closed = false;
  }

  async read(buffer, offset, length, position) {
    const start = offset === undefined ? 0 : offset;
    const count = length === undefined ? buffer.length - start : length;
    return native.read(this.fd, buffer, start, count, position === undefined ? null : position);
  }

  async write(buffer, offset, length, position) {
    const data = typeof buffer === "string" ? Buffer.from(buffer) : buffer;
    const start = offset === undefined ? 0 : offset;
    const count = length === undefined ? data.length - start : length;
    return native.write(this.fd, data, start, count, position === undefined ? null : position);
  }

  async readv(buffers, position) {
    if (!Array.isArray(buffers)) {
      throw invalidArg("buffers", "ArrayBufferView[]", buffers);
    }
    let total = 0;
    let offset = position === undefined ? null : position;
    for (const buffer of buffers) {
      const bytes = await native.read(this.fd, buffer, 0, buffer.length,
                                      offset === null ? null : offset + total);
      total += bytes;
      if (bytes < buffer.length) {
        break;
      }
    }
    return { bytesRead: total, buffers: buffers };
  }

  async writev(buffers, position) {
    if (!Array.isArray(buffers)) {
      throw invalidArg("buffers", "ArrayBufferView[]", buffers);
    }
    let total = 0;
    for (const buffer of buffers) {
      const data = Buffer.isBuffer(buffer) ? buffer : Buffer.from(buffer);
      const bytes = await native.write(this.fd, data, 0, data.length,
                                       position === undefined ? null : position + total);
      total += bytes;
    }
    return { bytesWritten: total, buffers: buffers };
  }

  async stat() {
    return wrapStats(await native.fstat(this.fd));
  }

  async readFile(options) {
    const opts = normalizeOptions(options);
    const chunks = [];
    const buffer = Buffer.alloc(64 * 1024);
    for (;;) {
      const bytes = await native.read(this.fd, buffer, 0, buffer.length, null);
      if (bytes === 0) {
        break;
      }
      chunks.push(Buffer.from(buffer.subarray(0, bytes)));
    }
    return decodeBuffer(Buffer.concat(chunks), opts);
  }

  async writeFile(data, options) {
    const opts = normalizeOptions(options);
    const buffer = toBuffer(data, opts.encoding);
    let offset = 0;
    while (offset < buffer.length) {
      const written = await native.write(this.fd, buffer, offset, buffer.length - offset, null);
      if (!written) {
        throw new Error("unable to write to the FileHandle");
      }
      offset += written;
    }
  }

  async appendFile(data, options) {
    await this.writeFile(data, options);
  }

  async truncate(length) {
    await native.ftruncate(this.fd, length === undefined ? 0 : length);
  }

  async chmod(mode) {
    await native.fchmod(this.fd, Number(mode));
  }

  async chown(uid, gid) {
    await native.fchown(this.fd, Number(uid), Number(gid));
  }

  async utimes(atime, mtime) {
    await native.futimes(this.fd, timeSeconds(atime), timeSeconds(mtime));
  }

  async sync() {
    await native.fsync(this.fd);
  }

  async *readLines(options) {
    const opts = Object.assign({}, normalizeOptions(options), {
      encoding: "utf8",
    });
    const text = await this.readFile(opts);
    const lines = String(text).split(/\r?\n/);
    if (lines.length > 0 && lines[lines.length - 1] === "") {
      lines.pop();
    }
    for (const line of lines) {
      yield line;
    }
  }

  readableWebStream(options) {
    const stream = require("node:stream");
    return stream.Readable.toWeb(this.createReadStream(options));
  }

  createReadStream(options) {
    return createReadStream(this.path, Object.assign({}, options, {
      fd: this.fd,
      autoClose: false,
    }));
  }

  createWriteStream(options) {
    return createWriteStream(this.path, Object.assign({}, options, {
      fd: this.fd,
      autoClose: false,
    }));
  }

  async fsync() {
    await native.fsync(this.fd);
  }

  async close() {
    if (!this._closed) {
      this._closed = true;
      await native.close(this.fd);
    }
  }

  [Symbol.asyncDispose]() {
    return this.close();
  }
}

promises.opendir = async function opendir(path, options) {
  const resolved = toPath(path);
  const entries = await native.readdir(resolved);
  return new Dir(readdirResult(entries, { withFileTypes: true }, resolved),
                 resolved);
};

promises.open = async function open(path, flags, mode) {
  const resolved = toPath(path);
  const fd = await native.open(resolved, toFlags(flags), mode === undefined ? 0o666 : mode);
  return new FileHandle(fd, resolved);
};
promises.fsync = async function fsync(fd) {
  await native.fsync(fd);
};
promises.close = async function close(fd) {
  await native.close(fd);
};
promises.cp = cpAsync;
promises.watch = async function* watchPromise(filename, options) {
  const watcher = watch(filename, options);
  const queue = [];
  let pending = null;
  function enqueue(eventType, name) {
    const value = {
      eventType: eventType,
      filename: name === undefined || name === null ? null : String(name),
    };
    if (pending !== null) {
      const resolve = pending;
      pending = null;
      resolve(value);
    } else {
      queue.push(value);
    }
  }
  watcher.on("change", enqueue);
  watcher.on("rename", enqueue);
  try {
    for (;;) {
      if (queue.length > 0) {
        yield queue.shift();
      } else {
        yield await new Promise(function (resolve) {
          pending = resolve;
        });
      }
    }
  } finally {
    watcher.close();
  }
};

promises.copyFile = async function copyFile(source, destination, mode) {
  await native.copyFile(toPath(source), toPath(destination), mode === undefined ? 0 : mode);
};
promises.chmod = async function chmod(path, mode) {
  await native.chmod(toPath(path), mode);
};
promises.truncate = async function truncate(path, length) {
  await native.truncate(toPath(path), length === undefined ? 0 : length);
};
promises.mkdtemp = async function mkdtemp(prefix) {
  return native.mkdtemp(toPath(prefix));
};


/* ------------------------------------------------------------------------- */
/* Streams and watchers (node:stream loaded lazily)                          */
/* ------------------------------------------------------------------------- */

const { Readable: StreamReadable, Writable: StreamWritable } = require("node:stream");
class ReadStreamBase extends StreamReadable {}
class WriteStreamBase extends StreamWritable {}

function createReadStream(path, options) {
  options = options || {};
  class ReadStream extends ReadStreamBase {
    constructor() {
      super({ highWaterMark: options.highWaterMark || 64 * 1024 });
      this.path = toPath(path);
      this.fd = options.fd !== undefined && options.fd !== null ? options.fd : null;
      this.start = options.start !== undefined ? Number(options.start) : 0;
      this.end = options.end !== undefined ? Number(options.end) : Infinity;
      this.bytesRead = 0;
      this.autoClose = options.autoClose !== false;
      this._opened = false;
      this._reading = false;
      this._closed = false;
      process.nextTick(() => this._openStream());
    }

    _openStream() {
      try {
        if (this.fd === null) {
          this.fd = openSync(this.path, options.flags || "r", options.mode);
        }
        this._opened = true;
        if (options.encoding !== undefined && options.encoding !== null) {
          this.setEncoding(options.encoding);
        }
        this.emit("open", this.fd);
        this.emit("ready");
        this.read(0);
      } catch (error) {
        this.destroy(error);
      }
    }

    _read() {
      if (!this._opened || this._reading || this._closed) {
        return;
      }
      let want = this._readableState.highWaterMark;
      if (this.end !== Infinity) {
        want = Math.min(want, this.end - this.start + 1 - this.bytesRead);
      }
      if (want <= 0) {
        this._finishStream();
        return;
      }
      this._reading = true;
      const buffer = Buffer.alloc(want);
      native
        .read(this.fd, buffer, 0, want, this.start + this.bytesRead)
        .then(
          (bytesRead) => {
            this._reading = false;
            if (bytesRead === 0) {
              this._finishStream();
              return;
            }
            this.bytesRead += bytesRead;
            this.push(buffer.subarray(0, bytesRead));
            if (this.end !== Infinity && this.bytesRead >= this.end - this.start + 1) {
              this._finishStream();
            }
          },
          (error) => this.destroy(error)
        );
    }

    _finishStream() {
      if (this._closed) {
        return;
      }
      this.push(null);
      if (this.autoClose) {
        this._closeStream();
      }
    }

    _closeStream() {
      if (this._closed) {
        return;
      }
      this._closed = true;
      if (this.fd !== null && this.autoClose) {
        try {
          closeSync(this.fd);
        } catch (ignored) {
          /* already closed */
        }
        this.fd = null;
      }
      this.emit("close");
    }

    destroy(error) {
      this._closeStream();
      super.destroy(error);
      return this;
    }
  }
  return new ReadStream();
}

function createWriteStream(path, options) {
  options = options || {};
  class WriteStream extends WriteStreamBase {
    constructor() {
      super({ highWaterMark: options.highWaterMark || 64 * 1024 });
      this.path = toPath(path);
      this.fd = options.fd !== undefined && options.fd !== null ? options.fd : null;
      this.autoClose = options.autoClose !== false;
      this.bytesWritten = 0;
      this._opened = false;
      this._closed = false;
      process.nextTick(() => this._openStream());
    }

    _openStream() {
      try {
        if (this.fd === null) {
          this.fd = openSync(
            this.path,
            options.flags || "w",
            options.mode === undefined ? 0o666 : options.mode
          );
        }
        this._opened = true;
        this.emit("open", this.fd);
        this.emit("ready");
      } catch (error) {
        this.destroy(error);
      }
    }

    _write(chunk, encoding, callback) {
      if (!this._opened) {
        this.once("ready", () => this._write(chunk, encoding, callback));
        return;
      }
      const buffer = Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk, encoding);
      native.write(this.fd, buffer, 0, buffer.length, null).then(
        (written) => {
          this.bytesWritten += written;
          callback();
        },
        (error) => callback(error)
      );
    }

    _final(callback) {
      this._closeStream();
      callback();
    }

    _closeStream() {
      if (this._closed) {
        return;
      }
      this._closed = true;
      if (this.fd !== null && this.autoClose) {
        try {
          closeSync(this.fd);
        } catch (ignored) {
          /* already closed */
        }
        this.fd = null;
      }
      this.emit("close");
    }

    destroy(error) {
      this._closeStream();
      super.destroy(error);
      return this;
    }
  }
  return new WriteStream();
}

function watch(filename, options, listener) {
  const { EventEmitter } = require("node:events");
  if (typeof options === "function") {
    listener = options;
    options = {};
  }
  options = options || {};
  const watcher = new EventEmitter();
  const id = native.watchStart(
    toPath(filename),
    function (eventType, name) {
      watcher.emit(eventType, eventType, name);
    },
    options.recursive === true
  );
  watcher.close = function () {
    native.watchClose(id);
    watcher.emit("close");
  };
  if (typeof listener === "function") {
    watcher.on("change", listener);
    watcher.on("rename", listener);
  }
  const signal = options.signal;
  if (signal !== undefined && signal !== null) {
    const onAbort = function () {
      const error = new Error("The operation was aborted");
      error.name = "AbortError";
      error.code = "ABORT_ERR";
      watcher.emit("error", error);
      watcher.close();
    };
    if (signal.aborted) {
      process.nextTick(onAbort);
    } else {
      signal.addEventListener("abort", onAbort, { once: true });
    }
  }
  return watcher;
}


/* ------------------------------------------------------------------------- */
/* symlink / link / readlink / utimes / ownership / fd metadata              */
/* ------------------------------------------------------------------------- */

function timeSeconds(value) {
  if (typeof value === "number") {
    return value;
  }
  if (value instanceof Date) {
    return value.getTime() / 1000;
  }
  throw invalidArg("time", "number or Date", value);
}

function readlinkResult(result, options) {
  const opts = normalizeOptions(options);
  const encoding = typeof options === "string" ? options : opts.encoding;
  const buffer = Buffer.from(result);
  if (encoding === "buffer") {
    return buffer;
  }
  return encoding === undefined || encoding === null
    ? buffer.toString()
    : buffer.toString(encoding);
}

function symlinkSync(target, path, type) {
  native.symlinkSync(toPath(target), toPath(path));
}

function symlink(target, path, type, callback) {
  if (typeof type === "function") {
    callback = type;
  }
  requireCallback(callback);
  settle(native.symlink(toPath(target), toPath(path)), () => undefined, callback);
}

function readlinkSync(path, options) {
  return readlinkResult(native.readlinkSync(toPath(path)), options);
}

function readlink(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.readlink(toPath(path)), (value) => readlinkResult(value, options), callback);
}

function linkSync(existingPath, newPath) {
  native.linkSync(toPath(existingPath), toPath(newPath));
}

function link(existingPath, newPath, callback) {
  requireCallback(callback);
  settle(native.link(toPath(existingPath), toPath(newPath)), () => undefined, callback);
}

function utimesSync(path, atime, mtime) {
  native.utimesSync(toPath(path), timeSeconds(atime), timeSeconds(mtime));
}

function utimes(path, atime, mtime, callback) {
  requireCallback(callback);
  settle(native.utimes(toPath(path), timeSeconds(atime), timeSeconds(mtime)),
         () => undefined, callback);
}

function lutimesSync(path, atime, mtime) {
  native.lutimesSync(toPath(path), timeSeconds(atime), timeSeconds(mtime));
}

function lutimes(path, atime, mtime, callback) {
  requireCallback(callback);
  settle(native.lutimes(toPath(path), timeSeconds(atime), timeSeconds(mtime)),
         () => undefined, callback);
}

function chownSync(path, uid, gid) {
  native.chownSync(toPath(path), Number(uid), Number(gid));
}

function chown(path, uid, gid, callback) {
  requireCallback(callback);
  settle(native.chown(toPath(path), Number(uid), Number(gid)), () => undefined, callback);
}

function lchownSync(path, uid, gid) {
  native.lchownSync(toPath(path), Number(uid), Number(gid));
}

function lchown(path, uid, gid, callback) {
  requireCallback(callback);
  settle(native.lchown(toPath(path), Number(uid), Number(gid)), () => undefined, callback);
}

function fchownSync(fd, uid, gid) {
  native.fchownSync(fd, Number(uid), Number(gid));
}

function fchown(fd, uid, gid, callback) {
  requireCallback(callback);
  settle(native.fchown(fd, Number(uid), Number(gid)), () => undefined, callback);
}

function fchmodSync(fd, mode) {
  native.fchmodSync(fd, Number(mode));
}

function fchmod(fd, mode, callback) {
  requireCallback(callback);
  settle(native.fchmod(fd, Number(mode)), () => undefined, callback);
}

function ftruncateSync(fd, length) {
  native.ftruncateSync(fd, length === undefined ? 0 : length);
}

function ftruncate(fd, length, callback) {
  if (typeof length === "function") {
    callback = length;
    length = 0;
  }
  requireCallback(callback);
  settle(native.ftruncate(fd, length), () => undefined, callback);
}

promises.symlink = async function (target, path, type) {
  await native.symlink(toPath(target), toPath(path));
};
promises.readlink = async function (path, options) {
  return readlinkResult(await native.readlink(toPath(path)), options);
};
promises.link = async function (existingPath, newPath) {
  await native.link(toPath(existingPath), toPath(newPath));
};
promises.utimes = async function (path, atime, mtime) {
  await native.utimes(toPath(path), timeSeconds(atime), timeSeconds(mtime));
};
promises.lutimes = async function (path, atime, mtime) {
  await native.lutimes(toPath(path), timeSeconds(atime), timeSeconds(mtime));
};
promises.chown = async function (path, uid, gid) {
  await native.chown(toPath(path), Number(uid), Number(gid));
};
promises.lchown = async function (path, uid, gid) {
  await native.lchown(toPath(path), Number(uid), Number(gid));
};
promises.fchown = async function (fd, uid, gid) {
  await native.fchown(fd, Number(uid), Number(gid));
};
promises.fchmod = async function (fd, mode) {
  await native.fchmod(fd, Number(mode));
};
promises.ftruncate = async function (fd, length) {
  await native.ftruncate(fd, length === undefined ? 0 : length);
};


/* ------------------------------------------------------------------------- */
/* statfs and watchFile (polled StatWatcher)                                 */
/* ------------------------------------------------------------------------- */

function statfsSync(path) {
  return native.statfsSync(toPath(path));
}

function statfs(path, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  requireCallback(callback);
  settle(native.statfs(toPath(path)), (value) => value, callback);
}

promises.statfs = async function (path) {
  return native.statfs(toPath(path));
};

const statWatchers = new Map();

function statSignature(stats) {
  return [
    stats.ino,
    stats.size,
    stats.mtimeMs,
    stats.ctimeMs,
    stats.mode,
    stats.nlink,
    stats.uid,
    stats.gid,
  ].join(":");
}

class StatWatcher {
  constructor(filename, options, listener) {
    const { EventEmitter } = require("node:events");
    this._emitter = new EventEmitter();
    this._filename = filename;
    this._listeners = [listener];
    this._interval = options.interval || 5007;
    this._persistent = options.persistent !== false;
    this._previous = null;
    this._timer = null;
    this._closed = false;
    this._poll();
  }

  _poll() {
    if (this._closed) {
      return;
    }
    let current;
    try {
      current = statSync(this._filename);
    } catch (ignored) {
      current = null;
    }
    if (current !== null) {
      const signature = statSignature(current);
      if (this._previous !== null && this._previous.signature !== signature) {
        for (const listener of this._listeners) {
          listener(current, this._previous.stats);
        }
        this._emitter.emit("change", current, this._previous.stats);
      }
      this._previous = { signature: signature, stats: current };
    }
    if (!this._closed) {
      this._timer = setTimeout(() => this._poll(), this._interval);
      if (!this._persistent && this._timer && this._timer.unref) {
        this._timer.unref();
      }
    }
  }

  on(event, listener) {
    this._emitter.on(event, listener);
    return this;
  }

  addListener(event, listener) {
    return this.on(event, listener);
  }

  close() {
    if (this._closed) {
      return;
    }
    this._closed = true;
    if (this._timer !== null) {
      clearTimeout(this._timer);
      this._timer = null;
    }
    statWatchers.delete(this._filename);
    this._emitter.emit("close");
  }

  ref() {
    this._persistent = true;
    return this;
  }

  unref() {
    this._persistent = false;
    return this;
  }
}

function watchFile(filename, options, listener) {
  if (typeof options === "function") {
    listener = options;
    options = {};
  }
  options = options || {};
  requireCallback(listener);
  const key = toPath(filename);
  let watcher = statWatchers.get(key);
  if (watcher === undefined || watcher._closed) {
    watcher = new StatWatcher(key, options, listener);
    statWatchers.set(key, watcher);
  } else {
    watcher._listeners.push(listener);
  }
  return watcher;
}

function unwatchFile(filename, listener) {
  const key = toPath(filename);
  const watcher = statWatchers.get(key);
  if (watcher === undefined) {
    return;
  }
  if (typeof listener === "function") {
    const index = watcher._listeners.indexOf(listener);
    if (index !== -1) {
      watcher._listeners.splice(index, 1);
    }
    if (watcher._listeners.length > 0) {
      return;
    }
  }
  watcher.close();
}

Object.defineProperty(Stats.prototype, Symbol.toStringTag, {
  value: "Stats", configurable: true, enumerable: false,
});
Object.defineProperty(Dirent.prototype, Symbol.toStringTag, {
  value: "Dirent", configurable: true, enumerable: false,
});

module.exports = {
  ReadStream: ReadStreamBase,
  WriteStream: WriteStreamBase,
  constants: constants,
  Stats: Stats,
  Dirent: Dirent,
  readFileSync: readFileSync,
  readFile: readFile,
  writeFileSync: writeFileSync,
  writeFile: writeFile,
  appendFileSync: appendFileSync,
  appendFile: appendFile,
  statSync: statSync,
  lstatSync: lstatSync,
  stat: stat,
  lstat: lstat,
  accessSync: accessSync,
  access: access,
  existsSync: existsSync,
  realpathSync: realpathSync,
  realpath: realpath,
  mkdirSync: mkdirSync,
  mkdir: mkdir,
  readdirSync: readdirSync,
  readdir: readdir,
  opendirSync: opendirSync,
  opendir: opendir,
  Dir: Dir,
  unlinkSync: unlinkSync,
  unlink: unlink,
  rmSync: rmSync,
  rm: rm,
  rmdirSync: rmdirSync,
  rmdir: rmdir,
  renameSync: renameSync,
  rename: rename,
  openSync: openSync,
  open: open,
  closeSync: closeSync,
  close: close,
  readSync: readSync,
  read: read,
  readv: readv,
  writeSync: writeSync,
  writev: writev,
  write: write,
  fstatSync: fstatSync,
  fstat: fstat,
  fsyncSync: fsyncSync,
  fsync: fsync,
  copyFileSync: copyFileSync,
  copyFile: copyFile,
  cpSync: cpSync,
  cp: cp,
  globSync: globSync,
  glob: glob,
  openAsBlob: openAsBlob,
  chmodSync: chmodSync,
  chmod: chmod,
  truncateSync: truncateSync,
  truncate: truncate,
  mkdtempSync: mkdtempSync,
  mkdtemp: mkdtemp,
  symlinkSync: symlinkSync,
  symlink: symlink,
  readlinkSync: readlinkSync,
  readlink: readlink,
  linkSync: linkSync,
  link: link,
  utimesSync: utimesSync,
  utimes: utimes,
  lutimesSync: lutimesSync,
  lutimes: lutimes,
  chownSync: chownSync,
  chown: chown,
  lchownSync: lchownSync,
  lchown: lchown,
  fchownSync: fchownSync,
  fchown: fchown,
  fchmodSync: fchmodSync,
  fchmod: fchmod,
  ftruncateSync: ftruncateSync,
  ftruncate: ftruncate,
  futimesSync: function futimesSync(fd, atime, mtime) {
    return native.futimesSync(Number(fd), timeSeconds(atime), timeSeconds(mtime));
  },
  futimes: function futimes(fd, atime, mtime, callback) {
    if (typeof atime === "function") {
      callback = atime;
      atime = Date.now();
      mtime = atime;
    }
    if (typeof mtime === "function") {
      callback = mtime;
      mtime = atime;
    }
    requireCallback(callback);
    settle(native.futimes(Number(fd), timeSeconds(atime), timeSeconds(mtime)),
           (value) => value, callback);
  },
  createReadStream: createReadStream,
  createWriteStream: createWriteStream,
  watch: watch,
  watchFile: watchFile,
  unwatchFile: unwatchFile,
  statfsSync: statfsSync,
  statfs: statfs,
  FileHandle: FileHandle,
  promises: promises,
};
