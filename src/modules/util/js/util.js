// node:util — formatting, inspection and common helpers (Node.js-compatible
// subset). Intl-backed TextDecoder/TextEncoder and buffer.transcode live in the
// intl subproject.
"use strict";

const customInspectSymbol = Symbol.for("nodejs.util.inspect.custom");
const customPromisifySymbol = Symbol.for("nodejs.util.promisify.custom");

function quoteString(value) {
  const hasSingle = value.indexOf("'") !== -1;
  const hasDouble = value.indexOf('"') !== -1;
  const quote = hasSingle && !hasDouble ? '"' : "'";
  let escaped = "";
  for (let i = 0; i < value.length; i++) {
    const char = value[i];
    switch (char) {
      case "\\":
        escaped += "\\\\";
        break;
      case "\n":
        escaped += "\\n";
        break;
      case "\t":
        escaped += "\\t";
        break;
      case "\r":
        escaped += "\\r";
        break;
      case "\b":
        escaped += "\\b";
        break;
      case "\f":
        escaped += "\\f";
        break;
      default:
        if (char === quote) {
          escaped += "\\" + char;
        } else {
          escaped += char;
        }
    }
  }
  return quote + escaped + quote;
}

function formatNumeric(value, options) {
  const text = Object.is(value, -0) ? "-0" : String(value);
  if (options === null || typeof options !== "object" ||
      options.numericSeparator !== true) {
    return text;
  }
  const negative = text[0] === "-";
  const digits = negative ? text.slice(1) : text;
  const parts = digits.split(".");
  let whole = parts[0];
  let separated = "";
  for (let i = 0; i < whole.length; i++) {
    if (i > 0 && (whole.length - i) % 3 === 0) {
      separated += "_";
    }
    separated += whole[i];
  }
  return (negative ? "-" : "") + separated +
    (parts.length > 1 ? "." + parts[1] : "");
}

function inspectCompact(parts, open, close, options) {
  if (options !== null && typeof options === "object" && options.compact === false) {
    return open + "\n  " + parts.join(",\n  ") + "\n" + close.trimEnd();
  }
  return open + parts.join(", ") + close;
}

function inspectColor(text, code, options) {
  return options !== null && typeof options === "object" && options.colors === true
    ? "\u001b[" + code + "m" + text + "\u001b[39m"
    : text;
}

function inspectValue(value, depth, seen, options) {
  if (value !== null && typeof value === "object") {
    const custom = value[customInspectSymbol];
    if (typeof custom === "function") {
      return custom.call(value, depth, options, inspect);
    }
  }
  switch (typeof value) {
    case "string":
      return inspectColor(quoteString(value), 32, options);
    case "number":
      return inspectColor(formatNumeric(value, options) +
        (typeof value === "number" && !Number.isInteger(value) ? "" : ""), 33, options);
    case "bigint":
      return inspectColor(String(value) + "n", 33, options);
    case "boolean":
    case "undefined":
      return inspectColor(String(value), 33, options);
    case "symbol":
      return inspectColor(value.toString(), 32, options);
    case "function": {
      const name = value.name;
      return name ? "[Function: " + name + "]" : "[Function (anonymous)]";
    }
    default:
      break;
  }
  if (value === null) {
    return inspectColor("null", 1, options);
  }
  if (seen.indexOf(value) !== -1) {
    return "[Circular *1]";
  }
  const tag = Object.prototype.toString.call(value);
  if (depth < 0) {
    if (Array.isArray(value)) {
      return "[Array]";
    }
    return tag === "[object Object]" ? "[Object]" : "[" + tag.slice(8, -1) + "]";
  }
  seen.push(value);
  let output;
  if (Array.isArray(value)) {
    if (value.length === 0) {
      output = "[]";
    } else {
      const parts = new Array(value.length);
      for (let i = 0; i < value.length; i++) {
        parts[i] = inspectValue(value[i], depth - 1, seen, options);
      }
      output = inspectCompact(parts, "[ ", " ]", options);
    }
  } else if (tag === "[object Date]") {
    output = Number.isNaN(value.getTime()) ? "Invalid Date" : value.toISOString();
  } else if (tag === "[object RegExp]") {
    output = "/" + value.source + "/" + value.flags;
  } else if (tag === "[object Error]") {
    output = value.stack || String(value.name) + ": " + String(value.message);
  } else if (tag === "[object Map]") {
    const parts = [];
    for (const entry of value) {
      parts.push(
        inspectValue(entry[0], depth - 1, seen, options) +
          " => " +
          inspectValue(entry[1], depth - 1, seen, options)
      );
    }
    output = "Map(" + value.size + ") {" + (parts.length ? " " + parts.join(", ") + " " : "") + "}";
  } else if (tag === "[object Set]") {
    const parts = [];
    for (const entry of value) {
      parts.push(inspectValue(entry, depth - 1, seen, options));
    }
    output = "Set(" + value.size + ") {" + (parts.length ? " " + parts.join(", ") + " " : "") + "}";
  } else if (ArrayBuffer.isView(value) && !(value instanceof DataView)) {
    const isBuffer = value.constructor && value.constructor.name === "Buffer";
    if (isBuffer) {
      const hex = [];
      for (let i = 0; i < value.length; i++) {
        hex.push((value[i] < 16 ? "0" : "") + value[i].toString(16));
      }
      output = "<Buffer" + (hex.length ? " " + hex.join(" ") : "") + ">";
    } else {
      const parts = [];
      for (let i = 0; i < value.length; i++) {
        parts.push(String(value[i]));
      }
      output =
        (value.constructor && value.constructor.name ? value.constructor.name : "TypedArray") +
        "(" +
        value.length +
        ") [" +
        (parts.length ? " " + parts.join(", ") + " " : "") +
        "]";
    }
  } else {
    const keys = Object.keys(value);
    const showHidden = options !== null && typeof options === "object" &&
      options.showHidden === true;
    const symbols = showHidden ? Object.getOwnPropertySymbols(value) : [];
    const hidden = showHidden
      ? Object.getOwnPropertyNames(value).filter(function (name) {
          return keys.indexOf(name) === -1;
        })
      : [];
    if (keys.length === 0 && symbols.length === 0 && hidden.length === 0) {
      output = "{}";
    } else {
      const parts = new Array(keys.length + symbols.length + hidden.length);
      const getters = options !== null && typeof options === "object" &&
        options.getters === true;
      const read = function (object, key) {
        if (!getters) {
          return object[key];
        }
        const descriptor = Object.getOwnPropertyDescriptor(object, key) ||
          Object.getOwnPropertyDescriptor(Object.getPrototypeOf(object), key);
        if (descriptor !== undefined && typeof descriptor.get === "function") {
          try {
            return descriptor.get.call(object);
          } catch (error) {
            return "[Getter]";
          }
        }
        return object[key];
      };
      for (let i = 0; i < keys.length; i++) {
        parts[i] = keys[i] + ": " + inspectValue(read(value, keys[i]), depth - 1, seen, options);
      }
      for (let i = 0; i < symbols.length; i++) {
        parts[keys.length + i] = "[" + symbols[i].toString() + "]: " +
          inspectValue(read(value, symbols[i]), depth - 1, seen, options);
      }
      for (let i = 0; i < hidden.length; i++) {
        parts[keys.length + symbols.length + i] = "[" + hidden[i] + "]: " +
          inspectValue(read(value, hidden[i]), depth - 1, seen, options);
      }
      output = inspectCompact(parts, "{ ", " }", options);
    }
  }
  seen.pop();
  return output;
}


