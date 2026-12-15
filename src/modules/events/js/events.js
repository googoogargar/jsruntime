// node:events — EventEmitter (Node.js-compatible subset).
//
// Implemented in JavaScript and precompiled to bytecode; registered by
// src/modules/events/src/events.c.
"use strict";

const kMaxListeners = 10;

function invalidArgType(name, expected, actual) {
  const error = new TypeError(
    'The "' + name + '" argument must be of type ' + expected +
      ". Received " + describe(actual)
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  return error;
}

function describe(value) {
  if (value === null) {
    return "null";
  }
  if (Array.isArray(value)) {
    return "an instance of Array";
  }
  return "type " + typeof value;
}

function validateListener(listener) {
  if (typeof listener !== "function") {
    throw invalidArgType("listener", "function", listener);
  }
}

function validateEventName(type) {
  if (typeof type !== "string" && typeof type !== "symbol") {
    throw invalidArgType("eventName", "string or symbol", type);
  }
}

function EventEmitter(options) {
  if (!(this instanceof EventEmitter)) {
    return new EventEmitter(options);
  }
  this._events = Object.create(null);
  this._eventsCount = 0;
  this._maxListeners = undefined;
  if (options && typeof options === "object") {
    if (typeof options.captureRejections === "boolean") {
      this.captureRejections = options.captureRejections;
    }
  }
}

EventEmitter.defaultMaxListeners = kMaxListeners;
EventEmitter.captureRejections = false;

EventEmitter.prototype._getMaxListeners = function _getMaxListeners() {
  return this._maxListeners === undefined
    ? EventEmitter.defaultMaxListeners
    : this._maxListeners;
};

EventEmitter.prototype.setMaxListeners = function setMaxListeners(n) {
  if (typeof n !== "number" || Number.isNaN(n) || n < 0) {
    const error = new RangeError(
      'The value of "n" is out of range. It must be a non-negative number. Received ' +
        String(n)
    );
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  this._maxListeners = n;
  return this;
};

EventEmitter.prototype.getMaxListeners = function getMaxListeners() {
  return this._getMaxListeners();
};

function ensureEvents(target) {
  if (target._events === undefined || target._events === null) {
    target._events = Object.create(null);
  }
  if (typeof target._eventsCount !== "number") {
    target._eventsCount = Reflect.ownKeys(target._events).length;
  }
  return target._events;
}

function addListener(target, type, listener, prepend) {
  validateEventName(type);
  validateListener(listener);
  const events = ensureEvents(target);
  if (events.newListener !== undefined && type !== "newListener") {
    target.emit("newListener", type, listener.listener || listener);
  }
  const existing = events[type];
  if (existing === undefined) {
    events[type] = listener;
    target._eventsCount++;
  } else if (typeof existing === "function") {
    events[type] = prepend ? [listener, existing] : [existing, listener];
  } else if (prepend) {
    existing.unshift(listener);
  } else {
    existing.push(listener);
  }
  return target;
}

EventEmitter.prototype.on = function on(type, listener) {
  return addListener(this, type, listener, false);
};
EventEmitter.prototype.addListener = EventEmitter.prototype.on;

EventEmitter.prototype.prependListener = function prependListener(type, listener) {
  return addListener(this, type, listener, true);
};

function onceWrapper(target, type, listener) {
  let fired = false;
  function wrapper() {
    if (fired) {
      return undefined;
    }
    fired = true;
    target.removeListener(type, wrapper);
    return listener.apply(target, arguments);
  }
  wrapper.listener = listener;
  return wrapper;
}

EventEmitter.prototype.once = function once(type, listener) {
  validateListener(listener);
  /* Node's once() delegates to on() so subclasses/wrappers that override on()
   * also see one-shot listeners (compression uses this to forward drain). */
  return this.on(type, onceWrapper(this, type, listener));
};

EventEmitter.prototype.prependOnceListener = function prependOnceListener(
  type,
  listener
) {
  validateListener(listener);
  return addListener(this, type, onceWrapper(this, type, listener), true);
};

function handleRejection(target, type, listenerResult, args) {
  if (!target.captureRejections && !EventEmitter.captureRejections) {
    return;
  }
  if (listenerResult === null || listenerResult === undefined ||
      typeof listenerResult.then !== "function") {
    return;
  }
  listenerResult.then(undefined, function (error) {
    const symbol = Symbol.for("nodejs.rejection");
    if (typeof target[symbol] === "function") {
      target[symbol](error, type, ...args);
      return;
    }
    if (target.listenerCount("error") > 0) {
      target.emit("error", error);
    }
  });
}

EventEmitter.prototype.emit = function emit(type) {
  const events = ensureEvents(this);
  const handler = events[type];
  if (handler === undefined) {
    if (type === "error") {
      const err = arguments[1];
      if (err instanceof Error) {
        throw err;
      }
      const error = new Error(
        "Unhandled error." + (err === undefined ? "" : " (" + String(err) + ")")
      );
      error.code = "ERR_UNHANDLED_ERROR";
      error.context = err;
      throw error;
    }
    return false;
  }
  const args = Array.prototype.slice.call(arguments, 1);
  if (typeof handler === "function") {
    handleRejection(this, type, handler.apply(this, args), args);
    return true;
  }
  const listeners = handler.slice();
  for (let i = 0; i < listeners.length; i++) {
    handleRejection(this, type, listeners[i].apply(this, args), args);
  }
  return true;
};

EventEmitter.prototype.removeListener = function removeListener(type, listener) {
  validateEventName(type);
  validateListener(listener);
  const events = ensureEvents(this);
  const list = events[type];
  if (list === undefined) {
    return this;
  }
  if (list === listener || list.listener === listener) {
    delete events[type];
    this._eventsCount--;
    if (events.removeListener !== undefined) {
      this.emit("removeListener", type, list.listener || listener);
    }
    return this;
  }
  if (!Array.isArray(list)) {
    return this;
  }
  let index = -1;
  for (let i = list.length - 1; i >= 0; i--) {
    if (list[i] === listener || list[i].listener === listener) {
      index = i;
      break;
    }
  }
  if (index === -1) {
    return this;
  }
  const removed = list[index];
  list.splice(index, 1);
  if (list.length === 1) {
    events[type] = list[0];
  } else if (list.length === 0) {
    delete events[type];
    this._eventsCount--;
  }
  if (events.removeListener !== undefined) {
    this.emit("removeListener", type, removed.listener || listener);
  }
  return this;
};
EventEmitter.prototype.off = EventEmitter.prototype.removeListener;

EventEmitter.prototype.removeAllListeners = function removeAllListeners(type) {
  const events = ensureEvents(this);
  if (events.removeListener !== undefined) {
    if (type === undefined) {
      const names = Reflect.ownKeys(events);
      for (let i = 0; i < names.length; i++) {
        if (names[i] !== "removeListener") {
          this.removeAllListeners(names[i]);
        }
      }
      this.removeListener("removeListener", events.removeListener);
      return this;
    }
    const candidate = events[type];
    if (candidate !== undefined) {
      if (Array.isArray(candidate)) {
        for (let i = 0; i < candidate.length; i++) {
          this.emit("removeListener", type, candidate[i].listener || candidate[i]);
        }
      } else {
        this.emit("removeListener", type, candidate.listener || candidate);
      }
    }
  }
  if (type === undefined) {
    this._events = Object.create(null);
    this._eventsCount = 0;
  } else if (events[type] !== undefined) {
    delete events[type];
    this._eventsCount--;
  }
  return this;
};

EventEmitter.prototype.listeners = function listeners(type) {
  const events = ensureEvents(this);
  const handler = events[type];
  if (handler === undefined) {
    return [];
  }
  if (typeof handler === "function") {
    return [handler.listener || handler];
  }
  const result = new Array(handler.length);
  for (let i = 0; i < handler.length; i++) {
    result[i] = handler[i].listener || handler[i];
  }
  return result;
};

EventEmitter.prototype.rawListeners = function rawListeners(type) {
  const events = ensureEvents(this);
  const handler = events[type];
  if (handler === undefined) {
    return [];
  }
  return typeof handler === "function" ? [handler] : handler.slice();
};

EventEmitter.prototype.listenerCount = function listenerCount(type, listener) {
  const events = ensureEvents(this);
  const handler = events[type];
  if (handler === undefined) {
    return 0;
  }
  const list = typeof handler === "function" ? [handler] : handler;
  if (listener === undefined) {
    return list.length;
  }
  let count = 0;
  for (let i = 0; i < list.length; i++) {
    if (list[i] === listener || list[i].listener === listener) {
      count++;
    }
  }
  return count;
};

EventEmitter.prototype.eventNames = function eventNames() {
  return Reflect.ownKeys(ensureEvents(this));
};

class EventEmitterAsyncResource extends EventEmitter {
  constructor(options) {
    super(options);
    const asyncHooks = require("node:async_hooks");
    const name = options !== null && options !== undefined && options.name
      ? String(options.name)
      : "EventEmitterAsyncResource";
    this._asyncResource = new asyncHooks.AsyncResource(name, options);
  }

  get asyncId() {
    return this._asyncResource.asyncId;
  }

  get triggerAsyncId() {
    return this._asyncResource.triggerAsyncId;
  }

  get asyncResource() {
    return this._asyncResource;
  }

  emit() {
    const self = this;
    const args = arguments;
    return this._asyncResource.runInAsyncScope(function () {
      return EventEmitter.prototype.emit.apply(self, args);
    });
  }

  emitDestroy() {
    this._asyncResource.emitDestroy();
    return this;
  }

  runInAsyncScope(fn, thisArg, ...args) {
    return this._asyncResource.runInAsyncScope(fn, thisArg, ...args);
  }
}

EventEmitter.once = function once(emitter, name, options) {
  return new Promise(function (resolve, reject) {
    const signal = options !== null && options !== undefined
      ? options.signal
      : undefined;
    if (signal !== undefined && signal.aborted) {
      const abortError = new Error("The operation was aborted");
      abortError.name = "AbortError";
      abortError.code = "ABORT_ERR";
      reject(abortError);
      return;
    }
    function cleanup() {
      emitter.removeListener(name, eventListener);
      if (name !== "error") {
        emitter.removeListener("error", errorListener);
      }
      if (signal !== undefined) {
        signal.removeEventListener("abort", abortListener);
      }
    }
    function eventListener() {
      cleanup();
      resolve(Array.prototype.slice.call(arguments));
    }
    function errorListener(err) {
      cleanup();
      reject(err);
    }
    function abortListener() {
      cleanup();
      const abortError = new Error("The operation was aborted");
      abortError.name = "AbortError";
      abortError.code = "ABORT_ERR";
      reject(abortError);
    }
    emitter.once(name, eventListener);
    if (name !== "error") {
      emitter.once("error", errorListener);
    }
    if (signal !== undefined) {
      signal.addEventListener("abort", abortListener, { once: true });
    }
  });
};

EventEmitter.on = function on(emitter, name, options) {
  const signal = options !== null && options !== undefined
    ? options.signal
    : undefined;
  return (async function* () {
    for (;;) {
      if (signal !== undefined && signal.aborted) {
        const abortError = new Error("The operation was aborted");
        abortError.name = "AbortError";
        abortError.code = "ABORT_ERR";
        throw abortError;
      }
      const args = await new Promise(function (resolve, reject) {
        function cleanup() {
          emitter.removeListener(name, eventListener);
          if (name !== "error") {
            emitter.removeListener("error", errorListener);
          }
          if (signal !== undefined) {
            signal.removeEventListener("abort", abortListener);
          }
        }
        function eventListener() {
          cleanup();
          resolve(Array.prototype.slice.call(arguments));
        }
        function errorListener(error) {
          cleanup();
          reject(error);
        }
        function abortListener() {
          cleanup();
          const abortError = new Error("The operation was aborted");
          abortError.name = "AbortError";
          abortError.code = "ABORT_ERR";
          reject(abortError);
        }
        emitter.on(name, eventListener);
        if (name !== "error") {
          emitter.on("error", errorListener);
        }
        if (signal !== undefined) {
          signal.addEventListener("abort", abortListener, { once: true });
        }
      });
      yield args;
    }
  })();
};

EventEmitter.getEventListeners = function getEventListeners(emitter, name) {
  if (emitter === null || typeof emitter.listeners !== "function") {
    return [];
  }
  return emitter.listeners(name);
};

EventEmitter.listenerCount = function listenerCount(emitter, name) {
  if (emitter === null || typeof emitter.listenerCount !== "function") {
    return 0;
  }
  return emitter.listenerCount(name);
};

EventEmitter.getMaxListeners = function getMaxListeners(emitter) {
  if (emitter === null || typeof emitter.getMaxListeners !== "function") {
    return 10;
  }
  return emitter.getMaxListeners();
};

EventEmitter.errorMonitor = Symbol("events.errorMonitor");
EventEmitter.captureRejectionSymbol = Symbol.for("nodejs.rejection");

EventEmitter.addAbortListener = function addAbortListener(signal, listener) {
  if (signal.aborted) {
    process.nextTick(listener);
    return { dispose: function () {} };
  }
  signal.addEventListener("abort", listener, { once: true });
  return {
    dispose: function () {
      signal.removeEventListener("abort", listener);
    },
  };
};

EventEmitter.EventEmitter = EventEmitter;
EventEmitter.EventEmitterAsyncResource = EventEmitterAsyncResource;

module.exports = EventEmitter;
