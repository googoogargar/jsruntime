// node:crypto — Java/ART-backed cryptography (hash, HMAC, random, PBKDF2).
//
// All primitives run through JNI using the platform's JCA providers; no
// OpenSSL is bundled. Asynchronous APIs use the general 2-thread pool.
"use strict";

const native = globalThis.__jsrt_crypto;
const { Buffer } = require("node:buffer");
const process = require("node:process");

const DIGESTS = {
  md5: { java: "MD5" },
  sha1: { java: "SHA-1" },
  sha224: { java: "SHA-224" },
  sha256: { java: "SHA-256" },
  sha384: { java: "SHA-384" },
  sha512: { java: "SHA-512" },
};

function normalizeDigest(algorithm) {
  const key = String(algorithm).toLowerCase().replace(/[-_]/g, "");
  const entry = DIGESTS[key];
  if (entry === undefined) {
    const error = new TypeError("Digest method not supported: " + algorithm);
    error.code = "ERR_CRYPTO_INVALID_DIGEST";
    throw error;
  }
  return entry;
}

function normalizeHmac(algorithm) {
  const digest = normalizeDigest(algorithm);
  return { java: "Hmac" + digest.java.replace("-", ""), digest: digest };
}

function toBuffer(value, encoding) {
  if (typeof value === "string") {
    return Buffer.from(value, encoding || "utf8");
  }
  if (Buffer.isBuffer(value)) {
    return value;
  }
  if (value instanceof Uint8Array) {
    return Buffer.from(value.buffer, value.byteOffset, value.byteLength);
  }
  const error = new TypeError(
    'The "data" argument must be of type string, Buffer or Uint8Array'
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
}

class Hash {
  constructor(algorithm) {
    this._algorithm = normalizeDigest(algorithm);
    this._chunks = [];
    this._finished = false;
  }

  update(data, encoding) {
    if (this._finished) {
      throw new Error("Digest already called");
    }
    this._chunks.push(toBuffer(data, encoding));
    return this;
  }

  digest(encoding) {
    if (this._finished) {
      throw new Error("Digest already called");
    }
    this._finished = true;
    const data = Buffer.concat(this._chunks);
    const output = Buffer.from(native.digest(this._algorithm.java, data));
    return encoding ? output.toString(encoding) : output;
  }
}

class Hmac {
  constructor(algorithm, key) {
    this._algorithm = normalizeHmac(algorithm);
    this._key = toBuffer(key);
    this._chunks = [];
    this._finished = false;
  }

  update(data, encoding) {
    if (this._finished) {
      throw new Error("Digest already called");
    }
    this._chunks.push(toBuffer(data, encoding));
    return this;
  }

  digest(encoding) {
    if (this._finished) {
      throw new Error("Digest already called");
    }
    this._finished = true;
    const data = Buffer.concat(this._chunks);
    const output = Buffer.from(
      native.hmac(this._algorithm.java, this._key, data)
    );
    return encoding ? output.toString(encoding) : output;
  }
}

function createHash(algorithm) {
  return new Hash(algorithm);
}

function createHmac(algorithm, key) {
  return new Hmac(algorithm, key);
}

function randomBytes(size, callback) {
  const length = Number(size);
  if (!Number.isInteger(length) || length < 0 || length > 2147483647) {
    const error = new RangeError('The value of "size" is out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  const output = Buffer.from(native.randomBytes(length));
  if (typeof callback === "function") {
    process.nextTick(function () {
      callback(null, output);
    });
    return undefined;
  }
  return output;
}

function randomFillSync(buffer, offset, size) {
  if (!ArrayBuffer.isView(buffer)) {
    const error = new TypeError('The "buf" argument must be a typed array');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const start = offset === undefined ? 0 : Number(offset);
  const length = size === undefined ? buffer.byteLength - start : Number(size);
  if (start < 0 || length < 0 || start + length > buffer.byteLength) {
    const error = new RangeError("The offset/size are out of range");
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  const bytes = native.randomBytes(length);
  new Uint8Array(buffer.buffer, buffer.byteOffset + start, length).set(
    new Uint8Array(bytes)
  );
  return buffer;
}

function pbkdf2Sync(password, salt, iterations, keylen, digest) {
  const entry = normalizeDigest(digest);
  const factory = "PBKDF2WithHmac" + entry.java.replace("-", "");
  const output = native.pbkdf2Sync(
    factory,
    toBuffer(password),
    toBuffer(salt),
    Number(iterations),
    Number(keylen)
  );
  return Buffer.from(output);
}

function pbkdf2(password, salt, iterations, keylen, digest, callback) {
  if (typeof callback !== "function") {
    throw new TypeError('The "callback" argument must be of type function');
  }
  const entry = normalizeDigest(digest);
  const factory = "PBKDF2WithHmac" + entry.java.replace("-", "");
  native
    .pbkdf2Async(
      factory,
      toBuffer(password),
      toBuffer(salt),
      Number(iterations),
      Number(keylen)
    )
    .then(
      (value) => callback(null, Buffer.from(value)),
      (error) => callback(error)
    );
}

function timingSafeEqual(a, b) {
  const left = toBuffer(a);
  const right = toBuffer(b);
  if (left.length !== right.length) {
    const error = new RangeError("Input buffers must have the same byte length");
    error.code = "ERR_CRYPTO_TIMING_SAFE_EQUAL_LENGTH";
    throw error;
  }
  let result = 0;
  for (let i = 0; i < left.length; i++) {
    result |= left[i] ^ right[i];
  }
  return result === 0;
}

function getHashes() {
  return ["md5", "sha1", "sha224", "sha256", "sha384", "sha512"];
}

module.exports = {
  createHash: createHash,
  createHmac: createHmac,
  randomBytes: randomBytes,
  randomFillSync: randomFillSync,
  pbkdf2: pbkdf2,
  pbkdf2Sync: pbkdf2Sync,
  timingSafeEqual: timingSafeEqual,
  getHashes: getHashes,
  getRandomValues: undefined,
  webcrypto: undefined,
};
