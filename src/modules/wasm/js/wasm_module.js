// node:wasm — WebAssembly API on the wasm3 interpreter (no JIT).
//
// Exposes validate/compile/instantiate, Module/Instance, a Memory wrapper for
// the module's linear memory and WebAssembly error classes. Function exports
// take scalar i32/i64/f32/f64 arguments and results. Import linking (host
// functions/memories) and tables/globals are not implemented yet.
"use strict";

const { Buffer } = require("node:buffer");
const native = globalThis.__jsrt_wasm;

function toBytes(value) {
  if (Buffer.isBuffer(value)) {
    return value;
  }
  if (value instanceof Uint8Array) {
    return Buffer.from(value.buffer, value.byteOffset, value.byteLength);
  }
  if (value instanceof ArrayBuffer) {
    return Buffer.from(value);
  }
  throw new TypeError(
    "WebAssembly source must be a Buffer, typed array or ArrayBuffer"
  );
}

class CompileError extends Error {
  constructor(message) {
    super(message);
    this.name = "CompileError";
  }
}
class LinkError extends Error {
  constructor(message) {
    super(message);
    this.name = "LinkError";
  }
}
class RuntimeError extends Error {
  constructor(message) {
    super(message);
    this.name = "RuntimeError";
  }
}

class Memory {
  constructor(instanceId) {
    this._instanceId = instanceId;
  }

  get buffer() {
    const buffer = native.memoryBuffer(this._instanceId);
    return buffer === null ? new ArrayBuffer(0) : buffer;
  }

  get byteLength() {
    return native.memorySize(this._instanceId);
  }

  grow() {
    throw new CompileError("WebAssembly.Memory.grow is not supported");
  }
}

class Module {
  constructor(bytes) {
    this._bytes = toBytes(bytes);
    if (!native.validate(this._bytes)) {
      throw new CompileError("WebAssembly.Module(): Compilation failed");
    }
    this._exports = [];
  }

  static exports(module) {
    return module._exports;
  }

  static imports(module) {
    return [];
  }
}

class Instance {
  constructor(module, imports) {
    if (!(module instanceof Module)) {
      throw new TypeError('The "module" argument must be a WebAssembly.Module');
    }
    if (imports !== undefined && imports !== null) {
      const keys = Object.keys(imports);
      if (keys.length > 0) {
        throw new LinkError(
          "WebAssembly imports are not supported by this runtime yet"
        );
      }
    }
    this._id = native.instantiate(module._bytes);
    this._module = module;
    const self = this;
    this.exports = new Proxy(
      {},
      {
        get(target, property) {
          if (typeof property !== "string") {
            return undefined;
          }
          return self._export(property);
        },
        has(target, property) {
          if (typeof property !== "string") {
            return false;
          }
          return native.exportKind(self._id, property) !== "";
        },
      }
    );
  }

  _export(name) {
    const kind = native.exportKind(this._id, name);
    if (kind === "function") {
      return native.makeFunction(this._id, name);
    }
    if (kind === "memory") {
      return new Memory(this._id);
    }
    return undefined;
  }
}

const WebAssembly = {
  CompileError: CompileError,
  LinkError: LinkError,
  RuntimeError: RuntimeError,
  Module: Module,
  Instance: Instance,
  Memory: Memory,

  validate(bytes) {
    try {
      return native.validate(toBytes(bytes));
    } catch (error) {
      return false;
    }
  },

  compile(bytes) {
    return Promise.resolve(new Module(bytes));
  },

  instantiate(moduleOrBytes, imports) {
    return new Promise(function (resolve, reject) {
      try {
        const module =
          moduleOrBytes instanceof Module ? moduleOrBytes : new Module(moduleOrBytes);
        const instance = new Instance(module, imports);
        if (moduleOrBytes instanceof Module) {
          resolve(instance);
        } else {
          resolve({ module: module, instance: instance });
        }
      } catch (error) {
        reject(error);
      }
    });
  },
};

Object.defineProperty(globalThis, "WebAssembly", {
  value: WebAssembly,
  writable: true,
  configurable: true,
  enumerable: false,
});

module.exports = { WebAssembly: WebAssembly };
