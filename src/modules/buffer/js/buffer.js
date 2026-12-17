// node:buffer — Buffer implementation on top of Uint8Array.
//
// Encodings: utf8/utf-8, utf16le/ucs2/ucs-2, latin1/binary, ascii, hex,
// base64, base64url. Numeric read/write helpers cover the common integer and
// float variants (BigInt variants are not implemented yet).
"use strict";

const kMaxLength = 2147483647;

const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const B64URL = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

function makeError(code, message, ErrorType) {
  const error = new (ErrorType || Error)(message);
  error.code = code;
  return error;
}

function invalidArg(name, expected, actual) {
  return makeError(
    "ERR_INVALID_ARG_TYPE",
    'The "' + name + '" argument must be of type ' + expected + ". Received " +
      (actual === null ? "null" : "type " + typeof actual),
    TypeError
  );
}

function outOfRange(name, range, value) {
  return makeError(
    "ERR_OUT_OF_RANGE",
    'The value of "' + name + '" is out of range. It must be ' + range +
      ". Received " + String(value),
    RangeError
  );
}

function normalizeEncoding(encoding) {
  if (encoding === undefined || encoding === null) {
    return "utf8";
  }
  const lowered = String(encoding).toLowerCase();
  switch (lowered) {
    case "utf8":
    case "utf-8":
      return "utf8";
    case "utf16le":
    case "utf-16le":
    case "ucs2":
    case "ucs-2":
      return "utf16le";
    case "latin1":
    case "binary":
      return "latin1";
    case "ascii":
      return "ascii";
    case "hex":
      return "hex";
    case "base64":
      return "base64";
    case "base64url":
      return "base64url";
    default:
      throw makeError(
        "ERR_UNKNOWN_ENCODING",
        "Unknown encoding: " + encoding,
        TypeError
      );
  }
}

/* ------------------------------------------------------------------------- */
/* String <-> bytes                                                           */
/* ------------------------------------------------------------------------- */

