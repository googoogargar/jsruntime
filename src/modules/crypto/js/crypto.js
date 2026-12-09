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

/* ------------------------------------------------------------------------- */
/* AES ciphers (CBC streaming, GCM one-shot with separate auth tag)          */
/* ------------------------------------------------------------------------- */

function toBuffer(data, encoding) {
  if (Buffer.isBuffer(data)) {
    return data;
  }
  if (data instanceof Uint8Array) {
    return Buffer.from(data.buffer, data.byteOffset, data.byteLength);
  }
  if (typeof data === "string") {
    return Buffer.from(data, encoding || "utf8");
  }
  throw new TypeError("data must be a Buffer, Uint8Array or string");
}

function outputValue(buffer, encoding) {
  return encoding ? buffer.toString(encoding) : buffer;
}

class Cipheriv {
  constructor(algorithm, key, iv) {
    this._algorithm = String(algorithm).toLowerCase();
    this._key = toBuffer(key);
    this._iv = iv === undefined || iv === null ? Buffer.alloc(0) : toBuffer(iv);
    this._gcm = this._algorithm.indexOf("gcm") !== -1;
    this._chunks = [];
    this._aad = Buffer.alloc(0);
    this._tag = null;
    this._id = this._gcm ? 0 : native.cbcInit(this._key, this._iv, true);
  }

  update(data, inputEncoding, outputEncoding) {
    const buffer = toBuffer(data, inputEncoding);
    if (this._gcm) {
      this._chunks.push(buffer);
      return outputValue(Buffer.alloc(0), outputEncoding);
    }
    return outputValue(Buffer.from(native.cbcUpdate(this._id, buffer)), outputEncoding);
  }

  final(outputEncoding) {
    let output;
    if (this._gcm) {
      const parts = native.gcmEncrypt(
        this._key,
        this._iv,
        this._aad,
        Buffer.concat(this._chunks)
      );
      output = Buffer.from(parts[0]);
      this._tag = Buffer.from(parts[1]);
    } else {
      output = Buffer.from(native.cbcFinal(this._id));
      this._id = 0;
    }
    return outputValue(output, outputEncoding);
  }

  setAAD(aad) {
    if (!this._gcm) {
      throw new Error("setAAD is only supported for GCM");
    }
    this._aad = toBuffer(aad);
    return this;
  }

  getAuthTag() {
    if (this._tag === null) {
      const error = new Error("Auth tag is not available");
      error.code = "ERR_CRYPTO_INVALID_STATE";
      throw error;
    }
    return this._tag;
  }
}

class Decipheriv {
  constructor(algorithm, key, iv) {
    this._algorithm = String(algorithm).toLowerCase();
    this._key = toBuffer(key);
    this._iv = iv === undefined || iv === null ? Buffer.alloc(0) : toBuffer(iv);
    this._gcm = this._algorithm.indexOf("gcm") !== -1;
    this._chunks = [];
    this._aad = Buffer.alloc(0);
    this._tag = null;
    this._id = this._gcm ? 0 : native.cbcInit(this._key, this._iv, false);
  }

  update(data, inputEncoding, outputEncoding) {
    const buffer = toBuffer(data, inputEncoding);
    if (this._gcm) {
      this._chunks.push(buffer);
      return outputValue(Buffer.alloc(0), outputEncoding);
    }
    return outputValue(Buffer.from(native.cbcUpdate(this._id, buffer)), outputEncoding);
  }

  final(outputEncoding) {
    let output;
    if (this._gcm) {
      if (this._tag === null) {
        const error = new Error("Auth tag must be set before final()");
        error.code = "ERR_CRYPTO_INVALID_STATE";
        throw error;
      }
      output = Buffer.from(
        native.gcmDecrypt(
          this._key,
          this._iv,
          this._aad,
          Buffer.concat(this._chunks),
          this._tag
        )
      );
    } else {
      output = Buffer.from(native.cbcFinal(this._id));
      this._id = 0;
    }
    return outputValue(output, outputEncoding);
  }

  setAAD(aad) {
    if (!this._gcm) {
      throw new Error("setAAD is only supported for GCM");
    }
    this._aad = toBuffer(aad);
    return this;
  }

  setAuthTag(tag) {
    this._tag = toBuffer(tag);
    return this;
  }
}

function createCipheriv(algorithm, key, iv, options) {
  return new Cipheriv(algorithm, key, iv);
}

function createDecipheriv(algorithm, key, iv, options) {
  return new Decipheriv(algorithm, key, iv);
}

function generateKeyPairSync(type, options) {
  if (String(type).toLowerCase() === "ec") {
    const curve =
      options !== null && options !== undefined && options.namedCurve
        ? String(options.namedCurve)
        : "P-256";
    return native.generateEcKeyPair(curve);
  }
  if (String(type).toLowerCase() !== "rsa") {
    const error = new Error("Only RSA key generation is supported");
    error.code = "ERR_CRYPTO_UNSUPPORTED_OPERATION";
    throw error;
  }
  const bits = options !== null && options !== undefined && options.modulusLength
    ? Number(options.modulusLength)
    : 2048;
  return native.generateKeyPair(bits);
}

function sign(algorithm, data, key) {
  return Buffer.from(native.sign(String(algorithm), toBuffer(data), String(key)));
}

function verify(algorithm, data, key, signature) {
  return native.verify(
    String(algorithm),
    toBuffer(data),
    String(key),
    toBuffer(signature)
  );
}

function publicEncrypt(key, data) {
  return Buffer.from(native.rsaEncrypt(toBuffer(data), String(key)));
}

function privateDecrypt(key, data) {
  return Buffer.from(native.rsaDecrypt(toBuffer(data), String(key)));
}

function getCiphers() {
  return [
    "aes-128-cbc",
    "aes-192-cbc",
    "aes-256-cbc",
    "aes-128-gcm",
    "aes-192-gcm",
    "aes-256-gcm",
  ];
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
  getCiphers: getCiphers,
  createCipheriv: createCipheriv,
  createDecipheriv: createDecipheriv,
  generateKeyPairSync: generateKeyPairSync,
  sign: sign,
  verify: verify,
  publicEncrypt: publicEncrypt,
  privateDecrypt: privateDecrypt,
  getRandomValues: undefined,
  webcrypto: undefined,
};
