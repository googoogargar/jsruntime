// node:global — Node.js global objects that are not tied to another module.
//
// EventTarget/Event, AbortController/AbortSignal, Blob/File, atob/btoa and
// structuredClone are implemented in JavaScript. URL/URLSearchParams come from
// node:url; consumers access them through the loader's lazy globals.
"use strict";

const { Buffer } = require("node:buffer");
const process = require("node:process");

if (typeof Error.captureStackTrace !== "function") {
  Error.captureStackTrace = function captureStackTrace(target, constructorOpt) {
    if (target === null || typeof target !== "object") {
      return;
    }
    try {
      const holder = {};
      Error.captureStackTraceHolder = holder;
      target.stack = String(new Error().stack || "");
    } catch (ignored) {
      /* best effort: stack capture must never throw */
    }
  };
}
if (typeof Error.stackTraceLimit !== "number") {
  Error.stackTraceLimit = 10;
}

class DOMException extends Error {
  constructor(message, name) {
    super(message === undefined ? "" : String(message));
    this.name = name === undefined ? "Error" : String(name);
    this.code = 0;
  }
}

class Event {
  constructor(type, init) {
    init = init || {};
    this.type = String(type);
    this.bubbles = init.bubbles === true;
    this.cancelable = init.cancelable === true;
    this.composed = init.composed === true;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this._stopImmediate = false;
  }

  preventDefault() {
    if (this.cancelable) {
      this.defaultPrevented = true;
    }
  }

  stopPropagation() {}

  stopImmediatePropagation() {
    this._stopImmediate = true;
  }
}

class EventTarget {
  constructor() {
    this._listeners = Object.create(null);
  }

  addEventListener(type, callback, options) {
    if (callback === null || callback === undefined) {
      return;
    }
    const key = String(type);
    const once = options !== null && typeof options === "object" && options.once === true;
    if (this._listeners[key] === undefined) {
      this._listeners[key] = [];
    }
    this._listeners[key].push({ callback: callback, once: once });
  }

  removeEventListener(type, callback) {
    const key = String(type);
    const list = this._listeners[key];
    if (list === undefined) {
      return;
    }
    this._listeners[key] = list.filter(function (entry) {
      return entry.callback !== callback;
    });
  }

  dispatchEvent(event) {
    event.target = this;
    event.currentTarget = this;
    const list = this._listeners[event.type];
    if (list !== undefined) {
      const snapshot = list.slice();
      for (let i = 0; i < snapshot.length; i++) {
        const entry = snapshot[i];
        if (entry.once) {
          this.removeEventListener(event.type, entry.callback);
        }
        if (typeof entry.callback === "function") {
          entry.callback.call(this, event);
        } else if (typeof entry.callback.handleEvent === "function") {
          entry.callback.handleEvent(event);
        }
        if (event._stopImmediate) {
          break;
        }
      }
    }
    return !event.defaultPrevented;
  }
}

class AbortSignal extends EventTarget {
  constructor() {
    super();
    this.aborted = false;
    this.reason = undefined;
    this.onabort = null;
  }

  throwIfAborted() {
    if (this.aborted) {
      throw this.reason;
    }
  }

  static abort(reason) {
    const controller = new AbortController();
    controller.abort(reason);
    return controller.signal;
  }

  static timeout(milliseconds) {
    const controller = new AbortController();
    setTimeout(function () {
      controller.abort(new Error("The operation timed out"));
    }, Number(milliseconds) || 0);
    return controller.signal;
  }

  static any(signals) {
    const controller = new AbortController();
    for (let i = 0; i < signals.length; i++) {
      if (signals[i].aborted) {
        controller.abort(signals[i].reason);
        return controller.signal;
      }
      signals[i].addEventListener("abort", function () {
        controller.abort(signals[i].reason);
      });
    }
    return controller.signal;
  }
}

class AbortController {
  constructor() {
    this.signal = new AbortSignal();
  }

  abort(reason) {
    if (this.signal.aborted) {
      return;
    }
    this.signal.aborted = true;
    this.signal.reason =
      reason !== undefined ? reason : new Error("This operation was aborted");
    const event = new Event("abort");
    this.signal.dispatchEvent(event);
    if (typeof this.signal.onabort === "function") {
      this.signal.onabort.call(this.signal, event);
    }
  }
}