function utf8ToBytes(string) {
  const bytes = [];
  for (let i = 0; i < string.length; i++) {
    let code = string.charCodeAt(i);
    if (code >= 0xd800 && code <= 0xdbff && i + 1 < string.length) {
      const next = string.charCodeAt(i + 1);
      if (next >= 0xdc00 && next <= 0xdfff) {
        code = 0x10000 + ((code - 0xd800) << 10) + (next - 0xdc00);
        i++;
      }
    }
    if (code < 0x80) {
      bytes.push(code);
    } else if (code < 0x800) {
      bytes.push(0xc0 | (code >> 6), 0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
      bytes.push(
        0xe0 | (code >> 12),
        0x80 | ((code >> 6) & 0x3f),
        0x80 | (code & 0x3f)
      );
    } else {
      bytes.push(
        0xf0 | (code >> 18),
        0x80 | ((code >> 12) & 0x3f),
        0x80 | ((code >> 6) & 0x3f),
        0x80 | (code & 0x3f)
      );
    }
  }
  return bytes;
}

function utf8FromBytes(bytes, start, end) {
  let out = "";
  let i = start;
  while (i < end) {
    const first = bytes[i++];
    if (first < 0x80) {
      out += String.fromCharCode(first);
    } else if (first >= 0xc2 && first <= 0xdf) {
      if (i < end && (bytes[i] & 0xc0) === 0x80) {
        out += String.fromCharCode(((first & 0x1f) << 6) | (bytes[i++] & 0x3f));
      } else {
        out += "\ufffd";
      }
    } else if (first >= 0xe0 && first <= 0xef) {
      const second_min = first === 0xe0 ? 0xa0 : 0x80;
      const second_max = first === 0xed ? 0x9f : 0xbf;
      let continuations = 0;
      if (i < end && bytes[i] >= second_min && bytes[i] <= second_max) {
        continuations = 1;
        if (i + 1 < end && (bytes[i + 1] & 0xc0) === 0x80) {
          continuations = 2;
        }
      }
      if (continuations === 2) {
        const code =
          ((first & 0x0f) << 12) |
          ((bytes[i] & 0x3f) << 6) |
          (bytes[i + 1] & 0x3f);
        i += 2;
        if (code < 0x800 || (code >= 0xd800 && code <= 0xdfff)) {
          out += "\ufffd";
        } else {
          out += String.fromCharCode(code);
        }
      } else {
        /* Node.js replaces the maximal subpart with a single U+FFFD. */
        i += continuations;
        out += "\ufffd";
      }
    } else if (first >= 0xf0 && first <= 0xf4) {
      const second_min = first === 0xf0 ? 0x90 : 0x80;
      const second_max = first === 0xf4 ? 0x8f : 0xbf;
      let continuations = 0;
      if (i < end && bytes[i] >= second_min && bytes[i] <= second_max) {
        continuations = 1;
        if (i + 1 < end && (bytes[i + 1] & 0xc0) === 0x80) {
          continuations = 2;
          if (i + 2 < end && (bytes[i + 2] & 0xc0) === 0x80) {
            continuations = 3;
          }
        }
      }
      if (continuations === 3) {
        const code =
          ((first & 0x07) << 18) |
          ((bytes[i] & 0x3f) << 12) |
          ((bytes[i + 1] & 0x3f) << 6) |
          (bytes[i + 2] & 0x3f);
        i += 3;
        if (code < 0x10000 || code > 0x10ffff) {
          out += "\ufffd";
        } else {
          const adjusted = code - 0x10000;
          out += String.fromCharCode(
            0xd800 + (adjusted >> 10),
            0xdc00 + (adjusted & 0x3ff)
          );
        }
      } else {
        i += continuations;
        out += "\ufffd";
      }
    } else {
      out += "\ufffd";
    }
  }
  return out;
}

function utf16leToBytes(string) {
  const bytes = [];
  for (let i = 0; i < string.length; i++) {
    const code = string.charCodeAt(i);
    bytes.push(code & 0xff, code >> 8);
  }
  return bytes;
}

function utf16leFromBytes(bytes, start, end) {
  let out = "";
  for (let i = start; i + 1 < end; i += 2) {
    out += String.fromCharCode(bytes[i] | (bytes[i + 1] << 8));
  }
  if ((end - start) % 2 === 1) {
    out += "\ufffd";
  }
  return out;
}

function bytesFromString(string, encoding) {
  const normalized = normalizeEncoding(encoding);
  switch (normalized) {
    case "utf8":
      return utf8ToBytes(string);
    case "utf16le":
      return utf16leToBytes(string);
    case "latin1":
    case "ascii": {
      const bytes = new Array(string.length);
      for (let i = 0; i < string.length; i++) {
        bytes[i] = string.charCodeAt(i) & (normalized === "ascii" ? 0x7f : 0xff);
      }
      return bytes;
    }
    case "hex": {
      let hex = string;
      if (hex.length % 2 !== 0) {
        hex += "0";
      }
      const bytes = [];
      for (let i = 0; i < hex.length; i += 2) {
        const byte = parseInt(hex.slice(i, i + 2), 16);
        if (Number.isNaN(byte)) {
          return bytes; // Node stops at the first invalid character.
        }
        bytes.push(byte);
      }
      return bytes;
    }
    case "base64":
    case "base64url":
      return base64ToBytes(string, normalized === "base64url");
  }
  return utf8ToBytes(string);
}

function stringFromBytes(bytes, start, end, encoding) {
  const normalized = normalizeEncoding(encoding);
  switch (normalized) {
    case "utf8":
      return utf8FromBytes(bytes, start, end);
    case "utf16le":
      return utf16leFromBytes(bytes, start, end);
    case "latin1": {
      let out = "";
      for (let i = start; i < end; i++) {
        out += String.fromCharCode(bytes[i]);
      }
      return out;
    }
    case "ascii": {
      let out = "";
      for (let i = start; i < end; i++) {
        out += String.fromCharCode(bytes[i] & 0x7f);
      }
      return out;
    }
    case "hex": {
      let out = "";
      for (let i = start; i < end; i++) {
        out += (bytes[i] < 16 ? "0" : "") + bytes[i].toString(16);
      }
      return out;
    }
    case "base64":
    case "base64url":
      return base64FromBytes(bytes, start, end, normalized === "base64url");
  }
  return utf8FromBytes(bytes, start, end);
}

function base64ToBytes(string, url) {
  const alphabet = url ? B64URL : B64;
  const lookup = {};
  for (let i = 0; i < alphabet.length; i++) {
    lookup[alphabet[i]] = i;
  }
  const clean = string.replace(/[\s=]/g, "");
  const bytes = [];
  let buffer = 0;
  let bits = 0;
  for (let i = 0; i < clean.length; i++) {
    const value = lookup[clean[i]];
    if (value === undefined) {
      continue;
    }
    buffer = (buffer << 6) | value;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes.push((buffer >> bits) & 0xff);
    }
  }
  return bytes;
}

function base64FromBytes(bytes, start, end, url) {
  const alphabet = url ? B64URL : B64;
  let out = "";
  for (let i = start; i < end; i += 3) {
    const remaining = end - i;
    const b0 = bytes[i];
    const b1 = remaining > 1 ? bytes[i + 1] : 0;
    const b2 = remaining > 2 ? bytes[i + 2] : 0;
    out += alphabet[b0 >> 2];
    out += alphabet[((b0 & 0x03) << 4) | (b1 >> 4)];
    if (remaining > 1) {
      out += alphabet[((b1 & 0x0f) << 2) | (b2 >> 6)];
    } else if (!url) {
      out += "=";
    }
    if (remaining > 2) {
      out += alphabet[b2 & 0x3f];
    } else if (!url) {
      out += "=";
    }
  }
  return out;
}

/* ------------------------------------------------------------------------- */
/* Buffer                                                                     */
/* ------------------------------------------------------------------------- */

class Buffer extends Uint8Array {
  constructor(size) {
    super(size);
  }
}

function fromBytes(bytes) {
  const buffer = new Buffer(bytes.length);
  for (let i = 0; i < bytes.length; i++) {
    buffer[i] = bytes[i] & 0xff;
  }
  return buffer;
}

function viewOf(arrayBuffer, byteOffset, length) {
  const view = new Uint8Array(arrayBuffer, byteOffset || 0, length);
  Object.setPrototypeOf(view, Buffer.prototype);
  return view;
}

function toInteger(value, fallback) {
  if (value === undefined) {
    return fallback;
  }
  const number = Number(value);
  if (Number.isNaN(number)) {
    return fallback;
  }
  return Math.trunc(number);
}

