// node:querystring — URL query string parsing/formatting (Node.js-compatible).
"use strict";

const { Buffer } = require("node:buffer");

const HEX = /^[0-9a-fA-F]$/;

function decodeString(value) {
  try {
    return decodeURIComponent(value);
  } catch (ignored) {
    /* Fallback: decode the valid percent-escapes as UTF-8 and keep the rest. */
  }
  let out = "";
  let bytes = [];
  function flush() {
    if (bytes.length !== 0) {
      out += Buffer.from(bytes).toString("utf8");
      bytes = [];
    }
  }
  for (let i = 0; i < value.length; i++) {
    const char = value[i];
    if (
      char === "%" &&
      i + 2 < value.length &&
      HEX.test(value[i + 1]) &&
      HEX.test(value[i + 2])
    ) {
      bytes.push(parseInt(value.slice(i + 1, i + 3), 16));
      i += 2;
    } else {
      flush();
      out += char;
    }
  }
  flush();
  return out;
}

function encodeString(value) {
  return encodeURIComponent(value);
}

function parse(input, separator, equals, options) {
  /* Node's querystring.parse() treats null/undefined as an empty query. */
  if (input === null || input === undefined) {
    return Object.create(null);
  }
  if (typeof input !== "string") {
    const error = new TypeError('The "str" argument must be of type string');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const sep = separator === undefined ? "&" : String(separator);
  const eq = equals === undefined ? "=" : String(equals);
  const opts = options || {};
  const maxKeys = opts.maxKeys === undefined ? 1000 : Number(opts.maxKeys);
  const decode =
    opts.decodeURIComponent === false ? function (value) { return value; } : decodeString;

  const result = Object.create(null);
  if (input.length === 0) {
    return result;
  }
  const pairs = input.split(sep);
  const count = maxKeys > 0 ? Math.min(pairs.length, maxKeys) : pairs.length;
  for (let i = 0; i < count; i++) {
    const pair = pairs[i];
    if (pair.length === 0) {
      continue;
    }
    const index = pair.indexOf(eq);
    let key;
    let value;
    if (index >= 0) {
      key = pair.slice(0, index);
      value = pair.slice(index + eq.length);
    } else {
      key = pair;
      value = "";
    }
    key = decode(key.replace(/\+/g, " "));
    value = decode(value.replace(/\+/g, " "));
    if (result[key] === undefined) {
      result[key] = value;
    } else if (Array.isArray(result[key])) {
      result[key].push(value);
    } else {
      result[key] = [result[key], value];
    }
  }
  return result;
}

function stringify(input, separator, equals, options) {
  if (input === null || typeof input !== "object") {
    const error = new TypeError('The "obj" argument must be of type object');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const sep = separator === undefined ? "&" : String(separator);
  const eq = equals === undefined ? "=" : String(equals);
  const opts = options || {};
  const encode =
    opts.encodeURIComponent === false ? function (value) { return value; } : encodeString;

  const fields = [];
  const keys = Object.keys(input);
  for (let i = 0; i < keys.length; i++) {
    const key = keys[i];
    const value = input[key];
    const encodedKey = encode(key);
    if (value === undefined || value === null) {
      fields.push(encodedKey + eq);
      continue;
    }
    if (Array.isArray(value)) {
      for (let j = 0; j < value.length; j++) {
        fields.push(encodedKey + eq + encode(String(value[j])));
      }
      continue;
    }
    fields.push(encodedKey + eq + encode(String(value)));
  }
  return fields.join(sep);
}

function escape(value) {
  return encodeString(String(value));
}

function unescape(value) {
  return decodeString(String(value));
}

function unescapeBuffer(value, decodeSpaces) {
  const text = decodeSpaces === true
    ? String(value).replace(/\+/g, " ")
    : String(value);
  return Buffer.from(unescape(text), "utf8");
}

module.exports = {
  parse: parse,
  stringify: stringify,
  escape: escape,
  unescape: unescape,
  unescapeBuffer: unescapeBuffer,
  decode: parse,
  encode: stringify,
};
