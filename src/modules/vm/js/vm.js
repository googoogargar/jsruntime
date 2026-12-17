// node:vm — execute code in the current context or in realm sandboxes.
//
// Sandboxes are backed by separate QuickJS contexts (realms) on the same
// runtime. Values cross the boundary by copy: primitives are preserved, plain
// objects go through JSON, functions are not transferable. Script-level
// differences from V8 (deleted sandbox globals, live function proxies) are
// documented in the roadmap.
"use strict";

const native = globalThis.__jsrt_vm;

const kRealm = "__jsrt_vm_realm";
const kBaseline = "__jsrt_vm_baseline";
const kOwned = "__jsrt_vm_owned";
const kExported = "__jsrt_vm_exported";

function isPrimitive(value) {
  return value === null || (typeof value !== "object" && typeof value !== "function");
}

function importValue(exported) {
  if (exported === null || typeof exported !== "object") {
    return undefined;
  }
  switch (exported.kind) {
    case "undefined":
      return undefined;
    case "null":
      return null;
    case "boolean":
    case "number":
    case "string":
      return exported.value;
    case "json":
      return JSON.parse(exported.value);
    case "function":
      /* Realm function results carry a callable proxy; snapshot entries carry
       * only a name and are handled by copyOut(). */
      return typeof exported.value === "function" ? exported.value : undefined;
    default:
      return undefined;
  }
}

function hasOwn(object, key) {
  return Object.prototype.hasOwnProperty.call(object, key);
}

function realmOf(sandbox) {
  if (sandbox === null || typeof sandbox !== "object") {
    return undefined;
  }
  return sandbox[kRealm];
}

function copyInto(realm, sandbox) {
  const owned = sandbox[kOwned] || {};
  const exported = sandbox[kExported] || {};
  const keys = Object.getOwnPropertyNames(sandbox);
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    if (key.indexOf("__jsrt_vm") === 0) {
      continue;
    }
    const value = sandbox[key];
    if (hasOwn(owned, key)) {
      if (value === exported[key]) {
        continue; /* created in the realm; keep the realm object live */
      }
      delete owned[key]; /* externally overwritten: sync into the realm */
    }
    if (isPrimitive(value)) {
      native.setGlobal(realm, key, value);
      continue;
    }
    if (typeof value === "function") {
      /* Functions reflected from the realm are call-through proxies; copying
       * them back would replace the realm original with a recursive wrapper. */
      if (value.__jsrt_vm_reflected === true) {
        continue;
      }
      native.setGlobalCallable(realm, key, value);
      continue;
    }
    /* Objects are shared with the realm through live proxies so self
     * aliases and nested writes are visible on both sides. */
    native.setGlobalRef(realm, key, value);
  }
}

function callRealmFunction(realm, name, args, construct) {
  return importValue(native.callFunction(realm, name, args, construct));
}

function copyOut(realm, sandbox, baseline) {
  const owned = sandbox[kOwned] || {};
  const exported = sandbox[kExported] || {};
  const record = function (key) {
    owned[key] = true;
    exported[key] = sandbox[key];
  };
  const snapshot = native.snapshot(realm);
  const keys = Object.keys(snapshot);
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    const sandboxDescriptor = Object.prototype.hasOwnProperty.call(sandbox, key)
      ? Object.getOwnPropertyDescriptor(sandbox, key) : undefined;
    if (sandboxDescriptor !== undefined &&
        ((!sandboxDescriptor.get && sandboxDescriptor.writable === false) ||
         (sandboxDescriptor.get && !sandboxDescriptor.set))) {
      continue;
    }
    const entryForSkip = snapshot[key];
    const isFunctionEntry = entryForSkip !== null &&
      typeof entryForSkip === "object" && entryForSkip.kind === "function";
    if ((!isFunctionEntry && hasOwn(baseline, key)) ||
        key === kRealm || key === kBaseline) {
      continue;
    }
    const entry = snapshot[key];
    if (entry !== null && typeof entry === "object" && entry.kind === "json") {
      const descriptor = Object.prototype.hasOwnProperty.call(sandbox, key)
        ? Object.getOwnPropertyDescriptor(sandbox, key) : undefined;
      if (key !== "self" &&
          (descriptor === undefined ||
           ((!descriptor.get && descriptor.writable !== false) ||
            (descriptor.get && descriptor.set)))) {
        sandbox[key] = native.snapshotObject(realm, key);
        record(key);
      }
      continue;
    }
    const existing = Object.prototype.hasOwnProperty.call(sandbox, key)
      ? sandbox[key] : undefined;
    if (existing !== null && typeof existing === "object") {
      continue; /* live proxy keeps the sandbox object in sync */
    }
    if (entry !== null && typeof entry === "object" && entry.kind === "function") {
      const name = entry.value;
      const reflected = function () {
        return callRealmFunction(realm, name, Array.prototype.slice.call(arguments), false);
      };
      const constructed = function () {
        return callRealmFunction(realm, name, Array.prototype.slice.call(arguments), true);
      };
      Object.defineProperty(reflected, "name", { value: name, configurable: true });
      Object.defineProperty(reflected, "__jsrt_vm_reflected", {
        value: true, configurable: true, enumerable: false,
      });
      Object.defineProperty(constructed, "name", { value: name, configurable: true });
      sandbox[key] = new Proxy(reflected, {
        construct: function (target, args) {
          return callRealmFunction(realm, name, args, true);
        },
        get: function (target, property) {
          const value = native.realmFnGet(realm, name, property);
          if (value !== undefined) {
            return value;
          }
          return Reflect.get(target, property);
        },
        set: function (target, property, value) {
          if (native.realmFnSet(realm, name, property, value)) {
            return true;
          }
          return Reflect.set(target, property, value);
        },
      });
      sandbox[key]._construct = constructed;
    } else if (entry !== null && typeof entry === "object" &&
               entry.kind === "json") {
      sandbox[key] = native.snapshotObject(realm, key);
    } else {
      sandbox[key] = importValue(entry);
    }
    if (!hasOwn(owned, key)) record(key);
  }
}

