// node:async_hooks — async resource tracking and AsyncLocalStorage.
//
// Hooks are driven by this module's AsyncResource/AsyncLocalStorage; timers and
// I/O created by other builtins do not currently emit async ids (documented).
"use strict";

let currentAsyncId = 1;
let nextAsyncId = 1;
const hooks = [];
const contexts = new Map();
const alsInstances = [];

function captureStores() {
  const stores = new Array(alsInstances.length);
  for (let i = 0; i < alsInstances.length; i++) {
    stores[i] = alsInstances[i]._store;
  }
  return stores;
}

function restoreStores(stores) {
  for (let i = 0; i < alsInstances.length && i < stores.length; i++) {
    alsInstances[i]._store = stores[i];
  }
}

function internalInit(type, trigger, resource) {
  const id = ++nextAsyncId;
  contexts.set(id, {
    stores: captureStores(),
    trigger: trigger === undefined ? currentAsyncId : trigger,
    previousStores: null,
    previousId: currentAsyncId,
    resource: resource,
  });
  notify("init", id, String(type), contexts.get(id).trigger, resource);
  return id;
}

function internalBefore(id) {
  const context = contexts.get(id);
  if (context !== undefined) {
    context.previousStores = captureStores();
    context.previousId = currentAsyncId;
    restoreStores(context.stores);
  }
  currentAsyncId = id;
  notify("before", id);
}

function internalAfter(id) {
  notify("after", id);
  const context = contexts.get(id);
  if (context !== undefined && context.previousStores !== null) {
    restoreStores(context.previousStores);
    currentAsyncId = context.previousId;
    context.previousStores = null;
  }
}

function internalDestroy(id) {
  notify("destroy", id);
  contexts.delete(id);
}

function notify(name, ...args) {
  for (const hook of hooks) {
    if (!hook.enabled || typeof hook.callbacks[name] !== "function") {
      continue;
    }
    hook.callbacks[name](...args);
  }
}

class AsyncResource {
  constructor(type, options) {
    this.type = String(type);
    this.asyncId = internalInit(this.type);
    this.triggerAsyncId = contexts.get(this.asyncId).trigger;
    this._destroyed = false;
  }

  runInAsyncScope(fn, thisArg, ...args) {
    internalBefore(this.asyncId);
    try {
      return fn.apply(thisArg, args);
    } finally {
      internalAfter(this.asyncId);
    }
  }

  emitDestroy() {
    if (this._destroyed) {
      return this;
    }
    this._destroyed = true;
    internalDestroy(this.asyncId);
    return this;
  }

  bind(fn, thisArg) {
    const self = this;
    return function (...args) {
      return self.runInAsyncScope(fn, thisArg, ...args);
    };
  }

  static bind(fn, type, thisArg) {
    return new AsyncResource(type || "bound").bind(fn, thisArg);
  }
}

class AsyncLocalStorage {
  constructor() {
    this._store = undefined;
    alsInstances.push(this);
  }

  run(store, callback, ...args) {
    updatePromiseHook();
    const previous = this._store;
    this._store = store;
    try {
      return callback(...args);
    } finally {
      this._store = previous;
    }
  }

  getStore() {
    return this._store;
  }

  enterWith(store) {
    updatePromiseHook();
    this._store = store;
  }

  exit(callback, ...args) {
    const previous = this._store;
    this._store = undefined;
    try {
      return callback(...args);
    } finally {
      this._store = previous;
    }
  }

  disable() {
    this._store = undefined;
  }

  static bind(fn) {
    if (typeof fn !== "function") {
      throw new TypeError('The "fn" argument must be a function');
    }
    const stores = captureStores();
    return function (...args) {
      const previous = captureStores();
      restoreStores(stores);
      try {
        return fn.apply(this, args);
      } finally {
        restoreStores(previous);
      }
    };
  }