class MIMEParams {
  constructor(init) {
    this._params = new Map();
    if (init !== undefined && init !== null) {
      if (typeof init !== "string") {
        throw new TypeError("MIMEParams initializer must be a string");
      }
      for (const pair of parseMimeParams(init)) {
        this._params.set(pair[0], pair[1]);
      }
    }
  }

  delete(name) {
    this._params.delete(String(name).toLowerCase());
  }

  get(name) {
    return this._params.get(String(name).toLowerCase()) || null;
  }

  has(name) {
    return this._params.has(String(name).toLowerCase());
  }

  set(name, value) {
    this._params.set(String(name).toLowerCase(), String(value));
  }

  *entries() {
    for (const entry of this._params) {
      yield [entry[0], entry[1]];
    }
  }

  *keys() {
    for (const key of this._params.keys()) {
      yield key;
    }
  }

  *values() {
    for (const value of this._params.values()) {
      yield value;
    }
  }

  forEach(callback, thisArg) {
    for (const [key, value] of this._params) {
      callback.call(thisArg, value, key, this);
    }
  }

  toString() {
    const parts = [];
    for (const [key, value] of this._params) {
      parts.push(key + "=" + quoteMimeValue(value));
    }
    return parts.join(";");
  }
}

function parseMimeParams(text) {
  const params = [];
  for (const segment of String(text).split(";")) {
    const trimmed = segment.trim();
    if (trimmed === "") {
      continue;
    }
    const index = trimmed.indexOf("=");
    if (index <= 0) {
      continue;
    }
    const name = trimmed.slice(0, index).trim().toLowerCase();
    let value = trimmed.slice(index + 1).trim();
    if (value.length >= 2 && value[0] === '"' && value[value.length - 1] === '"') {
      value = value.slice(1, -1);
    }
    params.push([name, value]);
  }
  return params;
}