function blobBytes(part) {
  if (typeof part === "string") {
    return Buffer.from(part, "utf8");
  }
  if (Buffer.isBuffer(part)) {
    return part;
  }
  if (part instanceof ArrayBuffer) {
    return Buffer.from(part);
  }
  if (ArrayBuffer.isView(part)) {
    return Buffer.from(part.buffer, part.byteOffset, part.byteLength);
  }
  if (part instanceof Blob) {
    return part._buffer();
  }
  return Buffer.from(String(part), "utf8");
}

class Blob {
  constructor(parts, options) {
    options = options || {};
    this._parts = [];
    let size = 0;
    const list = parts === undefined ? [] : parts;
    for (let i = 0; i < list.length; i++) {
      const bytes = blobBytes(list[i]);
      this._parts.push(bytes);
      size += bytes.length;
    }
    this.size = size;
    this.type = options.type !== undefined ? String(options.type).toLowerCase() : "";
  }

  _buffer() {
    return Buffer.concat(this._parts);
  }

  arrayBuffer() {
    const buffer = this._buffer();
    return Promise.resolve(
      buffer.buffer.slice(buffer.byteOffset, buffer.byteOffset + buffer.byteLength)
    );
  }

  text() {
    return Promise.resolve(this._buffer().toString("utf8"));
  }

  bytes() {
    return Promise.resolve(new Uint8Array(this._buffer()));
  }

  slice(start, end, contentType) {
    const bytes = this._buffer();
    const from = start === undefined ? 0 : start < 0 ? Math.max(bytes.length + start, 0) : Math.min(start, bytes.length);
    const to = end === undefined ? bytes.length : end < 0 ? Math.max(bytes.length + end, 0) : Math.min(end, bytes.length);
    return new Blob([bytes.subarray(from, to)], { type: contentType || this.type });
  }

  stream() {
    const bytes = this._buffer();
    return new ReadableStream({
      start(controller) {
        if (bytes.length > 0) {
          controller.enqueue(new Uint8Array(bytes));
        }
        controller.close();
      },
    });
  }
}

class File extends Blob {
  constructor(parts, name, options) {
    super(parts, options);
    options = options || {};
    this.name = String(name);
    this.lastModified = options.lastModified !== undefined ? Number(options.lastModified) : Date.now();
  }
}

function atob(data) {
  return Buffer.from(String(data), "base64").toString("latin1");
}

function btoa(data) {
  return Buffer.from(String(data), "latin1").toString("base64");
}

function cloneValue(value, seen, transferred) {
  if (value === null || typeof value !== "object") {
    return value;
  }
  if (seen.has(value)) {
    return seen.get(value);
  }
  if (value instanceof Date) {
    return new Date(value.getTime());
  }
  if (value instanceof RegExp) {
    return new RegExp(value.source, value.flags);
  }
  if (value instanceof ArrayBuffer) {
    if (transferred !== undefined && transferred.has(value)) {
      return transferred.get(value);
    }
    return value.slice(0);
  }
  if (ArrayBuffer.isView(value)) {
    if (transferred !== undefined && transferred.has(value.buffer)) {
      return new value.constructor(transferred.get(value.buffer), value.byteOffset,
                                   value.length);
    }
    const buffer = value.buffer.slice(value.byteOffset, value.byteOffset + value.byteLength);
    if (value instanceof DataView) {
      return new DataView(buffer);
    }
    return new value.constructor(buffer);
  }
  if (Array.isArray(value)) {
    const out = [];
    seen.set(value, out);
    for (let i = 0; i < value.length; i++) {
      out.push(cloneValue(value[i], seen, transferred));
    }
    return out;
  }
  if (value instanceof Map) {
    const out = new Map();
    seen.set(value, out);
    value.forEach(function (entryValue, key) {
      out.set(cloneValue(key, seen, transferred),
              cloneValue(entryValue, seen, transferred));
    });
    return out;
  }
  if (value instanceof Set) {
    const out = new Set();
    seen.set(value, out);
    value.forEach(function (entry) {
      out.add(cloneValue(entry, seen, transferred));
    });
    return out;
  }
  const out = {};
  seen.set(value, out);
  const keys = Object.keys(value);
  for (let i = 0; i < keys.length; i++) {
    out[keys[i]] = cloneValue(value[keys[i]], seen, transferred);
  }
  return out;
}

