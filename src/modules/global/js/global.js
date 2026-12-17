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
      let stack = String(new Error().stack || "");
      if (typeof constructorOpt === "function" && constructorOpt.name) {
        const lines = stack.split("\n");
        for (let i = 0; i < lines.length; i++) {
          if (lines[i].indexOf(constructorOpt.name) !== -1) {
            lines.splice(0, i + 1);
            stack = lines.join("\n");
            break;
          }
        }
      }
      target.stack = stack;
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
  static get NONE() { return 0; }
  static get CAPTURING_PHASE() { return 1; }
  static get AT_TARGET() { return 2; }
  static get BUBBLING_PHASE() { return 3; }

  constructor(type, init) {
    init = init || {};
    this.type = String(type);
    this.timeStamp = Date.now();
    this.isTrusted = false;
    this.eventPhase = Event.NONE;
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

  composedPath() {
    return this.target === null ? [] : [this.target];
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
    const opts = options !== null && typeof options === "object" ? options : {};
    const once = opts.once === true;
    const signal = opts.signal;
    if (signal !== undefined && signal !== null && signal.aborted) {
      return;
    }
    if (this._listeners[key] === undefined) {
      this._listeners[key] = [];
    }
    const entry = { callback: callback, once: once };
    this._listeners[key].push(entry);
    if (signal !== undefined && signal !== null &&
        typeof signal.addEventListener === "function") {
      const self = this;
      const onAbort = function () {
        self.removeEventListener(key, callback);
      };
      signal.addEventListener("abort", onAbort, { once: true });
    }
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
    const previousPhase = event.eventPhase;
    event.eventPhase = Event.AT_TARGET;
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
    event.currentTarget = null;
    event.eventPhase = previousPhase === undefined ? Event.NONE : previousPhase;
    return !event.defaultPrevented;
  }
}

class AbortSignal extends EventTarget {
  get [Symbol.toStringTag]() {
    return "AbortSignal";
  }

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

  [Symbol.dispose]() {
    if (!this.aborted && this._controller !== undefined) {
      this._controller.abort();
    }
  }

  static abort(reason) {
    const controller = new AbortController();
    controller.abort(reason);
    return controller.signal;
  }

  static timeout(milliseconds) {
    const controller = new AbortController();
    const timer = setTimeout(function () {
      controller.abort(new DOMException("The operation timed out", "TimeoutError"));
    }, Number(milliseconds) || 0);
    if (timer !== undefined && timer !== null && typeof timer.unref === "function") {
      timer.unref();
    }
    return controller.signal;
  }

  static any(signals) {
    if (!Array.isArray(signals)) {
      const error = new TypeError('The "signals" argument must be an array');
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const controller = new AbortController();
    for (let i = 0; i < signals.length; i++) {
      const signal = signals[i];
      if (signal === null || signal === undefined ||
          typeof signal.addEventListener !== "function") {
        const error = new TypeError("AbortSignal.any requires AbortSignal instances");
        error.code = "ERR_INVALID_ARG_TYPE";
        throw error;
      }
      if (signal.aborted) {
        controller.abort(signal.reason);
        return controller.signal;
      }
      signal.addEventListener("abort", function () {
        controller.abort(signal.reason);
      }, { once: true });
    }
    return controller.signal;
  }
}

class AbortController {
  constructor() {
    this.signal = new AbortSignal();
    this.signal._controller = this;
  }

  [Symbol.dispose]() {
    this.abort();
  }