  static snapshot() {
    const stores = captureStores();
    return function (callback, ...args) {
      if (typeof callback !== "function") {
        throw new TypeError('The "callback" argument must be a function');
      }
      const previous = captureStores();
      restoreStores(stores);
      try {
        return callback(...args);
      } finally {
        restoreStores(previous);
      }
    };
  }
}

let promiseHookActive = false;
const promiseIds = new WeakMap();

function promiseLifecycle(event, promise) {
  if (event === 0) {
    const id = internalInit("PROMISE", undefined, promise);
    promiseIds.set(promise, id);
    return;
  }
  const id = promiseIds.get(promise);
  if (id === undefined) {
    return;
  }
  if (event === 1) {
    notify("promiseResolve", id);
  } else if (event === 2) {
    internalBefore(id);
  } else if (event === 3) {
    internalAfter(id);
  }
}

let originalThen = null;

function installThenHook() {
  if (originalThen !== null) {
    return;
  }
  originalThen = Promise.prototype.then;
  Promise.prototype.then = function (onFulfilled, onRejected) {
    let derivedId = 0;
    const idFor = function () {
      return derivedId || promiseIds.get(derived) || 0;
    };
    const wrap = function (handler) {
      if (typeof handler !== "function") {
        return handler;
      }
      return function (value) {
        const id = idFor();
        if (id) {
          internalBefore(id);
        }
        try {
          return handler(value);
        } finally {
          if (id) {
            internalAfter(id);
          }
        }
      };
    };
    const derived = originalThen.call(this, wrap(onFulfilled), wrap(onRejected));
    derivedId = promiseIds.get(derived) || 0;
    return derived;
  };
}

function uninstallThenHook() {
  if (originalThen === null) {
    return;
  }
  Promise.prototype.then = originalThen;
  originalThen = null;
}

function updatePromiseHook() {
  const native = globalThis.__jsrt_async_hooks_native;
  if (!native) {
    return;
  }
  let needed = alsInstances.length > 0;
  for (const hook of hooks) {
    if (!hook.enabled) {
      continue;
    }
    if (typeof hook.callbacks.init === "function" ||
        typeof hook.callbacks.promiseResolve === "function" ||
        typeof hook.callbacks.before === "function" ||
        typeof hook.callbacks.after === "function") {
      needed = true;
      break;
    }
  }
  if (needed && !promiseHookActive) {
    native.setPromiseHook(promiseLifecycle);
    installThenHook();
    promiseHookActive = true;
  } else if (!needed && promiseHookActive) {
    native.setPromiseHook(null);
    uninstallThenHook();
    promiseHookActive = false;
  }
}

function createHook(callbacks) {
  const hook = { callbacks: callbacks || {}, enabled: false };
  hooks.push(hook);
  return {
    enable() {
      hook.enabled = true;
      updatePromiseHook();
    },
    disable() {
      hook.enabled = false;
      updatePromiseHook();
    },
  };
}

function executionAsyncId() {
  return currentAsyncId;
}

function triggerAsyncId() {
  const context = contexts.get(currentAsyncId);
  return context !== undefined ? context.trigger : 1;
}

function executionAsyncResource() {
  const context = contexts.get(currentAsyncId);
  return context !== undefined && context.resource !== undefined
    ? context.resource
    : {};
}

Object.defineProperty(globalThis, "__jsrt_async_hooks", {
  value: {
    init: internalInit,
    before: internalBefore,
    after: internalAfter,
    destroy: internalDestroy,
    executionAsyncId: function () {
      return currentAsyncId;
    },
  },
  writable: false,
  configurable: true,
  enumerable: false,
});

module.exports = {
  AsyncLocalStorage: AsyncLocalStorage,
  AsyncResource: AsyncResource,
  createHook: createHook,
  executionAsyncId: executionAsyncId,
  triggerAsyncId: triggerAsyncId,
  executionAsyncResource: executionAsyncResource,
};
