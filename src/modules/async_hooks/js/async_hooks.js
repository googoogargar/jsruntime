// node:async_hooks — async resource tracking and AsyncLocalStorage.
//
// Hooks are driven by this module's AsyncResource/AsyncLocalStorage; timers and
// I/O created by other builtins do not currently emit async ids (documented).
"use strict";

let currentAsyncId = 1;
let nextAsyncId = 1;
const hooks = [];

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
    this.asyncId = ++nextAsyncId;
    this.triggerAsyncId = currentAsyncId;
    this._destroyed = false;
    notify("init", this.asyncId, this.type, this.triggerAsyncId, options && options.requireManualDestroy ? this : undefined);
  }

  runInAsyncScope(fn, thisArg, ...args) {
    const previous = currentAsyncId;
    currentAsyncId = this.asyncId;
    notify("before", this.asyncId);
    try {
      return fn.apply(thisArg, args);
    } finally {
      notify("after", this.asyncId);
      currentAsyncId = previous;
    }
  }

  emitDestroy() {
    if (this._destroyed) {
      return this;
    }
    this._destroyed = true;
    notify("destroy", this.asyncId);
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
  }

  run(store, callback, ...args) {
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
    return fn;
  }

  static snapshot() {
    const store = this._store;
    return function (callback, ...args) {
      const previous = this._store;
      this._store = store;
      try {
        return callback(...args);
      } finally {
        this._store = previous;
      }
    };
  }
}

function createHook(callbacks) {
  const hook = { callbacks: callbacks || {}, enabled: false };
  hooks.push(hook);
  return {
    enable() {
      hook.enabled = true;
    },
    disable() {
      hook.enabled = false;
    },
  };
}

function executionAsyncId() {
  return currentAsyncId;
}

function triggerAsyncId() {
  return 1;
}

function executionAsyncResource() {
  return {};
}

module.exports = {
  AsyncLocalStorage: AsyncLocalStorage,
  AsyncResource: AsyncResource,
  createHook: createHook,
  executionAsyncId: executionAsyncId,
  triggerAsyncId: triggerAsyncId,
  executionAsyncResource: executionAsyncResource,
};