  abort(reason) {
    if (this.signal.aborted) {
      return;
    }
    this.signal.aborted = true;
    this.signal.reason = reason !== undefined
      ? reason
      : new DOMException("This operation was aborted", "AbortError");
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
  if (typeof Blob !== "undefined" && value instanceof Blob &&
      typeof value._buffer === "function") {
    const clone = new Blob([value._buffer()], { type: value.type });
    seen.set(value, clone);
    return clone;
  }
  if (value instanceof Error) {
    let error;
    if (value instanceof TypeError) error = new TypeError(value.message);
    else if (value instanceof RangeError) error = new RangeError(value.message);
    else if (value instanceof SyntaxError) error = new SyntaxError(value.message);
    else if (value instanceof EvalError) error = new EvalError(value.message);
    else if (value instanceof URIError) error = new URIError(value.message);
    else error = new Error(value.message);
    error.name = value.name;
    if (value.code !== undefined) error.code = value.code;
    if (value.cause !== undefined) error.cause = cloneValue(value.cause, seen, transferred);
    seen.set(value, error);
    return error;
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


/* ------------------------------------------------------------------------- */
/* WHATWG Fetch API                                                           */
/* ------------------------------------------------------------------------- */

class Headers {
  constructor(init) {
    this._entries = new Map();
    if (init === undefined || init === null) {
      return;
    }
    if (init instanceof Headers) {
      init.forEach((value, name) => this.append(name, value));
      return;
    }
    if (Array.isArray(init)) {
      for (const pair of init) {
        if (!Array.isArray(pair) || pair.length !== 2) {
          throw new TypeError("Headers initializer must contain [name, value] pairs");
        }
        this.append(pair[0], pair[1]);
      }
      return;
    }
    if (typeof init === "object") {
      for (const name of Object.keys(init)) {
        this.append(name, init[name]);
      }
      return;
    }
    throw new TypeError("Unsupported Headers initializer");
  }

  _find(name) {
    return this._entries.get(String(name).toLowerCase());
  }

  append(name, value) {
    const key = String(name).toLowerCase();
    if (key === "") {
      throw new TypeError("Header name must not be empty");
    }
    const existing = this._entries.get(key);
    if (existing === undefined) {
      this._entries.set(key, { name: String(name), values: [String(value)] });
    } else {
      existing.values.push(String(value));
    }
  }

  delete(name) {
    this._entries.delete(String(name).toLowerCase());
  }

  get(name) {
    const entry = this._find(name);
    return entry === undefined ? null : entry.values.join(", ");
  }

  getSetCookie() {
    const entry = this._find("set-cookie");
    return entry === undefined ? [] : entry.values.slice();
  }

  has(name) {
    return this._entries.has(String(name).toLowerCase());
  }

  set(name, value) {
    const key = String(name).toLowerCase();
    this._entries.set(key, { name: String(name), values: [String(value)] });
  }

  _sortedKeys() {
    return Array.from(this._entries.keys()).sort();
  }

  forEach(callback, thisArg) {
    for (const key of this._sortedKeys()) {
      const entry = this._entries.get(key);
      callback.call(thisArg, entry.values.join(", "), key, this);
    }
  }

  *entries() {
    for (const key of this._sortedKeys()) {
      yield [key, this._entries.get(key).values.join(", ")];
    }
  }

  *keys() {
    for (const key of this._sortedKeys()) {
      yield key;
    }
  }

  *values() {
    for (const key of this._sortedKeys()) {
      yield this._entries.get(key).values.join(", ");
    }
  }

  [Symbol.iterator]() {
    return this.entries();
  }
}



class MessageEvent extends Event {
  constructor(type, options) {
    super(type, options);
    options = options || {};
    this.data = options.data !== undefined ? options.data : null;
    this.lastEventId = options.lastEventId !== undefined
      ? String(options.lastEventId) : "";
    this.origin = options.origin !== undefined ? String(options.origin) : "";
    this.ports = Array.isArray(options.ports) ? options.ports : [];
  }
}

class CloseEvent extends Event {
  constructor(type, options) {
    super(type, options);
    options = options || {};
    this.wasClean = options.wasClean === true;
    this.code = options.code !== undefined ? Number(options.code) : 0;
    this.reason = options.reason !== undefined ? String(options.reason) : "";
  }
}


class EventSource extends EventTarget {
  static get CONNECTING() { return 0; }
  static get OPEN() { return 1; }
  static get CLOSED() { return 2; }

  constructor(url, options) {
    super();
    this.url = new URL(String(url)).href;
    this.withCredentials = options !== null && typeof options === "object" &&
      options.withCredentials === true;
    this.readyState = EventSource.CONNECTING;
    require("node:http");
    const bridge = globalThis.__jsrt_sse;
    if (bridge === undefined || typeof bridge.open !== "function") {
      throw new Error("EventSource is unavailable in this runtime");
    }
    const self = this;
    this._handle = bridge.open(this.url, function (event) {
      self._dispatchSse(event);
    });
  }

  close() {
    if (this.readyState === EventSource.CLOSED) {
      return;
    }
    this.readyState = EventSource.CLOSED;
    globalThis.__jsrt_sse.close(this._handle);
  }

  _dispatchSse(event) {
    if (event.type === 0) {
      this.readyState = EventSource.OPEN;
      this._emit("open", new Event("open"));
    } else if (event.type === 1) {
      let data = event.data;
      if (typeof data === "string" && data.endsWith("\n")) {
        data = data.slice(0, -1);
      }
      if (typeof data === "string" && data.length > 0) {
        try {
          data = JSON.parse(data);
        } catch (ignored) {
          /* SSE data is passed as text when it is not JSON. */
        }
      }
      this._emit(event.event || "message",
        new MessageEvent(event.event || "message", {
        data: data,
          lastEventId: event.lastEventId,
        }));
    } else {
      this.readyState = EventSource.CLOSED;
      this._emit("error", new Event("error"));
    }
  }

  _emit(name, event) {
    const handler = this["on" + name];
    if (typeof handler === "function") {
      handler.call(this, event);
    }
    this.dispatchEvent(event);
  }
}

class WebSocket extends EventTarget {
  static get CONNECTING() { return 0; }
  static get OPEN() { return 1; }
  static get CLOSING() { return 2; }
  static get CLOSED() { return 3; }

  constructor(url, protocols) {
    super();
    const target = new URL(String(url));
    if (target.protocol !== "ws:" && target.protocol !== "wss:") {
      throw new TypeError("WebSocket URL must use ws: or wss:");
    }
    this.url = target.href;
    this.protocol = Array.isArray(protocols) && protocols.length > 0
      ? String(protocols[0])
      : typeof protocols === "string" ? protocols : "";
    this.extensions = "";
    this._binaryType = "blob";
    this.bufferedAmount = 0;
    this.readyState = WebSocket.CONNECTING;
    /* The native bridge is installed when node:http is first imported. */
    require("node:http");
    const bridge = globalThis.__jsrt_ws;
    if (bridge === undefined || typeof bridge.open !== "function") {
      throw new Error("WebSocket is unavailable in this runtime");
    }
    const self = this;
    this._handle = bridge.open(this.url, function (event) {
      self._dispatchNative(event);
    });
  }

  get binaryType() {
    return this._binaryType;
  }

  set binaryType(value) {
    const type = String(value);
    if (type !== "blob" && type !== "arraybuffer") {
      throw new TypeError('binaryType must be "blob" or "arraybuffer"');
    }
    this._binaryType = type;
  }

  send(data) {
    if (this.readyState !== WebSocket.OPEN) {
      throw new Error("WebSocket is not open");
    }
    const bridge = globalThis.__jsrt_ws;
    let payload = data;
    if (payload instanceof ArrayBuffer && !(payload instanceof Uint8Array)) {
      payload = Buffer.from(payload);
    } else if (typeof payload === "number") {
      throw new TypeError("WebSocket data must be a string or Buffer");
    }
    const sent = typeof payload === "string"
      ? bridge.send(this._handle, payload)
      : bridge.send(this._handle, payload);
    if (sent !== true) {
      throw new Error("WebSocket send failed");
    }
  }

  close(code, reason) {
    if (this.readyState === WebSocket.CLOSED ||
        this.readyState === WebSocket.CLOSING) {
      return;
    }
    this.readyState = WebSocket.CLOSING;
    globalThis.__jsrt_ws.close(this._handle,
      code === undefined ? 1000 : Number(code),
      reason === undefined ? "" : String(reason));
  }

  _dispatchNative(event) {
    let name;
    if (event.type === 0) {
      this.readyState = WebSocket.OPEN;
      name = "open";
    } else if (event.type === 1 || event.type === 2) {
      name = "message";
    } else if (event.type === 3 || event.type === 4) {
      this.readyState = WebSocket.CLOSED;
      name = "close";
    } else {
      this.readyState = WebSocket.CLOSED;
      name = "error";
    }
    let wrapped;
    if (name === "message") {
      let data = event.reason;
      if (event.type === 2 && event.data !== undefined) {
        const bytes = Buffer.from(event.data);
        data = this._binaryType === "arraybuffer"
          ? bytes.buffer.slice(bytes.byteOffset,
                               bytes.byteOffset + bytes.byteLength)
          : new Blob([bytes]);
      }
      wrapped = new MessageEvent("message", { data: data });
    } else if (name === "close") {
      wrapped = new CloseEvent("close", {
        code: event.code,
        reason: event.reason,
        wasClean: event.type === 4,
      });
    } else {
      wrapped = new Event(name);
      wrapped.message = event.reason;
    }
    const handler = this["on" + name];
    if (typeof handler === "function") {
      handler.call(this, wrapped);
    }
    this.dispatchEvent(wrapped);
  }
}

class FormData {
  constructor() {
    this._entries = [];
  }

  append(name, value) {
    this._entries.push([String(name), value]);
  }

  set(name, value) {
    const key = String(name);
    this._entries = this._entries.filter((entry) => entry[0] !== key);
    this._entries.push([key, value]);
  }

  get(name) {
    const key = String(name);
    for (const entry of this._entries) {
      if (entry[0] === key) {
        return entry[1];
      }
    }
    return null;
  }

  getAll(name) {
    const key = String(name);
    return this._entries.filter((entry) => entry[0] === key)
                        .map((entry) => entry[1]);
  }

  has(name) {
    const key = String(name);
    return this._entries.some((entry) => entry[0] === key);
  }

  delete(name, value) {
    const key = String(name);
    if (arguments.length < 2) {
      this._entries = this._entries.filter((entry) => entry[0] !== key);
      return;
    }
    this._entries = this._entries.filter(function (entry) {
      return entry[0] !== key || entry[1] !== value;
    });
  }

  forEach(callback, thisArg) {
    for (const entry of this._entries) {
      callback.call(thisArg, entry[1], entry[0], this);
    }
  }

  *entries() {
    for (const entry of this._entries) {
      yield [entry[0], entry[1]];
    }
  }

  *keys() {
    for (const entry of this._entries) {
      yield entry[0];
    }
  }

  *values() {
    for (const entry of this._entries) {
      yield entry[1];
    }
  }

  [Symbol.iterator]() {
    return this.entries();
  }
}

function isBodyStream(body) {
  return body !== null && body !== undefined &&
    (typeof body.getReader === "function" ||
     (typeof body.pipe === "function" && typeof body.on === "function"));
}

function streamToWeb(stream) {
  if (typeof stream.getReader === "function") {
    return stream;
  }
  const { Readable } = require("node:stream");
  return Readable.toWeb(stream);
}

async function readBodyStream(stream) {
  const chunks = [];
  if (typeof stream.getReader === "function") {
    const reader = stream.getReader();
    for (;;) {
      const { done, value } = await reader.read();
      if (done) {
        break;
      }
      chunks.push(Buffer.from(value));
    }
  } else {
    for await (const chunk of stream) {
      chunks.push(Buffer.from(chunk));
    }
  }
  return Buffer.concat(chunks);
}

function bodyToBytes(body) {
  if (body === undefined || body === null) {
    return null;
  }
  if (isBodyStream(body)) {
    return body;
  }
  if (Buffer.isBuffer(body)) {
    return body;
  }
  if (typeof body === "string") {
    return Buffer.from(body, "utf8");
  }
  if (body instanceof ArrayBuffer) {
    return Buffer.from(body);
  }
  if (ArrayBuffer.isView(body)) {
    return Buffer.from(body.buffer, body.byteOffset, body.byteLength);
  }
  if (body instanceof Blob) {
    return body._buffer();
  }
  if (body instanceof URLSearchParams) {
    return Buffer.from(body.toString(), "utf8");
  }
  if (body instanceof FormData) {
    let hasBlobs = false;
    for (const [, value] of body.entries()) {
      if (typeof value !== "string") {
        hasBlobs = true;
        break;
      }
    }
    if (!hasBlobs) {
      const params = new URLSearchParams();
      for (const [name, value] of body.entries()) {
        params.append(name, value);
      }
      return Buffer.from(params.toString(), "utf8");
    }
    const boundary = "jsruntime-" + Math.random().toString(16).slice(2);
    const chunks = [];
    for (const [name, value] of body.entries()) {
      chunks.push(Buffer.from(
        "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" +
        String(name).replace(/"/g, "%22") + "\""));
      if (typeof value === "string") {
        chunks.push(Buffer.from("\r\n\r\n" + value + "\r\n"));
      } else {
        const filename = typeof value.name === "string" && value.name !== ""
          ? value.name.replace(/"/g, "%22") : "blob";
        const type = typeof value.type === "string" && value.type !== ""
          ? value.type : "application/octet-stream";
        chunks.push(Buffer.from(
          "; filename=\"" + filename + "\"\r\nContent-Type: " + type +
          "\r\n\r\n"));
        chunks.push(value instanceof Blob ? value._buffer() : Buffer.from(String(value)));
        chunks.push(Buffer.from("\r\n"));
      }
    }
    chunks.push(Buffer.from("--" + boundary + "--\r\n"));
    const combined = Buffer.concat(chunks);
    combined.contentType = "multipart/form-data; boundary=" + boundary;
    return combined;
  }
  return Buffer.from(String(body), "utf8");
}

function bytesToStream(bytes) {
  const { ReadableStream } = require("node:stream/web");
  return new ReadableStream({
    start(controller) {
      if (bytes !== null && bytes.length > 0) {
        controller.enqueue(new Uint8Array(bytes));
      }
      controller.close();
    },
  });
}


function formDataFromBytes(bytes, contentType) {
  const form = new FormData();
  const text = bytes.toString("utf8");
  const header = typeof contentType === "string" ? contentType : "";
  const match = /boundary=(?:"([^"]+)"|([^;\s]+))/i.exec(header);
  if (match === null) {
    for (const [name, value] of new URLSearchParams(text)) {
      form.append(name, value);
    }
    return form;
  }
  const boundary = "--" + (match[1] || match[2]);
  for (const part of text.split(boundary)) {
    let body = part.trim();
    if (body === "" || body === "--") {
      continue;
    }
    if (body.startsWith("\r\n")) {
      body = body.slice(2);
    }
    const end = body.indexOf("\r\n\r\n");
    if (end === -1) {
      continue;
    }
    const partHeaders = body.slice(0, end);
    const value = body.slice(end + 4).replace(/\r\n$/, "");
    const nameMatch = /name="([^"]*)"/i.exec(partHeaders);
    if (nameMatch === null) {
      continue;
    }
    const filenameMatch = /filename="([^"]*)"/i.exec(partHeaders);
    if (filenameMatch !== null) {
      const typeMatch = /content-type:\s*([^\r\n;]+)/i.exec(partHeaders);
      form.append(nameMatch[1], new File([value], filenameMatch[1], {
        type: typeMatch !== null ? typeMatch[1] : "application/octet-stream",
      }));
    } else {
      form.append(nameMatch[1], value);
    }
  }
  return form;
}

class Request {
  constructor(input, init) {
    init = init || {};
    let base = null;
    if (input instanceof Request) {
      base = input;
    }
    if (base === null && input !== null && typeof input === "object" &&
        typeof input.href === "string") {
      this._url = input.href;
    } else if (base !== null) {
      this._url = base.url;
    } else {
      this._url = new URL(String(input)).href;
    }
    const method = init.method !== undefined
      ? String(init.method)
      : base !== null ? base.method : "GET";
    this._method = method.toUpperCase();
    this._headers = new Headers(init.headers !== undefined
      ? init.headers : base !== null ? base.headers : {});
    this._signal = init.signal !== undefined
      ? init.signal : base !== null ? base.signal : null;
    if (init.body !== undefined) {
      this._bytes = bodyToBytes(init.body);
      if (this._bytes !== null && this._bytes.contentType !== undefined &&
          !this._headers.has("content-type")) {
        this._headers.set("content-type", this._bytes.contentType);
      }
    } else if (base !== null) {
      if (base.bodyUsed) {
        throw new TypeError("Cannot clone a Request whose body has been used");
      }
      this._bytes = base._bytes;
    } else {
      this._bytes = null;
    }
    if ((this._method === "GET" || this._method === "HEAD") &&
        this._bytes !== null &&
        (isBodyStream(this._bytes) || this._bytes.length > 0)) {
      throw new TypeError("Request with GET/HEAD method cannot have body");
    }
    this._bodyUsed = false;
    this._bodyStream = null;
    this.cache = init.cache !== undefined ? String(init.cache) : "default";
    this.credentials = init.credentials !== undefined
      ? String(init.credentials) : "same-origin";
    this.destination = "";
    this.integrity = init.integrity !== undefined ? String(init.integrity) : "";
    this.keepalive = init.keepalive === true;
    this.mode = init.mode !== undefined ? String(init.mode) : "cors";
    this.redirect = init.redirect !== undefined ? String(init.redirect) : "follow";
    this.referrer = init.referrer !== undefined
      ? String(init.referrer) : "about:client";
    this.referrerPolicy = init.referrerPolicy !== undefined
      ? String(init.referrerPolicy) : "";
    this.duplex = init.duplex !== undefined ? String(init.duplex) : "half";
  }

