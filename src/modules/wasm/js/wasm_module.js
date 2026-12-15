// node:wasm — WebAssembly API on the WAMR interpreter (no JIT).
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

  grow(delta) {
    const previous = native.memoryGrow !== undefined
      ? native.memoryGrow(this._instanceId, Number(delta)) : -1;
    if (previous < 0) {
      throw new RuntimeError("WebAssembly.Memory.grow failed");
    }
    return previous;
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

  static customSections(module, sectionName) {
    if (!(module instanceof Module)) {
      throw new TypeError("WebAssembly.Module.customSections expects a Module");
    }
    const target = String(sectionName);
    const bytes = module._bytes;
    const sections = [];
    const state = { pos: 8 };
    while (state.pos < bytes.length) {
      const id = bytes[state.pos++];
      const size = readU32(bytes, state);
      const end = state.pos + size;
      if (id === 0) {
        const name = readName(bytes, state);
        if (name === target) {
          const data = bytes.slice(state.pos, end);
          sections.push(data.buffer.slice(data.byteOffset,
                                          data.byteOffset + data.byteLength));
        }
      }
      state.pos = end;
    }
    return sections;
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

const GLOBAL_TYPE_NAMES = { 1: "i32", 2: "i64", 3: "f32", 4: "f64" };
const GLOBAL_TYPE_IDS = { i32: 1, i64: 2, f32: 3, f64: 4 };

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
    if (this._instanceId !== undefined) {
      return native.getGlobal(this._instanceId, this._name).value;
    }
    return this._value;
  }

  set value(next) {
    if (this._instanceId !== undefined) {
      native.setGlobal(this._instanceId, this._name,
                       GLOBAL_TYPE_IDS[this._type], next);
      return;
    }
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

function boundGlobal(instanceId, name, info) {
  const global = Object.create(Global.prototype);
  global._type = GLOBAL_TYPE_NAMES[info.type];
  global._mutable = info.mutable === true;
  global._instanceId = instanceId;
  global._name = name;
  global._value = undefined;
  return global;
}

function parseWasmTables(bytes) {
  const state = { pos: 8 };
  const tableExports = [];
  const elements = [];
  const functionNames = {};
  while (state.pos < bytes.length) {
    const sectionId = bytes[state.pos++];
    const sectionSize = readU32(bytes, state);
    const sectionEnd = state.pos + sectionSize;
    if (sectionId === 7) {
      const count = readU32(bytes, state);
      for (let i = 0; i < count; i++) {
        const name = readName(bytes, state);
        const kind = bytes[state.pos++];
        const index = readU32(bytes, state);
        if (kind === 0) {
          functionNames[index] = name;
        } else if (kind === 1) {
          tableExports.push({ name: name, index: index });
        }
      }
    } else if (sectionId === 9) {
      const count = readU32(bytes, state);
      for (let i = 0; i < count; i++) {
        const flags = readU32(bytes, state);
        let tableIndex = 0;
        if (flags === 2) {
          tableIndex = readU32(bytes, state);
        }
        if (flags === 0 || flags === 2) {
          if (bytes[state.pos] === 0x41) {
            state.pos++;
            readU32(bytes, state);
            if (bytes[state.pos] === 0x0b) {
              state.pos++;
            }
          }
          const functionCount = readU32(bytes, state);
          const functions = [];
          for (let f = 0; f < functionCount; f++) {
            functions.push(readU32(bytes, state));
          }
          elements.push({ table: tableIndex, functions: functions });
        } else {
          state.pos = sectionEnd;
        }
      }
    }
    state.pos = sectionEnd;
  }
  return { tableExports: tableExports, elements: elements, functionNames: functionNames };
}

class Table {
  constructor(descriptor, value) {
    if (descriptor !== null && typeof descriptor === "object" &&
        descriptor._wasmTableId !== undefined) {
      this._tableId = descriptor._wasmTableId;
      this._instance = value;
      this._entries = descriptor.entries;
      this._element = descriptor.element;
      return;
    }
    const element = descriptor !== null && typeof descriptor === "object"
      ? descriptor.element : undefined;
    if (element !== "anyfunc" && element !== "funcref" && element !== "externref") {
      throw new TypeError("Invalid WebAssembly.Table element type");
    }
    const initialValue = descriptor !== null && typeof descriptor === "object"
      ? descriptor.initial : undefined;
    const initial = Number(initialValue) || 0;
    const maximumValue = descriptor !== null && typeof descriptor === "object"
      ? descriptor.maximum : undefined;
    const maximum = maximumValue === undefined ? undefined : Number(maximumValue);
    if (maximum !== undefined && initial > maximum) {
      throw new RangeError("WebAssembly.Table initial exceeds maximum");
    }
    this._tableId = undefined;
    this._entries = new Array(initial).fill(null);
    this._maximum = maximum;
    this._element = element;
    this._init = value;
  }

  get length() {
    if (this._tableId !== undefined) {
      return native.tableLength(this._tableId);
    }
    return this._entries.length;
  }

  get(index) {
    const position = Number(index);
    if (this._tableId !== undefined) {
      if (position < this._entries.length) {
        const entry = this._entries[position];
        if (entry !== undefined && entry !== null && this._instance !== null) {
          return this._instance.exports[entry];
        }
      }
      return native.tableGet(this._tableId, position);
    }
    return position < this._entries.length ? this._entries[position] : null;
  }

  set(index, value) {
    const position = Number(index);
    if (this._tableId !== undefined) {
      const ok = native.tableSet(this._tableId, position, value);
      if (!ok) {
        throw new RangeError("Table.set index out of bounds");
      }
      if (position < this._entries.length) {
        this._entries[position] = null;
      }
      return undefined;
    }
    if (position >= this._entries.length) {
      throw new RangeError("Table.set index out of bounds");
    }
    this._entries[position] = value;
    return undefined;
  }

  grow(delta, value) {
    const amount = Number(delta);
    const previous = this._entries.length;
    if (amount < 0 ||
        (this._maximum !== undefined && previous + amount > this._maximum)) {
      throw new RangeError("WebAssembly.Table.grow failed");
    }
    if (this._tableId !== undefined) {
      const nativePrevious = native.tableGrow(this._tableId, amount, value);
      if (nativePrevious < 0) {
        throw new RangeError("WebAssembly.Table.grow failed");
      }
      for (let i = 0; i < amount; i++) {
        this._entries.push(null);
      }
      return nativePrevious;
    }
    const init = value === undefined ? this._init : value;
    for (let i = 0; i < amount; i++) {
      this._entries.push(init === undefined ? null : init);
    }
    return previous;
  }
}

class Instance {
  constructor(module, imports) {
    if (!(module instanceof Module)) {
      throw new TypeError('The "module" argument must be a WebAssembly.Module');
    }
    this._imports = imports !== undefined && imports !== null ? imports : {};
    this._linkImports(module._bytes);
    this._id = native.instantiate(module._bytes, this._imports);
    this._linkImportedGlobals(module._bytes);
    this._module = module;
    const self = this;
    this._tables = {};
    const tableInfo = parseWasmTables(module._bytes);
    for (let i = 0; i < tableInfo.tableExports.length; i++) {
      const exported = tableInfo.tableExports[i];
      const segment = tableInfo.elements.filter(
        (entry) => entry.table === exported.index
      )[0];
      const entries = [];
      if (segment !== undefined) {
        for (let f = 0; f < segment.functions.length; f++) {
          entries.push(tableInfo.functionNames[segment.functions[f]] || null);
        }
      }
      const tableId = native.tableForExport !== undefined
        ? native.tableForExport(this._id, exported.name) : null;
      this._tables[exported.name] = new Table({
        _wasmTableId: tableId !== null && tableId !== undefined ? tableId : undefined,
        element: "anyfunc",
        entries: entries,
      }, this);
    }
    if (typeof console !== "undefined" && console.error) {
          }
    this.exports = new Proxy(
      {},
      {
        get(target, property) {
          if (typeof property !== "string") {
            return undefined;
          }
          if (self._tables[property] !== undefined) {
            return self._tables[property];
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

  _linkImportedGlobals(bytes) {
    const imports = parseWasmImports(bytes);
    for (const entry of imports) {
      if (entry.kind !== "global") {
        continue;
      }
      const namespace = this._imports[entry.module];
      const global = namespace !== undefined && namespace !== null
        ? namespace[entry.field] : undefined;
      if (global instanceof Global && global._mutable && entry.mutable) {
        global._instanceId = this._id;
        global._name = entry.field;
      }
    }
  }

  _linkImports(bytes) {
    /* Imports are linked by the native WAMR layer during instantiation. This
     * method remains as a validation pass so missing imports still report the
     * JavaScript LinkError type. */
    const imports = parseWasmImports(bytes);
    for (const entry of imports) {
      if (entry.kind === "function") {
        const namespace = this._imports[entry.module];
        const callback = namespace !== undefined && namespace !== null
          ? namespace[entry.field] : undefined;
        if (typeof callback !== "function") {
          throw new LinkError(
            "Missing import " + entry.module + "." + entry.field
          );
        }
      } else if (entry.kind === "global") {
        const namespace = this._imports[entry.module];
        const global = namespace !== undefined && namespace !== null
          ? namespace[entry.field] : undefined;
        if (!(global instanceof Global)) {
          throw new LinkError(
            "Missing global import " + entry.module + "." + entry.field
          );
        }
      } else {
        throw new LinkError(
          "Unsupported import kind for " + entry.module + "." + entry.field
        );
      }
    }
  }

  _export(name) {
    let kind = native.exportKind(this._id, name);
    if (kind === "") {
      const declared = this._module._sections.exports.filter(
        (entry) => entry.name === name
      )[0];
      if (declared !== undefined) {
        kind = declared.kind;
        if (kind === "function") {
          /* wasm3 cannot expose every declared export (e.g. functions using
           * SIMD or other unsupported features). Report that clearly instead
           * of leaving libraries such as Emscripten glue with undefined. */
          return function unsupportedExport() {
            const error = new RuntimeError(
              "WebAssembly export '" + name + "' is not supported by this runtime"
            );
            error.code = "ERR_WASM_UNSUPPORTED_EXPORT";
            throw error;
          };
        }
      }
    }
    if (kind === "function") {
      return native.makeFunction(this._id, name);
    }
    if (kind === "memory") {
      return new Memory(this._id);
    }
    if (kind === "global") {
      return boundGlobal(this._id, name, native.getGlobal(this._id, name));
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
  Table: Table,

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

  async compileStreaming(source) {
    const bytes = source !== null && typeof source === "object" &&
      typeof source.arrayBuffer === "function"
      ? Buffer.from(await source.arrayBuffer())
      : source;
    return new Module(bytes);
  },

  async instantiateStreaming(source, imports) {
    const bytes = source !== null && typeof source === "object" &&
      typeof source.arrayBuffer === "function"
      ? Buffer.from(await source.arrayBuffer())
      : source;
    return WebAssembly.instantiate(bytes, imports);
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
