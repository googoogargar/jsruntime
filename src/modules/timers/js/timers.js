// node:timers — Timeout objects, setTimeout/setInterval/setImmediate and the
// corresponding globals (Node.js-compatible semantics on the runtime loop).
"use strict";

const native = globalThis.__jsrt_timers;
const registry = Object.create(null);

const TIMEOUT_MAX = 2147483647; // 2 ** 31 - 1

function invalidCallback() {
  const error = new TypeError('The "callback" argument must be of type function');
  error.code = "ERR_INVALID_ARG_TYPE";
  return error;
}

function normalizeDelay(delay, minimum) {
  let value = Number(delay);
  if (!Number.isFinite(value) || value < minimum) {
    value = minimum;
  } else if (value > TIMEOUT_MAX) {
    value = 1;
  }
  return Math.trunc(value);
}

class Timeout {
  constructor(callback, delay, args, repeat) {
    if (typeof callback !== "function") {
      throw invalidCallback();
    }
    this._callback = callback;
    this._args = args;
    this._idleTimeout = delay;
    this._repeat = repeat ? delay : null;
    this._refed = true;
    this._destroyed = false;
    this._handle = native.addTimer(delay, repeat);
    if (!this._handle) {
      const error = new Error("failed to create the timer");
      error.code = "ERR_TIMER_CREATE";
      throw error;
    }
    registry[this._handle] = this;
    const asyncHooks = globalThis.__jsrt_async_hooks;
    this._asyncId = asyncHooks
      ? asyncHooks.init(repeat ? "Interval" : "Timeout")
      : 0;
  }

  ref() {
    if (this._handle) {
      this._refed = true;
      native.setTimerRef(this._handle, true);
    }
    return this;
  }

  unref() {
    if (this._handle) {
      this._refed = false;
      native.setTimerRef(this._handle, false);
    }
    return this;
  }

  hasRef() {
    return this._refed;
  }

  refresh() {
    if (this._destroyed) {
      return this;
    }
    if (this._handle) {
      native.cancelTimer(this._handle);
      delete registry[this._handle];
    }
    this._handle = native.addTimer(this._idleTimeout, this._repeat !== null);
    registry[this._handle] = this;
    native.setTimerRef(this._handle, this._refed);
    return this;
  }

  close() {
    if (this._destroyed) {
      return this;
    }
    this._destroyed = true;
    if (this._handle) {
      native.cancelTimer(this._handle);
      delete registry[this._handle];
      this._handle = 0;
    }
    if (this._asyncId) {
      const asyncHooks = globalThis.__jsrt_async_hooks;
      if (asyncHooks) {
        asyncHooks.destroy(this._asyncId);
      }
      this._asyncId = 0;
    }
    return this;
  }

  [Symbol.toPrimitive]() {
    return this._handle;
  }
}

function createTimeout(callback, delay, args, repeat, minimum) {
  return new Timeout(callback, normalizeDelay(delay, minimum), args, repeat);
}

function setTimeout(callback, delay) {
  const args = Array.prototype.slice.call(arguments, 2);
  return createTimeout(callback, delay, args, false, 1);
}

function setInterval(callback, delay) {
  const args = Array.prototype.slice.call(arguments, 2);
  return createTimeout(callback, delay, args, true, 1);
}

function setImmediate(callback) {
  const args = Array.prototype.slice.call(arguments, 1);
  return createTimeout(callback, 0, args, false, 0);
}

function clearTimer(timer) {
  if (timer && typeof timer.close === "function") {
    timer.close();
    return;
  }
  if (timer !== null && timer !== undefined) {
    const handle = Number(timer);
    if (handle > 0) {
      native.cancelTimer(handle);
      delete registry[handle];
    }
  }
}

const clearTimeout = clearTimer;
const clearInterval = clearTimer;
const clearImmediate = clearTimer;