function checkOffset(buffer, offset, size, name) {
  offset = toInteger(offset, 0);
  if (offset < 0 || offset + size > buffer.length) {
    throw outOfRange(name || "offset", ">= 0 and <= " + buffer.length, offset);
  }
  return offset;
}

Buffer.poolSize = 8192;

Buffer.from = function from(value, encodingOrOffset, length) {
  if (typeof value === "string") {
    return fromBytes(bytesFromString(value, encodingOrOffset));
  }
  if (Array.isArray(value)) {
    const bytes = new Array(value.length);
    for (let i = 0; i < value.length; i++) {
      bytes[i] = Number(value[i]) & 0xff;
    }
    return fromBytes(bytes);
  }
  if (value instanceof ArrayBuffer) {
    return viewOf(value, toInteger(encodingOrOffset, 0), toInteger(length, undefined));
  }
  if (ArrayBuffer.isView(value)) {
    if (value instanceof Buffer) {
      const copy = new Buffer(value.length);
      copy.set(value);
      return copy;
    }
    if (value instanceof Uint8Array) {
      return fromBytes(value);
    }
    return fromBytes(new Uint8Array(value.buffer, value.byteOffset, value.byteLength));
  }
  if (value !== null && typeof value === "object" && typeof value.valueOf === "function") {
    const primitive = value.valueOf();
    if (primitive !== value && primitive !== null) {
      return Buffer.from(primitive, encodingOrOffset, length);
    }
    if (typeof value.length === "number") {
      return Buffer.from(Array.prototype.slice.call(value));
    }
  }
  throw makeError(
    "ERR_INVALID_ARG_TYPE",
    'The first argument must be of type string, Buffer, ArrayBuffer, Array, or Array-like Object. Received ' +
      (value === null ? "null" : typeof value),
    TypeError
  );
};

Buffer.alloc = function alloc(size, fill, encoding) {
  const length = toInteger(size, 0);
  if (length < 0 || length > kMaxLength) {
    throw outOfRange("size", ">= 0 and <= " + kMaxLength, size);
  }
  const buffer = new Buffer(length);
  if (fill !== undefined && fill !== 0) {
    if (typeof fill === "string") {
      const fillBytes = bytesFromString(fill, encoding);
      if (fillBytes.length === 0) {
        return buffer;
      }
      for (let i = 0; i < length; i++) {
        buffer[i] = fillBytes[i % fillBytes.length];
      }
    } else if (typeof fill === "number") {
      buffer.fill(fill & 0xff);
    } else if (fill instanceof Uint8Array) {
      if (fill.length === 0) {
        return buffer;
      }
      for (let i = 0; i < length; i++) {
        buffer[i] = fill[i % fill.length];
      }
    } else {
      throw invalidArg("fill", "string, Buffer, or number", fill);
    }
  }
  return buffer;
};

Buffer.allocUnsafe = function allocUnsafe(size) {
  return Buffer.alloc(size, 0);
};
Buffer.allocUnsafeSlow = Buffer.allocUnsafe;

Buffer.isBuffer = function isBuffer(value) {
  return value instanceof Buffer;
};

Buffer.isEncoding = function isEncoding(encoding) {
  if (typeof encoding !== "string") {
    return false;
  }
  try {
    normalizeEncoding(encoding);
    return true;
  } catch (ignored) {
    return false;
  }
};