function quoteMimeValue(value) {
  if (/^[\w!#$%&'*+.^`|~-]+$/.test(value)) {
    return value;
  }
  return '"' + value.replace(/(["\\])/g, "\\$1") + '"';
}

function inspect(value, options) {
  const opts = typeof options === "boolean" ? { showHidden: options } : options || {};
  const depth = opts.depth === undefined ? 2
    : opts.depth === null ? Infinity
    : opts.depth;
  return inspectValue(value, depth, [], opts);
}
inspect.custom = customInspectSymbol;

function formatWithOptions(options, first) {
  const args = Array.prototype.slice.call(arguments, 2);
  if (typeof first !== "string" && typeof first !== "number") {
    const parts = [inspect(first, options)];
    for (let i = 0; i < args.length; i++) {
      parts.push(inspect(args[i], options));
    }
    return parts.join(" ");
  }
  const template = String(first);
  let index = 0;
  let output = "";
  for (let i = 0; i < template.length; i++) {
    if (template[i] === "%" && i + 1 < template.length) {
      const specifier = template[i + 1];
      if (specifier === "%") {
        output += "%";
        i++;
        continue;
      }
      if (index < args.length && "sdifjoOc".indexOf(specifier) !== -1) {
        const value = args[index++];
        switch (specifier) {
          case "s":
            output += typeof value === "string" ? value : String(value);
            break;
          case "d":
            output += typeof value === "bigint" ? String(value) + "n" : String(Number(value));
            break;
          case "i":
            output += String(parseInt(value, 10));
            break;
          case "f":
            output += String(parseFloat(value));
            break;
          case "j":
            try {
              output += JSON.stringify(value);
            } catch (ignored) {
              output += "[Circular]";
            }
            break;
          case "o":
          case "O":
            output += inspect(value, { depth: specifier === "O" ? 4 : 2, showHidden: true });
            break;
          case "c":
            break;
        }
        i++;
        continue;
      }
    }
    output += template[i];
  }
  for (let i = index; i < args.length; i++) {
    const value = args[i];
    output += " " + (typeof value === "string" ? value : inspect(value, options));
  }
  return output;
}

function format(first) {
  const args = Array.prototype.slice.call(arguments);
  return formatWithOptions({}, ...args);
}

function inherits(constructor, superConstructor) {
  if (typeof constructor !== "function") {
    throw new TypeError('The "constructor" argument must be of type function');
  }
  if (typeof superConstructor !== "function") {
    throw new TypeError('The "superConstructor" argument must be of type function');
  }
  Object.setPrototypeOf(constructor.prototype, superConstructor.prototype);
  constructor.super_ = superConstructor;
}

function promisify(original) {
  if (typeof original !== "function") {
    throw new TypeError('The "original" argument must be of type function');
  }
  if (original[customPromisifySymbol]) {
    return original[customPromisifySymbol];
  }
  function fn() {
    const self = this;
    const args = Array.prototype.slice.call(arguments);
    return new Promise(function (resolve, reject) {
      args.push(function (error, value) {
        if (error) {
          reject(error);
        } else {
          resolve(value);
        }
      });
      original.apply(self, args);
    });
  }
  Object.defineProperty(fn, customPromisifySymbol, {
    value: fn,
    enumerable: false,
  });
  return fn;
}
promisify.custom = customPromisifySymbol;

function callbackify(original) {
  if (typeof original !== "function") {
    throw new TypeError('The "original" argument must be of type function');
  }
  return function callbackified() {
    const args = Array.prototype.slice.call(arguments);
    const callback = args.pop();
    if (typeof callback !== "function") {
      throw new TypeError("The last argument must be of type function");
    }
    let result;
    try {
      result = original.apply(this, args);
    } catch (error) {
      return process.nextTick(callback, error);
    }
    Promise.resolve(result).then(
      function (value) {
        process.nextTick(callback, null, value);
      },
      function (error) {
        process.nextTick(callback, error);
      }
    );
  };
}

function isDeepStrictEqual(a, b) {
  const seen = new Map();
  function equal(x, y) {
    if (Object.is(x, y)) {
      return true;
    }
    if (x === null || y === null || typeof x !== "object" || typeof y !== "object") {
      return false;
    }
    if (Object.getPrototypeOf(x) !== Object.getPrototypeOf(y)) {
      return false;
    }
    if (seen.has(x)) {
      return seen.get(x) === y;
    }
    seen.set(x, y);
    if (Array.isArray(x)) {
      if (x.length !== y.length) {
        return false;
      }
      for (let i = 0; i < x.length; i++) {
        if (!equal(x[i], y[i])) {
          return false;
        }
      }
      return true;
    }
    if (x instanceof Date) {
      return x.getTime() === y.getTime();
    }
    if (x instanceof RegExp) {
      return x.source === y.source && x.flags === y.flags;
    }
    if (x instanceof Map) {
      if (x.size !== y.size) {
        return false;
      }
      for (const entry of x) {
        if (!y.has(entry[0]) || !equal(entry[1], y.get(entry[0]))) {
          return false;
        }
      }
      return true;
    }
    if (x instanceof Set) {
      if (x.size !== y.size) {
        return false;
      }
      for (const entry of x) {
        if (!y.has(entry)) {
          return false;
        }
      }
      return true;
    }
    if (ArrayBuffer.isView(x)) {
      if (x.length !== y.length) {
        return false;
      }
      for (let i = 0; i < x.length; i++) {
        if (!Object.is(x[i], y[i])) {
          return false;
        }
      }
      return true;
    }
    const keys = Reflect.ownKeys(x);
    const otherKeys = Reflect.ownKeys(y);
    if (keys.length !== otherKeys.length) {
      return false;
    }
    for (const key of keys) {
      if (!Object.prototype.propertyIsEnumerable.call(x, key)) {
        continue;
      }
      if (!Object.prototype.propertyIsEnumerable.call(y, key)) {
        return false;
      }
      if (!equal(x[key], y[key])) {
        return false;
      }
    }
    return true;
  }
  return equal(a, b);
}

const types = {
  isAnyArrayBuffer: function isAnyArrayBuffer(value) {
    return value instanceof ArrayBuffer || (typeof SharedArrayBuffer !== "undefined" && value instanceof SharedArrayBuffer);
  },
  isArrayBuffer: function isArrayBuffer(value) {
    return value instanceof ArrayBuffer;
  },
  isArrayBufferView: function isArrayBufferView(value) {
    return ArrayBuffer.isView(value);
  },
  isUint8ClampedArray: function isUint8ClampedArray(value) {
    return typeof Uint8ClampedArray !== "undefined" &&
      value instanceof Uint8ClampedArray;
  },
  isAsyncFunction: function isAsyncFunction(value) {
    return typeof value === "function" && value.constructor && value.constructor.name === "AsyncFunction";
  },
  isError: function isError(value) {
    return value instanceof Error;
  },
  isDate: function isDate(value) {
    return Object.prototype.toString.call(value) === "[object Date]";
  },
  isMap: function isMap(value) {
    return Object.prototype.toString.call(value) === "[object Map]";
  },
  isSet: function isSet(value) {
    return Object.prototype.toString.call(value) === "[object Set]";
  },
  isRegExp: function isRegExp(value) {
    return Object.prototype.toString.call(value) === "[object RegExp]";
  },
  isTypedArray: function isTypedArray(value) {
    return ArrayBuffer.isView(value) && !(value instanceof DataView);
  },
  isUint8Array: function isUint8Array(value) {
    return value instanceof Uint8Array && !isUint8ClampedArray(value);
  },
  isUint8ClampedArray: function isUint8ClampedArray(value) {
    return typeof Uint8ClampedArray !== "undefined" &&
      value instanceof Uint8ClampedArray;
  },
  isUint16Array: function isUint16Array(value) {
    return value instanceof Uint16Array;
  },
  isUint32Array: function isUint32Array(value) {
    return value instanceof Uint32Array;
  },
  isNativeError: function isNativeError(value) {
    return value instanceof Error;
  },
  MIMEParams: MIMEParams,
  isModuleNamespaceObject: function isModuleNamespaceObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Module]";
  },
  isPromise: function isPromise(value) {
    return value !== null && typeof value === "object" && typeof value.then === "function";
  },
  isGeneratorFunction: function isGeneratorFunction(value) {
    return typeof value === "function" && /^function\*/.test(Function.prototype.toString.call(value));
  },
  isArgumentsObject: function isArgumentsObject(value) {
    return Object.prototype.toString.call(value) === "[object Arguments]";
  },
  isBigInt64Array: function isBigInt64Array(value) {
    return typeof BigInt64Array !== "undefined" && value instanceof BigInt64Array;
  },
  isBigUint64Array: function isBigUint64Array(value) {
    return typeof BigUint64Array !== "undefined" && value instanceof BigUint64Array;
  },
  isBooleanObject: function isBooleanObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Boolean]";
  },
  isBoxedPrimitive: function isBoxedPrimitive(value) {
    if (value === null || typeof value !== "object") {
      return false;
    }
    const tag = Object.prototype.toString.call(value);
    return tag === "[object Boolean]" || tag === "[object Number]" ||
      tag === "[object String]" || tag === "[object Symbol]" ||
      tag === "[object BigInt]";
  },
  isDataView: function isDataView(value) {
    return value instanceof DataView;
  },
  isFloat32Array: function isFloat32Array(value) {
    return value instanceof Float32Array;
  },
  isFloat64Array: function isFloat64Array(value) {
    return value instanceof Float64Array;
  },
  isGeneratorObject: function isGeneratorObject(value) {
    return Object.prototype.toString.call(value) === "[object Generator]";
  },
  isInt8Array: function isInt8Array(value) {
    return value instanceof Int8Array;
  },
  isInt16Array: function isInt16Array(value) {
    return value instanceof Int16Array;
  },
  isInt32Array: function isInt32Array(value) {
    return value instanceof Int32Array;
  },
  isKeyObject: function isKeyObject(value) {
    return value !== null && typeof value === "object" &&
      value.constructor !== undefined && value.constructor.name === "KeyObject" &&
      typeof value.type === "string";
  },
  isCryptoKey: function isCryptoKey(value) {
    return value !== null && typeof value === "object" &&
      value._material !== undefined && value.algorithm !== undefined &&
      typeof value.type === "string";
  },
  isExternal: function isExternal() {
    return false;
  },
  isProxy: function isProxy() {
    return false;
  },
  isNumberObject: function isNumberObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Number]";
  },
  isStringObject: function isStringObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object String]";
  },
  isSymbolObject: function isSymbolObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Symbol]";
  },
  isWeakRef: function isWeakRef(value) {
    return typeof WeakRef !== "undefined" && value instanceof WeakRef;
  },
  isFinalizationRegistry: function isFinalizationRegistry(value) {
    return typeof FinalizationRegistry !== "undefined" &&
      value instanceof FinalizationRegistry;
  },
  isMapIterator: function isMapIterator(value) {
    return Object.prototype.toString.call(value) === "[object Map Iterator]";
  },
  isSetIterator: function isSetIterator(value) {
    return Object.prototype.toString.call(value) === "[object Set Iterator]";
  },
  isWeakMap: function isWeakMap(value) {
    return value instanceof WeakMap;
  },
  isWeakSet: function isWeakSet(value) {
    return value instanceof WeakSet;
  },
  isArgumentsObject: function isArgumentsObject(value) {
    return Object.prototype.toString.call(value) === "[object Arguments]";
  },
  isDataView: function isDataView(value) {
    return typeof DataView !== "undefined" && value instanceof DataView;
  },
  isInt8Array: function isInt8Array(value) {
    return typeof Int8Array !== "undefined" && value instanceof Int8Array;
  },
  isInt16Array: function isInt16Array(value) {
    return typeof Int16Array !== "undefined" && value instanceof Int16Array;
  },
  isInt32Array: function isInt32Array(value) {
    return typeof Int32Array !== "undefined" && value instanceof Int32Array;
  },
  isUint8ClampedArray: function isUint8ClampedArray(value) {
    return typeof Uint8ClampedArray !== "undefined" && value instanceof Uint8ClampedArray;
  },
  isUint16Array: function isUint16Array(value) {
    return typeof Uint16Array !== "undefined" && value instanceof Uint16Array;
  },
  isUint32Array: function isUint32Array(value) {
    return typeof Uint32Array !== "undefined" && value instanceof Uint32Array;
  },
  isFloat32Array: function isFloat32Array(value) {
    return typeof Float32Array !== "undefined" && value instanceof Float32Array;
  },
  isFloat64Array: function isFloat64Array(value) {
    return typeof Float64Array !== "undefined" && value instanceof Float64Array;
  },
  isBigInt64Array: function isBigInt64Array(value) {
    return typeof BigInt64Array !== "undefined" && value instanceof BigInt64Array;
  },
  isBigUint64Array: function isBigUint64Array(value) {
    return typeof BigUint64Array !== "undefined" && value instanceof BigUint64Array;
  },
  isWeakMap: function isWeakMap(value) {
    return typeof WeakMap !== "undefined" && value instanceof WeakMap;
  },
  isWeakSet: function isWeakSet(value) {
    return typeof WeakSet !== "undefined" && value instanceof WeakSet;
  },
  isNumberObject: function isNumberObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Number]";
  },
  isStringObject: function isStringObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object String]";
  },
  isBooleanObject: function isBooleanObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Boolean]";
  },
  isSymbolObject: function isSymbolObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object Symbol]";
  },
  isBigIntObject: function isBigIntObject(value) {
    return value !== null && typeof value === "object" &&
      Object.prototype.toString.call(value) === "[object BigInt]";
  },
  isBoxedPrimitive: function isBoxedPrimitive(value) {
    return types.isNumberObject(value) || types.isStringObject(value) ||
      types.isBooleanObject(value) || types.isSymbolObject(value) ||
      types.isBigIntObject(value);
  },
  isKeyObject: function isKeyObject(value) {
    return value !== null && typeof value === "object" &&
      value.constructor !== undefined && value.constructor.name === "KeyObject" &&
      typeof value.type === "string";
  },
  isCryptoKey: function isCryptoKey(value) {
    return value !== null && typeof value === "object" &&
      value.algorithm !== undefined && value.extractable !== undefined &&
      Array.isArray(value.usages) && value._material !== undefined;
  },
};