  get url() { return this._url; }
  get method() { return this._method; }
  get headers() { return this._headers; }
  get signal() { return this._signal; }
  get bodyUsed() { return this._bodyUsed; }

  get body() {
    if (this._bytes === null) {
      return null;
    }
    if (isBodyStream(this._bytes)) {
      return streamToWeb(this._bytes);
    }
    if (this._bodyStream === null) {
      this._bodyStream = bytesToStream(this._bytes);
    }
    return this._bodyStream;
  }

  clone() {
    if (this._bodyUsed) {
      throw new TypeError("Cannot clone a Request whose body has been used");
    }
    let body = this._bytes;
    if (isBodyStream(body)) {
      const web = streamToWeb(body);
      const branches = web.tee();
      this._bytes = branches[0];
      this._bodyStream = null;
      body = branches[1];
    }
    return new Request(this._url, {
      method: this._method,
      headers: this._headers,
      signal: this._signal,
      body: body,
    });
  }

  async _consume() {
    if (this._bodyUsed) {
      throw new TypeError("Body is unusable");
    }
    this._bodyUsed = true;
    if (this._bytes === null) {
      return Buffer.alloc(0);
    }
    if (isBodyStream(this._bytes)) {
      return readBodyStream(this._bytes);
    }
    return this._bytes;
  }