Buffer.fromHex = function fromHex(text) {
  if (typeof text !== "string") {
    const error = new TypeError('The "text" argument must be of type string');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  if (text.length % 2 !== 0 || !/^[0-9a-fA-F]*$/.test(text)) {
    const error = new TypeError("Invalid hex string");
    error.code = "ERR_INVALID_ARG_VALUE";
    throw error;
  }
  return Buffer.from(text, "hex");
};

Buffer.prototype.toHex = function toHex() {
  return this.toString("hex");
};

Buffer.byteLength = function byteLength(value, encoding) {
  if (typeof value !== "string") {
    if (ArrayBuffer.isView(value) || value instanceof ArrayBuffer) {
      return value.byteLength;
    }
    throw invalidArg("string", "string or Buffer", value);
  }
  return bytesFromString(value, encoding).length;
};

Buffer.compare = function compare(a, b) {
  if (!(a instanceof Uint8Array) || !(b instanceof Uint8Array)) {
    throw invalidArg("buf", "Uint8Array", !(a instanceof Uint8Array) ? a : b);
  }
  const length = Math.min(a.length, b.length);
  for (let i = 0; i < length; i++) {
    if (a[i] !== b[i]) {
      return a[i] < b[i] ? -1 : 1;
    }
  }
  return a.length === b.length ? 0 : a.length < b.length ? -1 : 1;
};

Buffer.concat = function concat(list, totalLength) {
  if (!Array.isArray(list)) {
    throw invalidArg("list", "Array", list);
  }
  if (totalLength === undefined) {
    totalLength = 0;
    for (let i = 0; i < list.length; i++) {
      totalLength += list[i].length;
    }
  }
  const result = Buffer.alloc(totalLength);
  let offset = 0;
  for (let i = 0; i < list.length; i++) {
    const chunk = list[i];
    if (offset + chunk.length > totalLength) {
      result.set(chunk.subarray(0, totalLength - offset), offset);
      offset = totalLength;
      break;
    }
    result.set(chunk, offset);
    offset += chunk.length;
  }
  return result;
};

Buffer.prototype.toString = function toString(encoding, start, end) {
  const length = this.length;
  let begin = toInteger(start, 0);
  let finish = toInteger(end, length);
  if (begin < 0) {
    begin = 0;
  }
  if (finish > length) {
    finish = length;
  }
  if (begin >= finish) {
    return "";
  }
  return stringFromBytes(this, begin, finish, encoding);
};

Buffer.prototype.toJSON = function toJSON() {
  return { type: "Buffer", data: Array.prototype.slice.call(this) };
};

Buffer.prototype.equals = function equals(other) {
  if (!(other instanceof Uint8Array)) {
    throw invalidArg("otherBuffer", "Uint8Array", other);
  }
  return this.length === other.length && Buffer.compare(this, other) === 0;
};

Buffer.prototype.compare = function compare(other, targetStart, targetEnd, sourceStart, sourceEnd) {
  if (!(other instanceof Uint8Array)) {
    throw invalidArg("target", "Uint8Array", other);
  }
  const a = this.subarray(
    toInteger(sourceStart, 0),
    toInteger(sourceEnd, this.length)
  );
  const b = other.subarray(
    toInteger(targetStart, 0),
    toInteger(targetEnd, other.length)
  );
  return Buffer.compare(a, b);
};

Buffer.prototype.copy = function copy(target, targetStart, sourceStart, sourceEnd) {
  if (!(target instanceof Uint8Array)) {
    throw invalidArg("target", "Uint8Array", target);
  }
  let to = toInteger(targetStart, 0);
  const from = toInteger(sourceStart, 0);
  const end = toInteger(sourceEnd, this.length);
  if (to < 0 || to > target.length) {
    throw outOfRange("targetStart", ">= 0 and <= " + target.length, targetStart);
  }
  const count = Math.min(end - from, target.length - to, this.length - from);
  if (count <= 0) {
    return 0;
  }
  target.set(this.subarray(from, from + count), to);
  return count;
};

Buffer.prototype.fill = function fill(value, offset, end, encoding) {
  const length = this.length;
  let start = toInteger(offset, 0);
  let finish = toInteger(end, length);
  if (start < 0) start = 0;
  if (finish > length) finish = length;
  if (start >= finish) {
    return this;
  }
  if (typeof value === "string") {
    const bytes = bytesFromString(value, encoding);
    if (bytes.length === 0) {
      return this;
    }
    for (let i = start; i < finish; i++) {
      this[i] = bytes[(i - start) % bytes.length];
    }
    return this;
  }
  if (typeof value === "number") {
    for (let i = start; i < finish; i++) {
      this[i] = value & 0xff;
    }
    return this;
  }
  if (value instanceof Uint8Array) {
    for (let i = start; i < finish; i++) {
      this[i] = value[(i - start) % value.length];
    }
    return this;
  }
  throw invalidArg("value", "string, Buffer, or number", value);
};

Buffer.prototype.write = function write(string, offset, length, encoding) {
  if (typeof string !== "string") {
    if (typeof offset === "string") {
      encoding = offset;
      offset = 0;
      length = this.length;
    }
  }
  let start = toInteger(offset, 0);
  if (typeof length === "string") {
    encoding = length;
    length = undefined;
  }
  if (start < 0 || start > this.length) {
    throw outOfRange("offset", ">= 0 and <= " + this.length, start);
  }
  const bytes = bytesFromString(String(string), encoding);
  let count = bytes.length;
  if (length !== undefined) {
    count = Math.min(count, toInteger(length, count));
  }
  count = Math.min(count, this.length - start);
  for (let i = 0; i < count; i++) {
    this[start + i] = bytes[i];
  }
  return count;
};

Buffer.prototype.indexOf = function indexOf(value, byteOffset, encoding) {
  let needle;
  let offset = toInteger(byteOffset, 0);
  if (offset < 0) {
    offset = Math.max(0, this.length + offset);
  }
  if (typeof value === "number") {
    needle = [value & 0xff];
  } else if (typeof value === "string") {
    needle = bytesFromString(value, encoding);
  } else if (value instanceof Uint8Array) {
    needle = value;
  } else {
    throw invalidArg("value", "string, number, or Buffer", value);
  }
  if (needle.length === 0) {
    return Math.min(offset, this.length);
  }
  outer: for (let i = Math.max(0, offset); i + needle.length <= this.length; i++) {
    for (let j = 0; j < needle.length; j++) {
      if (this[i + j] !== (needle[j] & 0xff)) {
        continue outer;
      }
    }
    return i;
  }
  return -1;
};

Buffer.prototype.lastIndexOf = function lastIndexOf(value, byteOffset, encoding) {
  let needle;
  const suppliedOffset = byteOffset !== undefined && byteOffset !== null;
  let offset = toInteger(byteOffset, this.length - 1);
  if (offset < 0) {
    offset += this.length;
  }
  if (typeof value === "number") {
    needle = [value & 0xff];
  } else if (typeof value === "string") {
    needle = bytesFromString(value, encoding);
  } else if (value instanceof Uint8Array) {
    needle = value;
  } else {
    throw invalidArg("value", "string, number, or Buffer", value);
  }
  if (needle.length === 0) {
    return Math.min(Math.max(offset, 0), this.length);
  }
  const from = Math.min(Math.max(offset, 0), this.length - needle.length);
  for (let i = from; i >= 0; i--) {
    let matched = true;
    for (let j = 0; j < needle.length; j++) {
      if (this[i + j] !== (needle[j] & 0xff)) {
        matched = false;
        break;
      }
    }
    if (matched) {
      return i;
    }
  }
  return -1;
};

/* Node 22+ lowercase aliases for the 8-bit accessors. */
Buffer.prototype.readUint8 = function readUint8(offset) {
  return this.readUInt8(offset);
};
Buffer.prototype.writeUint8 = function writeUint8(value, offset) {
  return this.writeUInt8(value, offset);
};
for (const suffix of ["16LE", "16BE", "32LE", "32BE"]) {
  const readName = "readUInt" + suffix;
  const writeName = "writeUInt" + suffix;
  Buffer.prototype["readUint" + suffix] = function (offset) {
    return this[readName](offset);
  };
  Buffer.prototype["writeUint" + suffix] = function (value, offset) {
    return this[writeName](value, offset);
  };
}
Buffer.prototype.readBigUint64LE = function readBigUint64LE(offset) {
  return this.readBigUInt64LE(offset);
};
Buffer.prototype.readBigUint64BE = function readBigUint64BE(offset) {
  return this.readBigUInt64BE(offset);
};
Buffer.prototype.writeBigUint64LE = function writeBigUint64LE(value, offset) {
  return this.writeBigUInt64LE(value, offset);
};
Buffer.prototype.writeBigUint64BE = function writeBigUint64BE(value, offset) {
  return this.writeBigUInt64BE(value, offset);
};
Buffer.prototype.readUintLE = function readUintLE(offset, byteLength) {
  return this.readUIntLE(offset, byteLength);
};
Buffer.prototype.readUintBE = function readUintBE(offset, byteLength) {
  return this.readUIntBE(offset, byteLength);
};
Buffer.prototype.writeUintLE = function writeUintLE(value, offset, byteLength) {
  return this.writeUIntLE(value, offset, byteLength);
};
Buffer.prototype.writeUintBE = function writeUintBE(value, offset, byteLength) {
  return this.writeUIntBE(value, offset, byteLength);
};

Buffer.prototype.includes = function includes(value, byteOffset, encoding) {
  return this.indexOf(value, byteOffset, encoding) !== -1;
};

/* Views over the same memory, like Node.js (Uint8Array's species-aware
 * subarray would allocate a new buffer for subclasses). */
Buffer.prototype.subarray = function subarray(start, end) {
  const length = this.length;
  let begin = toInteger(start, 0);
  if (begin < 0) {
    begin = Math.max(length + begin, 0);
  } else {
    begin = Math.min(begin, length);
  }
  let finish = end === undefined ? length : toInteger(end, length);
  if (finish < 0) {
    finish = Math.max(length + finish, 0);
  } else {
    finish = Math.min(finish, length);
  }
  return viewOf(this.buffer, this.byteOffset + begin, Math.max(finish - begin, 0));
};

Buffer.prototype.slice = function slice(start, end) {
  return this.subarray(start, end);
};

/* ------------------------------------------------------------------------- */
/* Numeric accessors                                                          */
/* ------------------------------------------------------------------------- */

function dataView(buffer) {
  return new DataView(buffer.buffer, buffer.byteOffset, buffer.byteLength);
}

function readNumber(buffer, offset, size, getter, bigEndian) {
  const index = checkOffset(buffer, offset, size, "offset");
  return dataView(buffer)[getter](index, !bigEndian);
}

function writeNumber(buffer, value, offset, size, setter, bigEndian) {
  const index = checkOffset(buffer, offset, size, "offset");
  dataView(buffer)[setter](index, Number(value), !bigEndian);
  return index + size;
}

Buffer.prototype.readUInt8 = function readUInt8(offset) {
  return readNumber(this, offset, 1, "getUint8");
};
Buffer.prototype.readInt8 = function readInt8(offset) {
  return readNumber(this, offset, 1, "getInt8");
};
Buffer.prototype.readUInt16LE = function readUInt16LE(offset) {
  return readNumber(this, offset, 2, "getUint16");
};
Buffer.prototype.readUInt16BE = function readUInt16BE(offset) {
  return readNumber(this, offset, 2, "getUint16", true);
};
Buffer.prototype.readInt16LE = function readInt16LE(offset) {
  return readNumber(this, offset, 2, "getInt16");
};
Buffer.prototype.readInt16BE = function readInt16BE(offset) {
  return readNumber(this, offset, 2, "getInt16", true);
};
Buffer.prototype.readUInt32LE = function readUInt32LE(offset) {
  return readNumber(this, offset, 4, "getUint32");
};
Buffer.prototype.readUInt32BE = function readUInt32BE(offset) {
  return readNumber(this, offset, 4, "getUint32", true);
};
Buffer.prototype.readInt32LE = function readInt32LE(offset) {
  return readNumber(this, offset, 4, "getInt32");
};
Buffer.prototype.readInt32BE = function readInt32BE(offset) {
  return readNumber(this, offset, 4, "getInt32", true);
};
Buffer.prototype.readFloatLE = function readFloatLE(offset) {
  return readNumber(this, offset, 4, "getFloat32");
};
Buffer.prototype.readFloatBE = function readFloatBE(offset) {
  return readNumber(this, offset, 4, "getFloat32", true);
};
Buffer.prototype.readDoubleLE = function readDoubleLE(offset) {
  return readNumber(this, offset, 8, "getFloat64");
};
Buffer.prototype.readDoubleBE = function readDoubleBE(offset) {
  return readNumber(this, offset, 8, "getFloat64", true);
};

Buffer.prototype.writeUInt8 = function writeUInt8(value, offset) {
  return writeNumber(this, value, offset, 1, "setUint8");
};
Buffer.prototype.writeInt8 = function writeInt8(value, offset) {
  return writeNumber(this, value, offset, 1, "setInt8");
};
Buffer.prototype.writeUInt16LE = function writeUInt16LE(value, offset) {
  return writeNumber(this, value, offset, 2, "setUint16");
};
Buffer.prototype.writeUInt16BE = function writeUInt16BE(value, offset) {
  return writeNumber(this, value, offset, 2, "setUint16", true);
};
Buffer.prototype.writeInt16LE = function writeInt16LE(value, offset) {
  return writeNumber(this, value, offset, 2, "setInt16");
};
Buffer.prototype.writeInt16BE = function writeInt16BE(value, offset) {
  return writeNumber(this, value, offset, 2, "setInt16", true);
};
Buffer.prototype.writeUInt32LE = function writeUInt32LE(value, offset) {
  return writeNumber(this, value, offset, 4, "setUint32");
};
Buffer.prototype.writeUInt32BE = function writeUInt32BE(value, offset) {
  return writeNumber(this, value, offset, 4, "setUint32", true);
};
Buffer.prototype.writeInt32LE = function writeInt32LE(value, offset) {
  return writeNumber(this, value, offset, 4, "setInt32");
};
Buffer.prototype.writeInt32BE = function writeInt32BE(value, offset) {
  return writeNumber(this, value, offset, 4, "setInt32", true);
};
Buffer.prototype.writeFloatLE = function writeFloatLE(value, offset) {
  return writeNumber(this, value, offset, 4, "setFloat32");
};
Buffer.prototype.writeFloatBE = function writeFloatBE(value, offset) {
  return writeNumber(this, value, offset, 4, "setFloat32", true);
};
Buffer.prototype.writeDoubleLE = function writeDoubleLE(value, offset) {
  return writeNumber(this, value, offset, 8, "setFloat64");
};
Buffer.prototype.writeDoubleBE = function writeDoubleBE(value, offset) {
  return writeNumber(this, value, offset, 8, "setFloat64", true);
};

function checkByteLength(byteLength) {
  if (byteLength === undefined) {
    byteLength = 6;
  }
  if (!Number.isInteger(byteLength) || byteLength < 1 || byteLength > 6) {
    const error = new RangeError("byteLength must be between 1 and 6");
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  return byteLength;
}

Buffer.prototype.readUIntLE = function readUIntLE(offset, byteLength) {
  byteLength = checkByteLength(byteLength);
  offset = checkOffset(this, offset, byteLength, "offset");
  let value = 0;
  for (let i = 0; i < byteLength; i++) {
    value += this[offset + i] * Math.pow(2, 8 * i);
  }
  return value;
};

Buffer.prototype.readUIntBE = function readUIntBE(offset, byteLength) {
  byteLength = checkByteLength(byteLength);
  offset = checkOffset(this, offset, byteLength, "offset");
  let value = 0;
  for (let i = 0; i < byteLength; i++) {
    value = value * 256 + this[offset + i];
  }
  return value;
};

Buffer.prototype.readIntLE = function readIntLE(offset, byteLength) {
  const value = this.readUIntLE(offset, byteLength);
  const limit = Math.pow(2, 8 * checkByteLength(byteLength) - 1);
  return value >= limit ? value - limit * 2 : value;
};

Buffer.prototype.readIntBE = function readIntBE(offset, byteLength) {
  const value = this.readUIntBE(offset, byteLength);
  const limit = Math.pow(2, 8 * checkByteLength(byteLength) - 1);
  return value >= limit ? value - limit * 2 : value;
};

Buffer.prototype.writeUIntLE = function writeUIntLE(value, offset, byteLength) {
  byteLength = checkByteLength(byteLength);
  offset = checkOffset(this, offset, byteLength, "offset");
  let remaining = Number(value) >>> 0;
  for (let i = 0; i < byteLength; i++) {
    this[offset + i] = remaining & 0xff;
    remaining = Math.floor(remaining / 256);
  }
  return offset + byteLength;
};

Buffer.prototype.writeUIntBE = function writeUIntBE(value, offset, byteLength) {
  byteLength = checkByteLength(byteLength);
  offset = checkOffset(this, offset, byteLength, "offset");
  let remaining = Number(value) >>> 0;
  for (let i = byteLength - 1; i >= 0; i--) {
    this[offset + i] = remaining & 0xff;
    remaining = Math.floor(remaining / 256);
  }
  return offset + byteLength;
};

Buffer.prototype.writeIntLE = function writeIntLE(value, offset, byteLength) {
  byteLength = checkByteLength(byteLength);
  const limit = Math.pow(2, 8 * byteLength);
  let normalized = Number(value);
  if (normalized < 0) {
    normalized += limit;
  }
  return this.writeUIntLE(normalized, offset, byteLength);
};

Buffer.prototype.writeIntBE = function writeIntBE(value, offset, byteLength) {
  byteLength = checkByteLength(byteLength);
  const limit = Math.pow(2, 8 * byteLength);
  let normalized = Number(value);
  if (normalized < 0) {
    normalized += limit;
  }
  return this.writeUIntBE(normalized, offset, byteLength);
};

function getBigUint64(view, index, littleEndian) {
  return view.getBigUint64(index, littleEndian);
}

function getBigInt64(view, index, littleEndian) {
  return view.getBigInt64(index, littleEndian);
}

Buffer.prototype.readBigUInt64LE = function readBigUInt64LE(offset) {
  return readNumber(this, offset, 8, "getBigUint64");
};
Buffer.prototype.readBigUInt64BE = function readBigUInt64BE(offset) {
  return readNumber(this, offset, 8, "getBigUint64", true);
};
Buffer.prototype.readBigInt64LE = function readBigInt64LE(offset) {
  return readNumber(this, offset, 8, "getBigInt64");
};
Buffer.prototype.readBigInt64BE = function readBigInt64BE(offset) {
  return readNumber(this, offset, 8, "getBigInt64", true);
};

function writeBig(buffer, value, offset, setter, bigEndian) {
  const index = checkOffset(buffer, offset, 8, "offset");
  dataView(buffer)[setter](index, BigInt(value), !bigEndian);
  return index + 8;
}

Buffer.prototype.writeBigUInt64LE = function writeBigUInt64LE(value, offset) {
  return writeBig(this, value, offset, "setBigUint64");
};
Buffer.prototype.writeBigUInt64BE = function writeBigUInt64BE(value, offset) {
  return writeBig(this, value, offset, "setBigUint64", true);
};
Buffer.prototype.writeBigInt64LE = function writeBigInt64LE(value, offset) {
  return writeBig(this, value, offset, "setBigInt64");
};
Buffer.prototype.writeBigInt64BE = function writeBigInt64BE(value, offset) {
  return writeBig(this, value, offset, "setBigInt64", true);
};

Buffer.prototype.swap16 = function swap16() {
  if (this.length % 2 !== 0) {
    const error = new RangeError("Buffer size must be a multiple of 16-bits");
    error.code = "ERR_INVALID_BUFFER_SIZE";
    throw error;
  }
  for (let i = 0; i < this.length; i += 2) {
    const first = this[i];
    this[i] = this[i + 1];
    this[i + 1] = first;
  }
  return this;
};

Buffer.prototype.swap32 = function swap32() {
  if (this.length % 4 !== 0) {
    const error = new RangeError("Buffer size must be a multiple of 32-bits");
    error.code = "ERR_INVALID_BUFFER_SIZE";
    throw error;
  }
  for (let i = 0; i < this.length; i += 4) {
    const a = this[i];
    const b = this[i + 1];
    this[i] = this[i + 3];
    this[i + 1] = this[i + 2];
    this[i + 2] = b;
    this[i + 3] = a;
  }
  return this;
};

Buffer.prototype.swap64 = function swap64() {
  if (this.length % 8 !== 0) {
    const error = new RangeError("Buffer size must be a multiple of 64-bits");
    error.code = "ERR_INVALID_BUFFER_SIZE";
    throw error;
  }
  for (let i = 0; i < this.length; i += 8) {
    for (let left = 0; left < 4; left++) {
      const right = 7 - left;
      const value = this[i + left];
      this[i + left] = this[i + right];
      this[i + right] = value;
    }
  }
  return this;
};

Buffer.prototype.keys = function* keys() {
  for (let i = 0; i < this.length; i++) {
    yield i;
  }
};
Buffer.prototype.values = function* values() {
  for (let i = 0; i < this.length; i++) {
    yield this[i];
  }
};
Buffer.prototype.entries = function* entries() {
  for (let i = 0; i < this.length; i++) {
    yield [i, this[i]];
  }
};

function inputBytes(input) {
  if (Buffer.isBuffer(input)) {
    return input;
  }
  if (input instanceof ArrayBuffer) {
    return Buffer.from(input);
  }
  if (ArrayBuffer.isView(input)) {
    return Buffer.from(input.buffer, input.byteOffset, input.byteLength);
  }
  const error = new TypeError(
    'The "input" argument must be an ArrayBuffer or an ArrayBufferView'
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
}

Buffer.constants = {
  MAX_LENGTH: kMaxLength,
  MAX_STRING_LENGTH: kMaxLength,
};

Buffer.copyBytesFrom = function copyBytesFrom(view, offset, length) {
  if (!ArrayBuffer.isView(view)) {
    const error = new TypeError('The "view" argument must be an ArrayBufferView');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const start = offset === undefined ? 0 : Number(offset);
  const count = length === undefined ? view.byteLength - start : Number(length);
  if (!Number.isInteger(start) || !Number.isInteger(count) ||
      start < 0 || count < 0 || start + count > view.byteLength) {
    const error = new RangeError('The offset/length are out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  return Buffer.from(Buffer.from(view.buffer, view.byteOffset + start, count));
};

Buffer.isAscii = function isAscii(input) {
  const bytes = inputBytes(input);
  for (let i = 0; i < bytes.length; i++) {
    if (bytes[i] > 0x7f) {
      return false;
    }
  }
  return true;
};

Buffer.isUtf8 = function isUtf8(input) {
  const bytes = inputBytes(input);
  let i = 0;
  while (i < bytes.length) {
    const first = bytes[i];
    if (first < 0x80) {
      i++;
      continue;
    }
    let needed;
    let minimum;
    let codePoint;
    if ((first & 0xe0) === 0xc0) {
      needed = 1;
      minimum = 0x80;
      codePoint = first & 0x1f;
    } else if ((first & 0xf0) === 0xe0) {
      needed = 2;
      minimum = 0x800;
      codePoint = first & 0x0f;
    } else if ((first & 0xf8) === 0xf0) {
      needed = 3;
      minimum = 0x10000;
      codePoint = first & 0x07;
    } else {
      return false;
    }
    if (i + needed > bytes.length - 1) {
      return false;
    }
    for (let j = 1; j <= needed; j++) {
      const continuation = bytes[i + j];
      if ((continuation & 0xc0) !== 0x80) {
        return false;
      }
      codePoint = (codePoint << 6) | (continuation & 0x3f);
    }
    if (codePoint < minimum || codePoint > 0x10ffff ||
        (codePoint >= 0xd800 && codePoint <= 0xdfff)) {
      return false;
    }
    i += needed + 1;
  }
  return true;
};

Buffer.atob = function atob(data) {
  return globalThis.atob(String(data));
};

Buffer.btoa = function btoa(data) {
  return globalThis.btoa(String(data));
};


/* Node's internal string-slice helpers, used by multer/busboy. */
Buffer.prototype.latin1Slice = function latin1Slice(start, end) {
  const length = this.length;
  let begin = start === undefined ? 0 : Number(start);
  let last = end === undefined ? length : Number(end);
  if (begin < 0) begin = Math.max(length + begin, 0);
  if (last < 0) last = Math.max(length + last, 0);
  last = Math.min(last, length);
  return stringFromBytes(this, Math.min(begin, length), Math.max(begin, last), "latin1");
};
Buffer.prototype.utf8Slice = function utf8Slice(start, end) {
  const length = this.length;
  let begin = start === undefined ? 0 : Number(start);
  let last = end === undefined ? length : Number(end);
  if (begin < 0) begin = Math.max(length + begin, 0);
  if (last < 0) last = Math.max(length + last, 0);
  last = Math.min(last, length);
  return stringFromBytes(this, Math.min(begin, length), Math.max(begin, last), "utf8");
};
Buffer.prototype.asciiSlice = function asciiSlice(start, end) {
  return this.latin1Slice(start, end).replace(/[^\x00-\x7f]/g, "");
};
Buffer.prototype.ucs2Slice = function ucs2Slice(start, end) {
  const length = this.length;
  let begin = start === undefined ? 0 : Number(start);
  let last = end === undefined ? length : Number(end);
  if (begin < 0) begin = Math.max(length + begin, 0);
  if (last < 0) last = Math.max(length + last, 0);
  last = Math.min(last, length);
  return stringFromBytes(this, Math.min(begin, length), Math.max(begin, last), "utf16le");
};
Buffer.prototype.base64Slice = function base64Slice(start, end) {
  const length = this.length;
  let begin = start === undefined ? 0 : Number(start);
  let last = end === undefined ? length : Number(end);
  if (begin < 0) begin = Math.max(length + begin, 0);
  if (last < 0) last = Math.max(length + last, 0);
  last = Math.min(last, length);
  return stringFromBytes(this, Math.min(begin, length), Math.max(begin, last), "base64");
};
Buffer.prototype.hexSlice = function hexSlice(start, end) {
  const length = this.length;
  let begin = start === undefined ? 0 : Number(start);
  let last = end === undefined ? length : Number(end);
  if (begin < 0) begin = Math.max(length + begin, 0);
  if (last < 0) last = Math.max(length + last, 0);
  last = Math.min(last, length);
  return stringFromBytes(this, Math.min(begin, length), Math.max(begin, last), "hex");
};

module.exports = { Buffer: Buffer };
module.exports.constants = Buffer.constants;
module.exports.kMaxLength = kMaxLength;
module.exports.copyBytesFrom = Buffer.copyBytesFrom;
module.exports.isAscii = Buffer.isAscii;
module.exports.isUtf8 = Buffer.isUtf8;
module.exports.atob = Buffer.atob;
module.exports.btoa = Buffer.btoa;
Object.defineProperty(globalThis, "Buffer", {
  value: Buffer,
  writable: true,
  configurable: true,
  enumerable: false,
});

/* Node 20+ exports File/Blob from node:buffer; global definitions live in
 * node:global, so resolve them lazily to avoid a load-order cycle. */
for (const name of ["Blob", "File"]) {
  Object.defineProperty(module.exports, name, {
    configurable: true,
    enumerable: true,
    get: function () {
      return require("node:global")[name];
    },
  });
}

const objectUrls = Object.create(null);
module.exports.resolveObjectURL = function resolveObjectURL(id) {
  return objectUrls[String(id)] === undefined ? null : objectUrls[String(id)];
};
module.exports.Buffer.resolveObjectURL = module.exports.resolveObjectURL;

/* transcode() is provided by the intl subproject (JNI charset conversion). */
Object.defineProperty(module.exports, "transcode", {
  configurable: true,
  enumerable: true,
  get: function () {
    return require("node:intl").transcode;
  },
});
