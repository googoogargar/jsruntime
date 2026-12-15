// node:worker_threads — pseudo workers on ShadowRealm.
//
// This runtime is single-threaded on the JavaScript side: Worker evaluates its
// script inside an isolated ShadowRealm (its own global object) and exchanges
// JSON-compatible messages with the main thread. CommonJS require()/import are
// not available inside the realm; worker-compatible scripts that only use
// postMessage/onmessage/workerData/parentPort work as expected.
"use strict";

const { EventEmitter } = require("node:events");
const fs = require("node:fs");
const process = require("node:process");

const isMainThread = true;
const threadId = 0;
const parentPort = null;
const workerData = null;
const SHARE_ENV = Symbol("worker_threads.SHARE_ENV");
const resourceLimits = {};

const environmentData = new Map();

function getEnvironmentData(key) {
  return environmentData.get(key);
}

function setEnvironmentData(key, value) {
  environmentData.set(key, value);
}

const untransferable = new WeakSet();

function markAsUntransferable(object) {
  if (object !== null && typeof object === "object") {
    untransferable.add(object);
  }
}

const uncloneable = new WeakSet();

function markAsUncloneable(object) {
  if (object !== null && typeof object === "object") {
    uncloneable.add(object);
  }
}

function isMarkedAsUntransferable(object) {
  return object !== null && typeof object === "object" &&
    untransferable.has(object);
}
function moveMessagePortToContext() {}
function setEnvironmentDataKey() {}

class MessagePort extends EventEmitter {
  constructor() {
    super();
    this._other = null;
    this._started = false;
    this._closed = false;
    this._queue = [];
  }

  postMessage(value) {
    if (this._closed || this._other === null || this._other._closed) {
      return;
    }
    this._other._deliver(value);
  }

  _deliver(value) {
    if (this._closed) {
      return;
    }
    if (this._started) {
      const self = this;
      process.nextTick(function () {
        if (!self._closed) {
          self.emit("message", value);
        }
      });
      return;
    }
    this._queue.push(value);
  }

  start() {
    if (this._started) {
      return this;
    }
    this._started = true;
    const queued = this._queue;
    this._queue = [];
    const self = this;
    for (let i = 0; i < queued.length; i++) {
      (function (value) {
        process.nextTick(function () {
          if (!self._closed) {
            self.emit("message", value);
          }
        });
      })(queued[i]);
    }
    return this;
  }

  close() {
    if (!this._closed) {
      this._closed = true;
      this.emit("close");
    }
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }

  get onmessage() {
    const listeners = this.listeners("message");
    return listeners.length > 0 ? listeners[0] : null;
  }

  set onmessage(handler) {
    if (this._onmessage !== undefined) {
      this.removeListener("message", this._onmessage);
    }
    this._onmessage = typeof handler === "function" ? handler : undefined;
    if (this._onmessage !== undefined) {
      this.on("message", this._onmessage);
    }
  }

  [Symbol.dispose]() {
    return this.close();
  }
}

const broadcastRegistry = new Map();

class BroadcastChannel extends EventEmitter {
  constructor(name) {
    super();
    this.name = String(name);
    this._closed = false;
    if (!broadcastRegistry.has(this.name)) {
      broadcastRegistry.set(this.name, new Set());
    }
    broadcastRegistry.get(this.name).add(this);
  }

  postMessage(value) {
    if (this._closed) {
      return;
    }
    const peers = broadcastRegistry.get(this.name);
    if (peers === undefined) {
      return;
    }
    for (const peer of peers) {
      if (peer !== this && !peer._closed) {
        process.nextTick(function () {
          if (!peer._closed) {
            peer.emit("message", value);
          }
        });
      }
    }
  }

  close() {
    if (this._closed) {
      return;
    }
    this._closed = true;
    const peers = broadcastRegistry.get(this.name);
    if (peers !== undefined) {
      peers.delete(this);
      if (peers.size === 0) {
        broadcastRegistry.delete(this.name);
      }
    }
    this.emit("close");
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }

  get onmessage() {
    const listeners = this.listeners("message");
    return listeners.length > 0 ? listeners[0] : null;
  }

  set onmessage(handler) {
    if (this._onmessage !== undefined) {
      this.removeListener("message", this._onmessage);
    }
    this._onmessage = typeof handler === "function" ? handler : undefined;
    if (this._onmessage !== undefined) {
      this.on("message", this._onmessage);
    }
  }

  [Symbol.dispose]() {
    return this.close();
  }
}

function MessageChannel() {
  this.port1 = new MessagePort();
  this.port2 = new MessagePort();
  this.port1._other = this.port2;
  this.port2._other = this.port1;
}