function deprecate(fn, message) {
  let warned = false;
  function wrapper() {
    if (!warned) {
      warned = true;
      try {
        process.emitWarning(message);
      } catch (ignored) {
        /* process unavailable: deprecation warnings are best effort */
      }
    }
    return fn.apply(this, arguments);
  }
  return wrapper;
}

function debuglog() {
  return function noop() {};
}


/* ------------------------------------------------------------------------- */
/* util.parseArgs                                                            */
/* ------------------------------------------------------------------------- */

function parseArgsError(code, message) {
  const error = new TypeError(message);
  error.code = code;
  return error;
}

function parseArgs(config) {
  config = config || {};
  const args = config.args !== undefined ? config.args : process.argv.slice(2);
  const options = config.options || {};
  const strict = config.strict !== false;
  const allowPositionals = config.allowPositionals === true;
  const wantTokens = config.tokens === true;
  const values = Object.create(null);
  const positionals = [];
  const tokens = [];
  const shorts = Object.create(null);

  for (const name of Object.keys(options)) {
    const option = options[name] || {};
    values[name] = option.multiple
      ? option.default !== undefined ? option.default.slice() : []
      : option.default;
    if (option.short !== undefined) {
      shorts[String(option.short)] = name;
    }
  }

  function store(name, value, rawName, index) {
    const option = options[name];
    if (option === undefined) {
      if (strict) {
        throw parseArgsError("ERR_PARSE_ARGS_UNKNOWN_OPTION",
                             "Unknown option '" + rawName + "'");
      }
      values[name] = value;
      return;
    }
    if (option.type === "boolean") {
      if (typeof value !== "boolean") {
        throw parseArgsError("ERR_PARSE_ARGS_INVALID_OPTION_VALUE",
                             "Option '" + rawName + "' does not take a value");
      }
    } else if (typeof value !== "string") {
      throw parseArgsError("ERR_PARSE_ARGS_INVALID_OPTION_VALUE",
                           "Option '" + rawName + "' requires a value");
    }
    if (option.multiple) {
      values[name].push(value);
    } else {
      if (values[name] !== undefined && strict) {
        throw parseArgsError("ERR_PARSE_ARGS_INVALID_OPTION_VALUE",
                             "Option '" + rawName + "' cannot be used multiple times");
      }
      values[name] = value;
    }
    if (wantTokens) {
      tokens.push({ kind: "option", name: name, rawName: rawName, value: value, index: index });
    }
  }

  function takeValue(name, rawName, index, inlineValue) {
    const option = options[name];
    if (option !== undefined && option.type === "boolean") {
      if (inlineValue !== undefined) {
        store(name, inlineValue === "true", rawName, index);
      } else {
        store(name, true, rawName, index);
      }
      return index;
    }
    let value = inlineValue;
    if (value === undefined) {
      if (index + 1 >= args.length) {
        throw parseArgsError("ERR_PARSE_ARGS_INVALID_OPTION_VALUE",
                             "Option '" + rawName + "' requires a value");
      }
      value = args[++index];
    }
    store(name, String(value), rawName, index);
    return index;
  }

  for (let i = 0; i < args.length; i++) {
    const argument = String(args[i]);
    if (argument === "--") {
      for (let rest = i + 1; rest < args.length; rest++) {
        if (!allowPositionals && strict) {
          throw parseArgsError("ERR_PARSE_ARGS_UNEXPECTED_POSITIONAL",
                               "Unexpected argument '" + args[rest] + "'");
        }
        positionals.push(String(args[rest]));
        if (wantTokens) {
          tokens.push({ kind: "positional", value: String(args[rest]), index: rest });
        }
      }
      break;
    }
    if (argument.slice(0, 2) === "--") {
      const body = argument.slice(2);
      const eq = body.indexOf("=");
      const rawName = eq === -1 ? body : body.slice(0, eq);
      const inline = eq === -1 ? undefined : body.slice(eq + 1);
      if (rawName.slice(0, 3) === "no-") {
        const positive = rawName.slice(3);
        const option = options[positive];
        if (option !== undefined && option.type === "boolean") {
          if (inline !== undefined) {
            throw parseArgsError("ERR_PARSE_ARGS_INVALID_OPTION_VALUE",
                                 "Option '--" + rawName + "' does not take a value");
          }
          store(positive, false, "--" + rawName, i);
          continue;
        }
      }
      if (options[rawName] === undefined && strict) {
        throw parseArgsError("ERR_PARSE_ARGS_UNKNOWN_OPTION",
                             "Unknown option '--" + rawName + "'");
      }
      i = takeValue(rawName, "--" + rawName, i, inline);
      continue;
    }
    if (argument.slice(0, 1) === "-" && argument.length > 1) {
      const letters = argument.slice(1);
      for (let j = 0; j < letters.length; j++) {
        const letter = letters[j];
        const name = shorts[letter];
        if (name === undefined) {
          if (strict) {
            throw parseArgsError("ERR_PARSE_ARGS_UNKNOWN_OPTION",
                                 "Unknown option '-" + letter + "'");
          }
          continue;
        }
        if (options[name].type === "boolean") {
          store(name, true, "-" + letter, i);
          continue;
        }
        const remainder = letters.slice(j + 1);
        i = takeValue(name, "-" + letter, i,
                      remainder.startsWith("=") ? remainder.slice(1)
                                                : remainder.length > 0 ? remainder : undefined);
        break;
      }
      continue;
    }
    if (!allowPositionals && strict) {
      throw parseArgsError("ERR_PARSE_ARGS_UNEXPECTED_POSITIONAL",
                           "Unexpected argument '" + argument + "'");
    }
    positionals.push(argument);
    if (wantTokens) {
      tokens.push({ kind: "positional", value: argument, index: i });
    }
  }

  const result = { values: values, positionals: positionals };
  if (wantTokens) {
    result.tokens = tokens;
  }
  return result;
}