function structuredClone(value, options) {
  const transferred = new Map();
  if (options !== undefined && options !== null && options.transfer !== undefined) {
    if (!Array.isArray(options.transfer)) {
      const error = new TypeError('The "transfer" option must be an array');
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    for (const entry of options.transfer) {
      if (!(entry instanceof ArrayBuffer)) {
        const error = new Error("Transfer list entries must be ArrayBuffers");
        error.name = "DataCloneError";
        throw error;
      }
      if (transferred.has(entry)) {
        continue;
      }
      if (typeof entry.transfer !== "function") {
        const error = new Error("ArrayBuffer transfer is not supported");
        error.name = "DataCloneError";
        throw error;
      }
      /* Snapshot the bytes first so views keep their offsets; detach after
       * cloning (transfer() on the original). */
      transferred.set(entry, entry.slice(0));
    }
  }
  const cloned = cloneValue(value, new Map(), transferred);
  for (const entry of Array.from(transferred.keys())) {
    if (typeof entry.transfer === "function") {
      try {
        entry.transfer();
      } catch (ignored) {
        /* already detached */
      }
    }
  }
  return cloned;
}

function defineLazyGlobal(name, moduleName, exportName) {
  Object.defineProperty(globalThis, name, {
    configurable: true,
    enumerable: false,
    get: function () {
      return require(moduleName)[exportName];
    },
  });
}

function defineLazyModuleGlobal(name, moduleName) {
  let cached = null;
  Object.defineProperty(globalThis, name, {
    configurable: true,
    enumerable: false,
    get: function () {
      if (cached === null) {
        cached = require(moduleName);
      }
      return cached;
    },
  });
}

let cachedGlobalCrypto = null;
Object.defineProperty(globalThis, "crypto", {
  configurable: true,
  enumerable: false,
  get: function () {
    if (cachedGlobalCrypto === null) {
      cachedGlobalCrypto = require("node:webcrypto");
    }
    return cachedGlobalCrypto;
  },
  set: function (value) {
    cachedGlobalCrypto = value;
  },
});

function queueMicrotask(callback) {
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be a function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  Promise.resolve().then(callback);
}

Object.defineProperty(globalThis, "queueMicrotask", {
  value: queueMicrotask,
  writable: true,
  configurable: true,
  enumerable: false,
});

defineLazyGlobal("performance", "node:perf_hooks", "performance");
defineLazyModuleGlobal("crypto", "node:webcrypto");

let navigatorObject = null;
Object.defineProperty(globalThis, "navigator", {
  configurable: true,
  enumerable: false,
  get: function () {
    if (navigatorObject === null) {
      const os = require("node:os");
      navigatorObject = {
        userAgent: "jsruntime",
        platform: process.platform,
        hardwareConcurrency: typeof os.availableParallelism === "function"
          ? os.availableParallelism()
          : 1,
        language: "en-US",
        languages: ["en-US"],
      };
    }
    return navigatorObject;
  },
});

defineLazyGlobal("MessageChannel", "node:worker_threads", "MessageChannel");
defineLazyGlobal("MessagePort", "node:worker_threads", "MessagePort");
defineLazyGlobal("BroadcastChannel", "node:worker_threads", "BroadcastChannel");

const exported = {
  Event: Event,
  EventTarget: EventTarget,
  AbortController: AbortController,
  AbortSignal: AbortSignal,
  Blob: Blob,
  File: File,
  atob: atob,
  btoa: btoa,
  structuredClone: structuredClone,
};

for (const name of Object.keys(exported)) {
  Object.defineProperty(globalThis, name, {
    value: exported[name],
    writable: true,
    configurable: true,
    enumerable: false,
  });
}

Object.defineProperty(globalThis, "DOMException", {
  value: DOMException,
  writable: true,
  configurable: true,
  enumerable: false,
});

Object.defineProperty(globalThis, "global", {
  value: globalThis,
  writable: true,
  configurable: true,
  enumerable: false,
});

module.exports = exported;