globalThis.__jsrt_timer_dispatch = function dispatchTimer(handle) {
  const timer = registry[handle];
  if (timer === undefined) {
    return;
  }
  const oneShot = timer._repeat === null;
  if (oneShot) {
    timer._destroyed = true;
    if (timer._handle) {
      delete registry[timer._handle];
      timer._handle = 0;
    }
  }
  const asyncHooks = globalThis.__jsrt_async_hooks;
  if (asyncHooks && !timer._asyncId) {
    timer._asyncId = asyncHooks.init(oneShot ? "Timeout" : "Interval");
  }
  const asyncId = timer._asyncId;
  if (asyncHooks && asyncId) {
    asyncHooks.before(asyncId);
  }
  const callback = timer._callback;
  const args = timer._args;
  try {
    if (typeof callback === "function") {
      callback.apply(timer, args);
    }
  } finally {
    if (asyncHooks && asyncId) {
      asyncHooks.after(asyncId);
    }
    if (oneShot && asyncHooks && asyncId) {
      asyncHooks.destroy(asyncId);
      timer._asyncId = 0;
    }
  }
};

// Node.js exposes the timer functions as globals. The loader installs lazy
// getters for them; replace those with the real functions.
function exposeGlobal(name, value) {
  Object.defineProperty(globalThis, name, {
    value: value,
    writable: true,
    configurable: true,
    enumerable: false,
  });
}

exposeGlobal("setTimeout", setTimeout);
exposeGlobal("clearTimeout", clearTimeout);
exposeGlobal("setInterval", setInterval);
exposeGlobal("clearInterval", clearInterval);
exposeGlobal("setImmediate", setImmediate);
exposeGlobal("clearImmediate", clearImmediate);

function timerAbortError() {
  const error = new Error("The operation was aborted");
  error.name = "AbortError";
  error.code = "ABORT_ERR";
  return error;
}

function setTimeoutPromise(delay, value, options) {
  options = options || {};
  const signal = options.signal;
  return new Promise(function (resolve, reject) {
    if (signal !== undefined && signal.aborted) {
      reject(timerAbortError());
      return;
    }
    let timer = setTimeout(function () {
      cleanup();
      resolve(value);
    }, Number(delay) || 0);
    function cleanup() {
      if (signal !== undefined) {
        signal.removeEventListener("abort", onAbort);
      }
    }
    function onAbort() {
      clearTimeout(timer);
      cleanup();
      reject(timerAbortError());
    }
    if (signal !== undefined) {
      signal.addEventListener("abort", onAbort, { once: true });
    }
  });
}

function setImmediatePromise(value, options) {
  options = options || {};
  const signal = options.signal;
  return new Promise(function (resolve, reject) {
    if (signal !== undefined && signal.aborted) {
      reject(timerAbortError());
      return;
    }
    const immediate = setImmediate(function () {
      cleanup();
      resolve(value);
    });
    function cleanup() {
      if (signal !== undefined) {
        signal.removeEventListener("abort", onAbort);
      }
    }
    function onAbort() {
      clearImmediate(immediate);
      cleanup();
      reject(timerAbortError());
    }
    if (signal !== undefined) {
      signal.addEventListener("abort", onAbort, { once: true });
    }
  });
}

async function* setIntervalPromise(delay, value, options) {
  options = options || {};
  const signal = options.signal;
  for (;;) {
    if (signal !== undefined && signal.aborted) {
      throw timerAbortError();
    }
    await setTimeoutPromise(delay, undefined, options);
    yield value;
  }
}

const promises = {
  setTimeout: setTimeoutPromise,
  setImmediate: setImmediatePromise,
  setInterval: setIntervalPromise,
  scheduler: {
    wait: setTimeoutPromise,
    yield: function yieldToLoop() {
      return setImmediatePromise();
    },
  },
};

module.exports = {
  promises: promises,
  setTimeout: setTimeout,
  clearTimeout: clearTimeout,
  setInterval: setInterval,
  clearInterval: clearInterval,
  setImmediate: setImmediate,
  clearImmediate: clearImmediate,
};