/* ------------------------------------------------------------------------- */
/* util.parseEnv                                                             */
/* ------------------------------------------------------------------------- */

function parseEnv(content) {
  const values = Object.create(null);
  const lines = String(content).split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    let text = lines[i].trim();
    if (text === "" || text.slice(0, 1) === "#") {
      continue;
    }
    if (text.slice(0, 7) === "export ") {
      text = text.slice(7).trim();
    }
    const separator = text.indexOf("=");
    if (separator <= 0) {
      continue;
    }
    const key = text.slice(0, separator).trim();
    let raw = text.slice(separator + 1).trim();
    let value;
    if (raw.length >= 2 && raw[0] === '"' && raw[raw.length - 1] === '"') {
      value = raw.slice(1, -1)
        .replace(/\\n/g, "\n")
        .replace(/\\r/g, "\r")
        .replace(/\\t/g, "\t")
        .replace(/\\"/g, '"')
        .replace(/\\\\/g, "\\");
    } else if (raw.length >= 2 && raw[0] === "'" && raw[raw.length - 1] === "'") {
      value = raw.slice(1, -1);
    } else {
      const comment = raw.indexOf(" #");
      if (comment !== -1) {
        raw = raw.slice(0, comment).trim();
      }
      value = raw;
    }
    if (key.length > 0) {
      values[key] = value;
    }
  }
  return values;
}


