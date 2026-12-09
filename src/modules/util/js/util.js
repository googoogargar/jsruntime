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

function inspectValue(value, depth, seen, options) {
  if (value !== null && typeof value === "object") {
    const custom = value[customInspectSymbol];
    if (typeof custom === "function") {
      return custom.call(value, depth, options, inspect);
    }
  }
  switch (typeof value) {
    case "string":
      return quoteString(value);
    case "number":
      return Object.is(value, -0) ? "-0" : String(value);
    case "bigint":
      return String(value) + "n";
    case "boolean":
    case "undefined":
      return String(value);
    case "symbol":
      return value.toString();
    case "function": {
      const name = value.name;
      return name ? "[Function: " + name + "]" : "[Function (anonymous)]";
    }
    default:
      break;
  }
  if (value === null) {
    return "null";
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
      output = "[ " + parts.join(", ") + " ]";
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
    if (keys.length === 0) {
      output = "{}";
    } else {
      const parts = new Array(keys.length);
      for (let i = 0; i < keys.length; i++) {
        parts[i] = keys[i] + ": " + inspectValue(value[keys[i]], depth - 1, seen, options);
      }
      output = "{ " + parts.join(", ") + " }";
    }
  }
  seen.pop();
  return output;
}

function inspect(value, options) {
  const opts = typeof options === "boolean" ? { showHidden: options } : options || {};
  const depth = opts.depth === undefined ? 2 : opts.depth;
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
  isAsyncFunction: function isAsyncFunction(value) {
    return typeof value === "function" && value.constructor && value.constructor.name === "AsyncFunction";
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
    return value instanceof Uint8Array;
  },
  isNativeError: function isNativeError(value) {
    return value instanceof Error;
  },
  isPromise: function isPromise(value) {
    return value !== null && typeof value === "object" && typeof value.then === "function";
  },
  isGeneratorFunction: function isGeneratorFunction(value) {
    return typeof value === "function" && /^function\*/.test(Function.prototype.toString.call(value));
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

module.exports = {
  format: format,
  formatWithOptions: formatWithOptions,
  inspect: inspect,
  inherits: inherits,
  promisify: promisify,
  callbackify: callbackify,
  isDeepStrictEqual: isDeepStrictEqual,
  types: types,
  deprecate: deprecate,
  debuglog: debuglog,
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