  arrayBuffer() {
    return this._consume().then((bytes) =>
      bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  }

  text() {
    return this._consume().then((bytes) => bytes.toString("utf8"));
  }

  bytes() {
    return this._consume().then(function (bytes) {
      return new Uint8Array(bytes.buffer.slice(
        bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
    });
  }

  blob() {
    const type = this._headers.get("content-type");
    return this._consume().then(function (bytes) {
      return new Blob([Buffer.from(bytes)], { type: type || "" });
    }.bind(this));
  }

  json() {
    return this.text().then((text) => JSON.parse(text));
  }

  formData() {
    return this._consume().then(function (bytes) {
      return formDataFromBytes(bytes, this.headers.get("content-type"));
    }.bind(this));
  }
}

class Response {
  constructor(body, init) {
    init = init || {};
    this._bytes = bodyToBytes(body);
    this.status = init.status !== undefined ? Number(init.status) : 200;
    this.statusText = init.statusText !== undefined ? String(init.statusText) : "";
    this.headers = new Headers(init.headers !== undefined ? init.headers : {});
    this.ok = this.status >= 200 && this.status <= 299;
    this.type = "default";
    this.redirected = false;
    this.url = init.url !== undefined ? String(init.url) : "";
    this.bodyUsed = false;
    this._bodyStream = null;
  }

  get body() {
    if (this._bytes === null) {
      return null;
    }
    if (isBodyStream(this._bytes)) {
      return streamToWeb(this._bytes);
    }
    if (this._bodyStream === null) {
      this._bodyStream = bytesToStream(this._bytes);
    }
    return this._bodyStream;
  }

  clone() {
    if (this.bodyUsed) {
      throw new TypeError("Cannot clone a Response whose body has been used");
    }
    let body = this._bytes;
    if (isBodyStream(body)) {
      const web = streamToWeb(body);
      const branches = web.tee();
      this._bytes = branches[0];
      this._bodyStream = null;
      body = branches[1];
    }
    return new Response(body, {
      status: this.status,
      statusText: this.statusText,
      headers: this.headers,
      url: this.url,
    });
  }

  async _consume() {
    if (this.bodyUsed) {
      throw new TypeError("Body is unusable");
    }
    this.bodyUsed = true;
    if (this._bytes === null) {
      return Buffer.alloc(0);
    }
    if (isBodyStream(this._bytes)) {
      return readBodyStream(this._bytes);
    }
    return this._bytes;
  }

  arrayBuffer() {
    return this._consume().then((bytes) =>
      bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  }

  text() {
    return this._consume().then((bytes) => bytes.toString("utf8"));
  }

  bytes() {
    return this._consume().then(function (bytes) {
      return new Uint8Array(bytes.buffer.slice(
        bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
    });
  }

  blob() {
    const type = this._headers.get("content-type");
    return this._consume().then(function (bytes) {
      return new Blob([Buffer.from(bytes)], { type: type || "" });
    }.bind(this));
  }

  json() {
    return this.text().then((text) => JSON.parse(text));
  }

  formData() {
    return this._consume().then(function (bytes) {
      return formDataFromBytes(bytes, this.headers.get("content-type"));
    }.bind(this));
  }

  static json(data, init) {
    const bytes = Buffer.from(JSON.stringify(data), "utf8");
    const response = new Response(bytes, init);
    if (!response.headers.has("content-type")) {
      response.headers.set("content-type", "application/json");
    }
    return response;
  }

  static error() {
    const response = new Response(null, { status: 0 });
    response.type = "error";
    return response;
  }

  static redirect(url, status) {
    const code = status === undefined ? 302 : Number(status);
    if ([301, 302, 303, 307, 308].indexOf(code) === -1) {
      throw new RangeError("Invalid redirect status code");
    }
    const response = new Response(null, {
      status: code,
      headers: { location: new URL(String(url)).href },
    });
    return response;
  }
}

async function performFetch(request, redirectCount) {
  let requestBody = request._bytes;
  if (requestBody !== null && isBodyStream(requestBody)) {
    requestBody = await readBodyStream(requestBody);
  }
  const url = new URL(request.url);
  if (url.protocol === "blob:") {
    const blob = require("node:url").getObjectUrlBlob(request.url);
    if (blob === undefined) {
      throw new TypeError("Blob URL not found: " + request.url);
    }
    const bytes = await blob.arrayBuffer();
    return new Response(bytes, { status: 200, url: request.url });
  }
  const transport = url.protocol === "https:"
    ? require("node:https")
    : require("node:http");
  const headers = {};
  for (const [name, value] of request.headers.entries()) {
    headers[name] = value;
  }
  if (requestBody !== null && requestBody.contentType !== undefined &&
      request.headers.get("content-type") === null) {
    headers["content-type"] = requestBody.contentType;
  }
  const options = {
    method: request.method,
    headers: headers,
  };
  if (request.signal !== null && request.signal !== undefined) {
    options.signal = request.signal;
  }
  const response = await new Promise(function (resolve, reject) {
    const clientRequest = transport.request(url, options, function (incoming) {
      const chunks = [];
      incoming.on("data", function (chunk) {
        chunks.push(Buffer.from(chunk));
      });
      incoming.on("end", function () {
        resolve(new Response(Buffer.concat(chunks), {
          status: incoming.statusCode,
          statusText: incoming.statusMessage,
          headers: incoming.headers,
          url: request.url,
        }));
      });
      incoming.on("error", reject);
    });
    clientRequest.on("error", reject);
    if (requestBody !== null && requestBody.length > 0 &&
        request.method !== "GET" && request.method !== "HEAD") {
      clientRequest.write(requestBody);
    }
    clientRequest.end();
  });

  const isRedirect = response.status === 301 || response.status === 302 ||
    response.status === 303 || response.status === 307 || response.status === 308;
  if (!isRedirect) {
    return response;
  }
  if (request.redirect === "error") {
    await response._consume();
    throw new TypeError("Redirect encountered with redirect: 'error'");
  }
  if (request.redirect !== "follow") {
    return response;
  }
  if (redirectCount >= 20) {
    await response._consume();
    throw new TypeError("Redirect count exceeded");
  }
  const location = response.headers.get("location");
  if (location === null) {
    return response;
  }
  await response._consume();
  let method = request.method;
  let body = requestBody;
  if (response.status === 303 ||
      ((response.status === 301 || response.status === 302) &&
       method === "POST")) {
    method = "GET";
    body = null;
  }
  const next = new Request(new URL(location, request.url).href, {
    method: method,
    headers: request.headers,
    body: body,
    signal: request.signal,
    redirect: "follow",
    credentials: request.credentials,
    mode: request.mode,
    referrer: request.referrer,
  });
  const finalResponse = await performFetch(next, redirectCount + 1);
  finalResponse.redirected = true;
  return finalResponse;
}

async function fetch(input, init) {
  const request = input instanceof Request ? new Request(input, init)
                                           : new Request(input, init);
  return performFetch(request, 0);
}

class CryptoKey {
  constructor(type, extractable, algorithm, usages) {
    this.type = type === undefined ? "secret" : String(type);
    this.extractable = extractable === true;
    this.algorithm = algorithm !== undefined && algorithm !== null
      ? algorithm : { name: "" };
    this.usages = Array.isArray(usages) ? usages.slice() : [];
  }
  get [Symbol.toStringTag]() { return "CryptoKey"; }
}

class SubtleCrypto {
  constructor() {
    this._impl = null;
  }
  _get() {
    if (this._impl === null) {
      this._impl = require("node:webcrypto").subtle;
    }
    return this._impl;
  }
  encrypt(...args) { return this._get().encrypt(...args); }
  decrypt(...args) { return this._get().decrypt(...args); }
  sign(...args) { return this._get().sign(...args); }
  verify(...args) { return this._get().verify(...args); }
  digest(...args) { return this._get().digest(...args); }
  generateKey(...args) { return this._get().generateKey(...args); }
  importKey(...args) { return this._get().importKey(...args); }
  exportKey(...args) { return this._get().exportKey(...args); }
  deriveKey(...args) { return this._get().deriveKey(...args); }
  deriveBits(...args) { return this._get().deriveBits(...args); }
}

class URLPattern {
  constructor(input, baseURL) {
    let pattern = input;
    if (input !== null && typeof input === "object") {
      pattern = input.pathname !== undefined ? input.pathname : input.path;
    }
    this.input = pattern === undefined || pattern === null ? "*" : String(pattern);
    this.protocol = "*";
    this.hostname = "*";
    this.pathname = this.input;
    this.search = "*";
    this.hash = "*";
    this.baseURL = baseURL === undefined ? undefined : String(baseURL);
  }
  _regexp() {
    let source = "";
    for (let i = 0; i < this.pathname.length; i++) {
      const c = this.pathname[i];
      if (c === "*") {
        source += ".*";
      } else if (c === ":") {
        let j = i + 1;
        while (j < this.pathname.length && this.pathname[j] !== "/") {
          j++;
        }
        source += "[^/]+";
        i = j - 1;
      } else if ("[.+?^${}()|[\]\\}".indexOf(c) !== -1) {
        source += "\\" + c;
      } else {
        source += c;
      }
    }
    return new RegExp("^" + source + "$");
  }
  test(input) {
    return this._regexp().test(String(input === undefined || input === null
      ? "" : input));
  }
  exec(input) {
    return this.test(input) ? { inputs: [String(input)], baseURL: this.baseURL } : null;
  }
  get [Symbol.toStringTag]() { return "URLPattern"; }
}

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
  Headers: Headers,
  Request: Request,
  Response: Response,
  FormData: FormData,
  fetch: fetch,
  WebSocket: WebSocket,
  MessageEvent: MessageEvent,
  CloseEvent: CloseEvent,
  EventSource: EventSource,
  navigator: navigatorObject,
  CryptoKey: CryptoKey,
  SubtleCrypto: SubtleCrypto,
  URLPattern: URLPattern,
};

Object.defineProperty(exported, "navigator", {
  configurable: true,
  enumerable: true,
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

Object.defineProperty(exported, "Crypto", {
  configurable: true,
  enumerable: true,
  get: function () {
    return require("node:webcrypto").Crypto;
  },
});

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


/* Web-standard classes expose Symbol.toStringTag for brand checks. */
for (const [ctor, tag] of [
  [Event, "Event"], [EventTarget, "EventTarget"], [Blob, "Blob"],
  [File, "File"], [Headers, "Headers"], [FormData, "FormData"],
  [Request, "Request"], [Response, "Response"],
]) {
  if (typeof ctor === "function") {
    Object.defineProperty(ctor.prototype, Symbol.toStringTag, {
      value: tag, configurable: true, enumerable: false,
    });
  }
}

module.exports = exported;