/* ------------------------------------------------------------------------- */
/* System error helpers                                                      */
/* ------------------------------------------------------------------------- */

const SYSTEM_ERROR_MESSAGES = {
  E2BIG: "argument list too long",
  EACCES: "permission denied",
  EADDRINUSE: "address already in use",
  EADDRNOTAVAIL: "address not available",
  EAFNOSUPPORT: "address family not supported",
  EAGAIN: "resource temporarily unavailable",
  EBADF: "bad file descriptor",
  EBUSY: "resource busy or locked",
  ECANCELED: "operation canceled",
  ECHILD: "no child processes",
  ECONNABORTED: "software caused connection abort",
  ECONNREFUSED: "connection refused",
  ECONNRESET: "connection reset by peer",
  EDEADLK: "resource deadlock avoided",
  EDESTADDRREQ: "destination address required",
  EDOM: "domain error",
  EEXIST: "file already exists",
  EFAULT: "bad address",
  EFBIG: "file too large",
  EHOSTUNREACH: "host is unreachable",
  EINTR: "interrupted system call",
  EINVAL: "invalid argument",
  EIO: "i/o error",
  EISDIR: "illegal operation on a directory",
  ELOOP: "too many symbolic links encountered",
  EMFILE: "too many open files",
  EMLINK: "too many links",
  EMSGSIZE: "message too long",
  ENAMETOOLONG: "name too long",
  ENETDOWN: "network is down",
  ENETUNREACH: "network is unreachable",
  ENFILE: "too many open files in system",
  ENOBUFS: "no buffer space available",
  ENODEV: "no such device",
  ENOENT: "no such file or directory",
  ENOEXEC: "exec format error",
  ENOLCK: "no locks available",
  ENOMEM: "not enough memory",
  ENOSPC: "no space left on device",
  ENOSYS: "function not implemented",
  ENOTDIR: "not a directory",
  ENOTEMPTY: "directory not empty",
  ENOTSUP: "operation not supported",
  ENOTTY: "inappropriate ioctl for device",
  ENXIO: "no such device or address",
  EOPNOTSUPP: "operation not supported",
  EOVERFLOW: "value too large for defined data type",
  EPERM: "operation not permitted",
  EPIPE: "broken pipe",
  EPROTO: "protocol error",
  EPROTONOSUPPORT: "protocol not supported",
  EPROTOTYPE: "protocol wrong type for socket",
  ERANGE: "result too large",
  EROFS: "read-only file system",
  ESPIPE: "invalid seek",
  ESRCH: "no such process",
  ETIMEDOUT: "connection timed out",
  ETXTBSY: "text file is busy",
  EXDEV: "cross-device link not permitted",
};

