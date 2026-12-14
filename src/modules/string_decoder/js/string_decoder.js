// node:string_decoder — streaming string decoder (Node.js-compatible).
"use strict";

const { Buffer } = require("node:buffer");

const ENCODINGS = {
  utf8: "utf8",
  "utf-8": "utf8",
  utf16le: "utf16le",
  "utf-16le": "utf16le",
  ucs2: "utf16le",
  "ucs-2": "utf16le",
  base64: "base64",
  base64url: "base64url",
  latin1: "latin1",
  binary: "latin1",
  ascii: "ascii",
  hex: "hex",
};

function normalizeEncoding(encoding) {
  if (encoding === undefined || encoding === null) {
    return "utf8";
  }
  const key = String(encoding).toLowerCase();
  const normalized = ENCODINGS[key];
  if (normalized === undefined) {
    const error = new TypeError("Unknown encoding: " + encoding);
    error.code = "ERR_UNKNOWN_ENCODING";
    throw error;
  }
  return normalized;
}

function incompleteUtf8Bytes(bytes) {
  const length = bytes.length;
  const limit = Math.min(3, length);
  for (let back = 1; back <= limit; back++) {
    const byte = bytes[length - back];
    if ((byte & 0xc0) === 0x80) {
      continue; // continuation byte, keep looking for the lead byte
    }
    let need = 1;
    if (byte >= 0xc2 && byte <= 0xdf) {
      need = 2;
    } else if (byte >= 0xe0 && byte <= 0xef) {
      need = 3;
    } else if (byte >= 0xf0 && byte <= 0xf4) {
      need = 4;
    }
    return need > back ? back : 0;
  }
  return 0;
}

function incompleteBytes(bytes, encoding) {
  switch (encoding) {
    case "utf8":
      return incompleteUtf8Bytes(bytes);
    case "utf16le":
      return bytes.length % 2;
    case "base64":
    case "base64url":
      return bytes.length % 3;
    default:
      return 0;
  }
}

function incompleteBytesPerChar(encoding) {
  switch (encoding) {
    case "utf8": return 4;
    case "utf16le": return 2;
    case "base64":
    case "base64url": return 3;
    default: return 1;
  }
}

class StringDecoder {
  constructor(encoding) {
    this.encoding = normalizeEncoding(encoding);
    this._pending = Buffer.alloc(0);
    this._pendingChars = "";
    this.lastNeed = 0;
    this.lastTotal = 0;
    this.lastChar = Buffer.alloc(0);
  }

  write(input) {
    if (!(input instanceof Uint8Array)) {
      const error = new TypeError(
        'The "buf" argument must be an instance of Buffer or Uint8Array'
      );
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const bytes = Buffer.concat([this._pending, Buffer.from(input)]);
    if (this.encoding === "utf16le") {
      const usable = bytes.length - (bytes.length % 2);
      this._pending = Buffer.from(bytes.subarray(usable));
      let text = this._pendingChars + bytes.subarray(0, usable).toString("utf16le");
      this._pendingChars = "";
      if (text.length > 0) {
        const last = text.charCodeAt(text.length - 1);
        if (last >= 0xd800 && last <= 0xdbff) {
          this._pendingChars = text[text.length - 1];
          text = text.slice(0, -1);
        }
      }
      return text;
    }
    const incomplete = incompleteBytes(bytes, this.encoding);
    const cut = bytes.length - incomplete;
    this._pending = incomplete === 0 ? Buffer.alloc(0) : Buffer.from(bytes.subarray(cut));
    this.lastNeed = incomplete;
    this.lastTotal = incompleteBytesPerChar(this.encoding);
    this.lastChar = Buffer.from(this._pending);
    if (cut === 0) {
      return "";
    }
    return bytes.subarray(0, cut).toString(this.encoding);
  }

  end(input) {
    let bytes = this._pending;
    if (input !== undefined) {
      if (!(input instanceof Uint8Array)) {
        const error = new TypeError(
          'The "buf" argument must be an instance of Buffer or Uint8Array'
        );
        error.code = "ERR_INVALID_ARG_TYPE";
        throw error;
      }
      bytes = Buffer.concat([bytes, Buffer.from(input)]);
    }
    this._pending = Buffer.alloc(0);
    const pendingChars = this._pendingChars;
    this._pendingChars = "";
    if (bytes.length === 0) {
      return pendingChars;
    }
    return pendingChars + bytes.toString(this.encoding);
  }

  text(input, encoding) {
    if (typeof input === "string") {
      return input;
    }
    if (!(input instanceof Uint8Array)) {
      const error = new TypeError(
        'The "buf" argument must be an instance of Buffer or Uint8Array'
      );
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    const target = encoding === undefined ? this.encoding : normalizeEncoding(encoding);
    return Buffer.from(input).toString(target);
  }
}

/* Legacy libraries call StringDecoder.call(this, encoding);QuickJS classes
 * cannot be invoked without new, so wrap the constructor in a Proxy apply. */
const CallableStringDecoder = new Proxy(StringDecoder, {
  apply: function (target, thisArg, args) {
    const instance = new target(...args);
    if (thisArg !== null && thisArg !== undefined && thisArg !== globalThis) {
      for (const key of Object.getOwnPropertyNames(instance)) {
        if (key !== "constructor") {
          thisArg[key] = instance[key];
        }
      }
    }
    return instance;
  },
});

module.exports = { StringDecoder: CallableStringDecoder };
