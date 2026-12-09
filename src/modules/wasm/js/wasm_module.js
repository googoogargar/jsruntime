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
    this._sections = parseWasmSections(this._bytes);
  }

  static exports(module) {
    if (!(module instanceof Module)) {
      throw new TypeError("WebAssembly.Module.exports expects a Module");
    }
    return module._sections.exports;
  }

  static imports(module) {
    if (!(module instanceof Module)) {
      throw new TypeError("WebAssembly.Module.imports expects a Module");
    }
    return module._sections.imports;
  }
}

function readU32(bytes, state) {
  let result = 0;
  let shift = 0;
  let byte;
  do {
    byte = bytes[state.pos++];
    result |= (byte & 0x7f) << shift;
    shift += 7;
  } while ((byte & 0x80) !== 0 && shift < 35);
  return result >>> 0;
}

function readName(bytes, state) {
  const length = readU32(bytes, state);
  const start = state.pos;
  state.pos += length;
  return Buffer.from(bytes.buffer, bytes.byteOffset + start, length).toString("utf8");
}

function skipLimits(bytes, state) {
  const flags = readU32(bytes, state);
  readU32(bytes, state);
  if ((flags & 1) !== 0) {
    readU32(bytes, state);
  }
}

function valueTypeChar(type) {
  if (type === 0x7f) return "i";
  if (type === 0x7e) return "I";
  if (type === 0x7d) return "f";
  if (type === 0x7c) return "F";
  return "i";
}

function parseWasmImports(bytes) {
  const state = { pos: 8 };
  const types = [];
  const imports = [];
  while (state.pos < bytes.length) {
    const sectionId = bytes[state.pos++];
    const sectionSize = readU32(bytes, state);
    const sectionEnd = state.pos + sectionSize;
    if (sectionId === 1) {
      const count = readU32(bytes, state);
      for (let i = 0; i < count; i++) {
        state.pos++; // 0x60 function form
        const paramCount = readU32(bytes, state);
        const params = [];
        for (let p = 0; p < paramCount; p++) {
          params.push(bytes[state.pos++]);
        }
        const resultCount = readU32(bytes, state);
        const results = [];
        for (let r = 0; r < resultCount; r++) {
          results.push(bytes[state.pos++]);
        }
        types.push({ params: params, results: results });
      }
    } else if (sectionId === 2) {
      const count = readU32(bytes, state);
      for (let i = 0; i < count; i++) {
        const moduleName = readName(bytes, state);
        const fieldName = readName(bytes, state);
        const kind = bytes[state.pos++];
        if (kind === 0) {
          const typeIndex = readU32(bytes, state);
          imports.push({
            module: moduleName,
            field: fieldName,
            kind: "function",
            type: types[typeIndex],
          });
        } else if (kind === 1) {
          state.pos++; // element type
          skipLimits(bytes, state);
        } else if (kind === 2) {
          skipLimits(bytes, state);
        } else if (kind === 3) {
          const valueType = bytes[state.pos++];
          const mutable = bytes[state.pos++] === 1;
          imports.push({
            module: moduleName,
            field: fieldName,
            kind: "global",
            valueType: valueType,
            mutable: mutable,
          });
        } else if (kind === 4) {
          state.pos++; // tag attribute
          readU32(bytes, state); // type index
        }
      }
    }
    state.pos = sectionEnd;
  }
  return imports;
}

class Global {
  constructor(descriptor, value) {
    const type = typeof descriptor === "string" ? descriptor :
      descriptor !== null && descriptor !== undefined ? descriptor.value : undefined;
    if (type !== "i32" && type !== "i64" && type !== "f32" && type !== "f64") {
      throw new TypeError("Invalid WebAssembly.Global type");
    }
    this._type = type;
    this._mutable = descriptor !== null && typeof descriptor === "object" &&
      descriptor.mutable === true;
    this.value = value;
  }

  get value() {
    return this._value;
  }

  set value(next) {
    if (this._value !== undefined && !this._mutable) {
      throw new TypeError("WebAssembly.Global is immutable");
    }
    if (this._type === "i64") {
      this._value = BigInt(next);
    } else if (this._type === "f32" || this._type === "f64") {
      this._value = Number(next);
    } else {
      this._value = Number(next) | 0;
    }
  }

  valueOf() {
    return this._value;
  }

  toString() {
    return String(this._value);
  }
}

function parseWasmSections(bytes) {
  const state = { pos: 8 };
  const imports = [];
  const exportsList = [];
  const kindNames = ["function", "table", "memory", "global", "tag"];
  while (state.pos < bytes.length) {
    const sectionId = bytes[state.pos++];
    const sectionSize = readU32(bytes, state);
    const sectionEnd = state.pos + sectionSize;
    if (sectionId === 2) {
      const count = readU32(bytes, state);
      for (let i = 0; i < count; i++) {
        const moduleName = readName(bytes, state);
        const fieldName = readName(bytes, state);
        const kind = bytes[state.pos++];
        imports.push({
          module: moduleName,
          name: fieldName,
          kind: kindNames[kind] || "unknown",
        });
        if (kind === 0 || kind === 4) {
          readU32(bytes, state);
        } else if (kind === 1) {
          state.pos++;
          skipLimits(bytes, state);
        } else if (kind === 2) {
          skipLimits(bytes, state);
        } else if (kind === 3) {
          state.pos += 2;
        }
      }
    } else if (sectionId === 7) {
      const count = readU32(bytes, state);
      for (let i = 0; i < count; i++) {
        const name = readName(bytes, state);
        const kind = bytes[state.pos++];
        readU32(bytes, state);
        exportsList.push({ name: name, kind: kindNames[kind] || "unknown" });
      }
    }
    state.pos = sectionEnd;
  }
  return { imports: imports, exports: exportsList };
}

class Instance {
  constructor(module, imports) {
    if (!(module instanceof Module)) {
      throw new TypeError('The "module" argument must be a WebAssembly.Module');
    }
    this._imports = imports !== undefined && imports !== null ? imports : {};
    this._id = native.instantiate(module._bytes);
    this._linkImports(module._bytes);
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

  _linkImports(bytes) {
    const imports = parseWasmImports(bytes);
    for (let i = 0; i < imports.length; i++) {
      const entry = imports[i];
      if (entry.kind === "global") {
        const namespace = this._imports[entry.module];
        const global = namespace !== undefined && namespace !== null
          ? namespace[entry.field]
          : undefined;
        if (!(global instanceof Global)) {
          throw new LinkError(
            "Missing global import " + entry.module + "." + entry.field
          );
        }
        if (global._mutable && entry.mutable) {
          throw new LinkError("Mutable global imports are not supported");
        }
        native.linkGlobal(this._id, entry.module, entry.field,
                          valueTypeChar(entry.valueType), global.value);
        continue;
      }
      if (entry.kind !== "function") {
        throw new LinkError(
          "Unsupported import kind for " + entry.module + "." + entry.field
        );
      }
      const namespace = this._imports[entry.module];
      const callback = namespace !== undefined && namespace !== null
        ? namespace[entry.field]
        : undefined;
      if (typeof callback !== "function") {
        throw new LinkError(
          "Missing import " + entry.module + "." + entry.field
        );
      }
      const results = entry.type.results;
      const signature =
        (results.length > 0 ? valueTypeChar(results[0]) : "v") +
        "(" +
        entry.type.params.map(valueTypeChar).join("") +
        ")";
      native.linkImport(this._id, entry.module, entry.field, signature, callback);
    }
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
  Global: Global,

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