function receiveMessageOnPort(port) {
  if (port._queue.length === 0) {
    return undefined;
  }
  return { message: port._queue.shift() };
}

let nextThreadId = 0;

class Worker extends EventEmitter {
  constructor(filename, options) {
    super();
    if (typeof filename !== "string") {
      const error = new TypeError('The "filename" argument must be a string');
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    options = options || {};
    this.threadId = ++nextThreadId;
    this.workerData = options.workerData;
    this.resourceLimits = options.resourceLimits || {};
    this.threadName = options.name || "";
    this._filename = filename;
    this._eval = options.eval === true;
    this._terminated = false;
    this._realm = null;
    this._pendingMessages = [];
    const self = this;
    process.nextTick(function () {
      self._start();
    });
  }

  _start() {
    if (this._terminated) {
      return;
    }
    try {
      const source = this._eval ? this._filename
        : fs.readFileSync(this._filename, "utf8");
      const realm = new ShadowRealm();
      const workerFilename = this._eval ? "[worker eval]" : this._filename;
      const workerDirname = this._eval ? "." :
        this._filename.slice(0, this._filename.lastIndexOf("/")) || ".";
      const prelude =
        "(function () {" +
        "globalThis.__jsrt_outbox = [];" +
        "globalThis.postMessage = function (value) { globalThis.__jsrt_outbox.push(value); };" +
        "globalThis.module = { exports: {} };" +
        "globalThis.exports = globalThis.module.exports;" +
        "globalThis.__filename = " + JSON.stringify(workerFilename) + ";" +
        "globalThis.__dirname = " + JSON.stringify(workerDirname) + ";" +
        "globalThis.__jsrt_listeners = [];" +
        "globalThis.parentPort = {" +
        "  postMessage: function (value) { globalThis.__jsrt_outbox.push(value); }," +
        "  on: function (event, listener) { if (event === 'message' && typeof listener === 'function') globalThis.__jsrt_listeners.push(listener); return this; }," +
        "  once: function (event, listener) { if (event === 'message' && typeof listener === 'function') { var wrapped = function (value) { globalThis.parentPort.removeListener('message', wrapped); return listener(value); }; globalThis.__jsrt_listeners.push(wrapped); } return this; }," +
        "  removeListener: function (event, listener) { if (event === 'message') globalThis.__jsrt_listeners = globalThis.__jsrt_listeners.filter(function (entry) { return entry !== listener; }); return this; }," +
        "  off: function (event, listener) { return globalThis.parentPort.removeListener(event, listener); }," +
        "  removeAllListeners: function (event) { if (event === 'message' || event === undefined) globalThis.__jsrt_listeners = []; return this; }," +
        "  start: function () {}," +
        "  close: function () {}" +
        "};" +
        "globalThis.require = function (name) {" +
        "  var key = String(name).replace(/^node:/, '');" +
        "  if (key === 'worker_threads') {" +
        "    return { parentPort: globalThis.parentPort, isMainThread: false," +
        "             workerData: globalThis.workerData, threadId: " + this.threadId + " };" +
        "  }" +
        "  throw new Error(\"Cannot find module '\" + name + \"' in worker\");" +
        "};" +
        "globalThis.workerData = " +
        JSON.stringify(this.workerData === undefined ? null : this.workerData) +
        ";" +
        "globalThis.self = globalThis;" +
        "return 0;" +
        "})()";
      realm.evaluate(prelude);
      realm.evaluate("(function () {" + source + "\n;return 0;})()");
      this._realm = realm;
      this.emit("online");
      this._drainOutbox();
    } catch (error) {
      this._terminated = true;
      this.emit("error", error);
      this.emit("exit", 1);
      this.emit("close");
    }
  }

  _emitMessage(value) {
    if (this.listenerCount("message") > 0) {
      this.emit("message", value);
      return;
    }
    this._pendingMessages.push(value);
  }

  on(event, listener) {
    super.on(event, listener);
    if (event === "message" && this._pendingMessages.length > 0) {
      const queued = this._pendingMessages;
      this._pendingMessages = [];
      const self = this;
      for (let i = 0; i < queued.length; i++) {
        (function (value) {
          process.nextTick(function () {
            self.emit("message", value);
          });
        })(queued[i]);
      }
    }
    return this;
  }

  _drainOutbox() {
    if (this._realm === null) {
      return;
    }
    let messages;
    try {
      messages = JSON.parse(
        this._realm.evaluate("JSON.stringify(globalThis.__jsrt_outbox)")
      );
      this._realm.evaluate("(function () { globalThis.__jsrt_outbox = []; return 0; })()");
    } catch (error) {
      this.emit("error", error);
      return;
    }
    for (let i = 0; i < messages.length; i++) {
      this._emitMessage(messages[i]);
    }
  }

  postMessage(value) {
    if (this._terminated || this._realm === null) {
      return;
    }
    let json;
    try {
      json = JSON.stringify(value);
    } catch (error) {
      this.emit("error", error);
      return;
    }
    const literal = json === undefined ? "undefined" : json;
    try {
      this._realm.evaluate(
        "(function () { var value = (" + literal + ");" +
          "if (typeof globalThis.onmessage === 'function') globalThis.onmessage({ data: value });" +
          "if (globalThis.__jsrt_listeners) { var listeners = globalThis.__jsrt_listeners.slice();" +
          "for (var i = 0; i < listeners.length; i++) listeners[i]({ data: value }); } })()"
      );
    } catch (error) {
      this.emit("error", error);
      return;
    }
    this._drainOutbox();
  }

  terminate() {
    if (this._terminated) {
      return Promise.resolve(0);
    }
    this._terminated = true;
    this._realm = null;
    const self = this;
    process.nextTick(function () {
      self.emit("exit", 0);
      self.emit("close");
    });
    return Promise.resolve(0);
  }

  ref() {
    return this;
  }

  unref() {
    return this;
  }
}

/* The engine already provides real SharedArrayBuffer/Atomics (QuickJS is
 * built with CONFIG_ATOMICS). When an embedder disables them, install the
 * single-threaded stand-ins the specification asks for so worker code keeps
 * running without crashing. */
if (typeof globalThis.SharedArrayBuffer === "undefined") {
  Object.defineProperty(globalThis, "SharedArrayBuffer", {
    value: ArrayBuffer,
    configurable: true,
    writable: true,
    enumerable: false,
  });
}

if (typeof globalThis.Atomics === "undefined") {
  const atomics = {
    load: function (array, index) {
      return array[index];
    },
    store: function (array, index, value) {
      array[index] = value;
      return value;
    },
    add: function (array, index, value) {
      const previous = array[index];
      array[index] = previous + value;
      return previous;
    },
    sub: function (array, index, value) {
      const previous = array[index];
      array[index] = previous - value;
      return previous;
    },
    and: function (array, index, value) {
      const previous = array[index];
      array[index] = previous & value;
      return previous;
    },
    or: function (array, index, value) {
      const previous = array[index];
      array[index] = previous | value;
      return previous;
    },
    xor: function (array, index, value) {
      const previous = array[index];
      array[index] = previous ^ value;
      return previous;
    },
    exchange: function (array, index, value) {
      const previous = array[index];
      array[index] = value;
      return previous;
    },
    compareExchange: function (array, index, expected, replacement) {
      const previous = array[index];
      if (previous === expected) {
        array[index] = replacement;
      }
      return previous;
    },
    isLockFree: function (size) {
      return size === 1 || size === 2 || size === 4 || size === 8;
    },
    wait: function (array, index, value) {
      return array[index] === value ? "timed-out" : "not-equal";
    },
    notify: function () {
      return 0;
    },
  };
  Object.defineProperty(globalThis, "Atomics", {
    value: atomics,
    configurable: true,
    writable: true,
    enumerable: false,
  });
}


if (typeof MessagePort === "function") {
  Object.defineProperty(MessagePort.prototype, Symbol.toStringTag, {
    value: "MessagePort", configurable: true, enumerable: false,
  });
}
if (typeof BroadcastChannel === "function") {
  Object.defineProperty(BroadcastChannel.prototype, Symbol.toStringTag, {
    value: "BroadcastChannel", configurable: true, enumerable: false,
  });
}

module.exports = {
  isMainThread: isMainThread,
  threadId: threadId,
  parentPort: parentPort,
  workerData: workerData,
  Worker: Worker,
  MessageChannel: MessageChannel,
  BroadcastChannel: BroadcastChannel,
  MessagePort: MessagePort,
  receiveMessageOnPort: receiveMessageOnPort,
  getEnvironmentData: getEnvironmentData,
  setEnvironmentData: setEnvironmentData,
  markAsUntransferable: markAsUntransferable,
  markAsUncloneable: markAsUncloneable,
  isMarkedAsUntransferable: isMarkedAsUntransferable,
  moveMessagePortToContext: moveMessagePortToContext,
  postMessageToThread: function (threadId, message, transferList) {
    const error = new Error("postMessageToThread is unavailable without real worker threads");
    error.code = "ERR_WORKER_UNSUPPORTED_OPERATION";
    throw error;
  },
  SHARE_ENV: SHARE_ENV,
  resourceLimits: resourceLimits,
};