function errnoLookup(errno) {
  const value = Number(errno);
  if (!Number.isInteger(value)) {
    const error = new TypeError('The "errno" argument must be an integer');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const names = require("node:os").constants.errno;
  for (const name of Object.keys(names)) {
    if (names[name] === value) {
      return name;
    }
  }
  return null;
}

function getSystemErrorName(errno) {
  const name = errnoLookup(errno);
  return name === null ? "Unknown system error" : name;
}

function getSystemErrorMessage(errno) {
  const name = errnoLookup(errno);
  if (name === null) {
    return "Unknown system error";
  }
  return SYSTEM_ERROR_MESSAGES[name] || name;
}

function getSystemErrorMap() {
  const map = new Map();
  const names = require("node:os").constants.errno;
  for (const name of Object.keys(names)) {
    map.set(names[name], [name, SYSTEM_ERROR_MESSAGES[name] || name]);
  }
  return map;
}


/* ------------------------------------------------------------------------- */
/* styleText                                                                 */
/* ------------------------------------------------------------------------- */

const STYLE_CODES = {
  reset: [0, 0],
  bold: [1, 22],
  dim: [2, 22],
  italic: [3, 23],
  underline: [4, 24],
  blink: [5, 25],
  inverse: [7, 27],
  hidden: [8, 28],
  strikethrough: [9, 29],
  black: [30, 39],
  red: [31, 39],
  green: [32, 39],
  yellow: [33, 39],
  blue: [34, 39],
  magenta: [35, 39],
  cyan: [36, 39],
  white: [37, 39],
  gray: [90, 39],
  grey: [90, 39],
  blackBright: [90, 39],
  redBright: [91, 39],
  greenBright: [92, 39],
  yellowBright: [93, 39],
  blueBright: [94, 39],
  magentaBright: [95, 39],
  cyanBright: [96, 39],
  whiteBright: [97, 39],
  bgBlack: [40, 49],
  bgRed: [41, 49],
  bgGreen: [42, 49],
  bgYellow: [43, 49],
  bgBlue: [44, 49],
  bgMagenta: [45, 49],
  bgCyan: [46, 49],
  bgWhite: [47, 49],
  bgGray: [100, 49],
  bgGrey: [100, 49],
  bgBlackBright: [100, 49],
  bgRedBright: [101, 49],
  bgGreenBright: [102, 49],
  bgYellowBright: [103, 49],
  bgBlueBright: [104, 49],
  bgMagentaBright: [105, 49],
  bgCyanBright: [106, 49],
  bgWhiteBright: [107, 49],
};

function styleText(format, text) {
  const formats = Array.isArray(format) ? format : [format];
  if (formats.length === 0) {
    return String(text);
  }
  const open = [];
  const close = [];
  for (const entry of formats) {
    const name = String(entry);
    const codes = STYLE_CODES[name];
    if (codes === undefined) {
      const error = new TypeError("Unknown style: " + name);
      error.code = "ERR_INVALID_ARG_VALUE";
      throw error;
    }
    open.push(codes[0]);
    close.unshift(codes[1]);
  }
  return "\u001b[" + open.join(";") + "m" + String(text) +
    "\u001b[" + close.join(";") + "m";
}


/* ------------------------------------------------------------------------- */
/* Abort helpers                                                             */
/* ------------------------------------------------------------------------- */

function abortError(reason) {
  const error = new Error("The operation was aborted");
  error.name = "AbortError";
  error.code = "ABORT_ERR";
  if (reason !== undefined) {
    error.cause = reason;
  }
  return error;
}

function aborted(signal, resource) {
  if (signal === null || signal === undefined ||
      typeof signal.aborted !== "boolean" ||
      typeof signal.addEventListener !== "function") {
    return Promise.reject(invalidArg("signal", "AbortSignal", signal));
  }
  if (signal.aborted) {
    const error = abortError(signal.reason);
    if (resource !== undefined) {
      error.cause = resource;
    }
    return Promise.reject(error);
  }
  return new Promise((resolve, reject) => {
    signal.addEventListener("abort", () => {
      const error = abortError(signal.reason);
      if (resource !== undefined) {
        error.cause = resource;
      }
      reject(error);
    }, { once: true });
  });
}

function transferableAbortSignal(signal) {
  if (signal === null || signal === undefined ||
      typeof signal.aborted !== "boolean" ||
      typeof signal.addEventListener !== "function") {
    throw invalidArg("signal", "AbortSignal", signal);
  }
  return signal;
}

function transferableAbortController() {
  return new AbortController();
}


/* ------------------------------------------------------------------------- */
/* getCallSites                                                              */
/* ------------------------------------------------------------------------- */

const kVtControlCharacters =
  /[\u001b\u009b]\[[0-?]*[ -/]*[@-~]|\u001b\][^\u0007\u001b]*(?:\u0007|\u001b\\)|[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f-\u009f]/g;

function stripVTControlCharacters(value) {
  if (typeof value !== "string") {
    const error = new TypeError('The "str" argument must be of type string');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  return value.replace(kVtControlCharacters, "");
}

function getCallSites(frames, options) {
  void options;
  const limit = frames === undefined ? 10 : Number(frames);
  if (!Number.isInteger(limit) || limit < 1) {
    const error = new RangeError('The value of "frames" is out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  const stack = String(new Error().stack || "").split("\n").slice(1);
  const sites = [];
  for (const line of stack) {
    if (sites.length >= limit) {
      break;
    }
    const match = line.match(/^\s*at\s+(?:(.*?)\s+\()?(.*?):(\d+):(\d+)\)?\s*$/);
    if (match === null) {
      continue;
    }
    sites.push({
      functionName: match[1] || null,
      scriptId: "0",
      scriptName: match[2],
      lineNumber: Number(match[3]),
      columnNumber: Number(match[4]),
    });
  }
  return sites;
}

function mixin(target, source) {
  if (target === null || target === undefined ||
      (typeof target !== "object" && typeof target !== "function")) {
    const error = new TypeError("mixin target must be an object");
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const names = Object.getOwnPropertyNames(source);
  for (const name of names) {
    if (name === "constructor") {
      continue;
    }
    const descriptor = Object.getOwnPropertyDescriptor(source, name);
    Object.defineProperty(target, name, descriptor);
  }
  return target;
}

function toUSVString(value) {
  return String(value).replace(/[\uD800-\uDBFF](?![\uDC00-\uDFFF])|(?:^[\uDC00-\uDFFF])|([\uD800-\uDBFF])([\uDC00-\uDFFF])/g,
    function (match, high, low) {
      return high !== undefined ? match : "\uFFFD";
    });
}

module.exports = {
  format: format,
  formatWithOptions: formatWithOptions,
  inspect: inspect,
  inherits: inherits,
  mixin: mixin,
  toUSVString: toUSVString,
  promisify: promisify,
  callbackify: callbackify,
  isDeepStrictEqual: isDeepStrictEqual,
  types: types,
  deprecate: deprecate,
  debuglog: debuglog,
  parseArgs: parseArgs,
  parseEnv: parseEnv,
  getSystemErrorName: getSystemErrorName,
  getSystemErrorMessage: getSystemErrorMessage,
  getSystemErrorMap: getSystemErrorMap,
  styleText: styleText,
  stripVTControlCharacters: stripVTControlCharacters,
  getCallSites: getCallSites,
  MIMEParams: MIMEParams,
  aborted: aborted,
  transferableAbortSignal: transferableAbortSignal,
  transferableAbortController: transferableAbortController,
};

/* TextDecoder/TextEncoder live in the intl subproject (JNI-backed); the
 * getters keep util loadable without touching the Java runtime. */
Object.defineProperty(module.exports, "TextDecoder", {
  configurable: true,
  enumerable: true,
  get: function () {
    return require("node:intl").TextDecoder;
  },
});
Object.defineProperty(module.exports, "TextEncoder", {
  configurable: true,
  enumerable: true,
  get: function () {
    return require("node:intl").TextEncoder;
  },
});