function isContext(sandbox) {
  return realmOf(sandbox) !== undefined;
}

function createContext(sandbox) {
  if (sandbox === undefined) {
    sandbox = {};
  }
  if (sandbox === null || typeof sandbox !== "object") {
    throw new TypeError('The "sandbox" argument must be an object');
  }
  if (isContext(sandbox)) {
    return sandbox;
  }
  const realm = native.createRealm();
  if (!realm) {
    throw new Error("Failed to create a vm context");
  }
  const baseline = native.snapshot(realm);
  Object.defineProperty(sandbox, kOwned, {
    value: {}, configurable: true, enumerable: false, writable: true,
  });
  Object.defineProperty(sandbox, kExported, {
    value: {}, configurable: true, enumerable: false, writable: true,
  });
  Object.defineProperty(sandbox, kRealm, {
    value: realm,
    configurable: true,
    enumerable: false,
    writable: false,
  });
  Object.defineProperty(sandbox, kBaseline, {
    value: baseline,
    configurable: true,
    enumerable: false,
    writable: false,
  });
  copyInto(realm, sandbox);
  return sandbox;
}

function ensureContext(sandbox) {
  if (!isContext(sandbox)) {
    throw new TypeError('The "sandbox" argument must be a vm context');
  }
  return realmOf(sandbox);
}

function runInThisContext(code, options) {
  options = options || {};
  return native.evalThis(
    String(code),
    options.filename !== undefined ? String(options.filename) : "<vm>",
    typeof options.timeout === "number" ? options.timeout : 0
  );
}

function runInContext(code, sandbox, options) {
  options = options || {};
  const realm = ensureContext(sandbox);
  copyInto(realm, sandbox);
  const exported = native.evalRealm(
    realm,
    String(code),
    options.filename !== undefined ? String(options.filename) : "<vm>",
    typeof options.timeout === "number" ? options.timeout : 0
  );
  copyOut(realm, sandbox, sandbox[kBaseline] || {});
  return importValue(exported);
}

function runInNewContext(code, sandbox, options) {
  const context = createContext(sandbox === undefined ? {} : sandbox);
  return runInContext(code, context, options);
}

class Script {
  constructor(code, options) {
    options = options || {};
    this.code = String(code);
    this._options = options;
    this.filename =
      options.filename !== undefined ? String(options.filename) : "<vm>";
    this.sourceMapURL = options.sourceMapURL !== undefined
      ? String(options.sourceMapURL) : undefined;
    this.cachedData = options.cachedData !== undefined
      ? options.cachedData : require("node:buffer").Buffer.alloc(0);
  }

  _timeout(options) {
    if (options && typeof options.timeout === "number") {
      return options.timeout;
    }
    if (typeof this._options.timeout === "number") {
      return this._options.timeout;
    }
    return 0;
  }

  runInThisContext(options) {
    options = options || {};
    return native.evalThis(
      this.code,
      options.filename !== undefined ? String(options.filename) : this.filename,
      this._timeout(options)
    );
  }

  runInContext(sandbox, options) {
    options = options || {};
    return runInContext(this.code, sandbox, {
      filename: options.filename !== undefined ? options.filename : this.filename,
      timeout: this._timeout(options),
    });
  }

  runInNewContext(sandbox, options) {
    options = options || {};
    return runInNewContext(this.code, sandbox, {
      filename: options.filename !== undefined ? options.filename : this.filename,
      timeout: this._timeout(options),
    });
  }

  createCachedData() {
    /* No bytecode cache is retained; return an empty buffer for API shape. */
    return require("node:buffer").Buffer.alloc(0);
  }
}

function compileFunction(code, params, options) {
  options = options || {};
  if (typeof code !== "string") {
    throw new TypeError('The "code" argument must be of type string');
  }
  if (params !== undefined && !Array.isArray(params)) {
    throw new TypeError('The "params" argument must be an array');
  }
  const parameters = params || [];
  for (let i = 0; i < parameters.length; i++) {
    if (typeof parameters[i] !== "string") {
      throw new TypeError("Function parameters must be strings");
    }
  }
  const source =
    "(function (" + parameters.join(",") + ") {" + code + "\n})";
  const fn = native.evalThis(
    source,
    options.filename !== undefined ? String(options.filename) : "<vm>",
    typeof options.timeout === "number" ? options.timeout : 0
  );
  if (typeof fn !== "function") {
    throw new TypeError("Failed to compile the function");
  }
  return fn;
}

module.exports = {
  Script: Script,
  createContext: createContext,
  isContext: isContext,
  runInContext: runInContext,
  runInNewContext: runInNewContext,
  runInThisContext: runInThisContext,
  compileFunction: compileFunction,
  constants: {
    DONT_CONTEXTIFY: 1,
    USE_MAIN_CONTEXT_DEFAULT_LOADER: 2,
  },
};
