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
  if (value !== null && typeof value === "object" &&
      value._material && Buffer.isBuffer(value._material.raw)) {
    return value._material.raw;
  }
  if (typeof value === "string") {
    return Buffer.from(value, encoding || "utf8");
  }
  if (Buffer.isBuffer(value)) {
    return value;
  }
  if (value instanceof ArrayBuffer) {
    return Buffer.from(value);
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

class KeyObject {
  constructor(type, material) {
    this.type = type;
    this._material = material;
  }

  export(options) {
    if (options && options.format === "der") {
      if (this.type === "secret") {
        return Buffer.from(this._material.raw);
      }
      const body = String(this._material.pem)
        .replace(/-----BEGIN [^-]+-----/g, "")
        .replace(/-----END [^-]+-----/g, "")
        .replace(/\s+/g, "");
      return Buffer.from(body, "base64");
    }
    if (options && options.format === "jwk") {
      if (this.type === "secret") {
        return {
          kty: "oct",
          k: Buffer.from(this._material.raw).toString("base64url"),
        };
      }
      return jwkExport(this._material.pem, this.type === "private");
    }
    if (this.type === "secret") {
      return Buffer.from(this._material.raw);
    }
    if (options && options.type === "pkcs1") {
      return this._material.pem;
    }
    return this._material.pem;
  }

  get symmetricKeySize() {
    return this.type === "secret" && this._material.raw !== undefined
      ? this._material.raw.length * 8
      : undefined;
  }

  get asymmetricKeyDetails() {
    if (this.type === "secret" || this._material === undefined) {
      return undefined;
    }
    return { modulusLength: 0, publicExponent: 0 };
  }

  get asymmetricKeyType() {
    if (this.type === "secret" || this._material === undefined) {
      return undefined;
    }
    const pem = String(this._material.pem || "");
    if (pem.indexOf("BEGIN RSA ") !== -1) {
      return "rsa";
    }
    if (pem.indexOf("BEGIN EC ") !== -1) {
      return "ec";
    }
    const body = pem.replace(/-----[^-]+-----/g, "").replace(/\s+/g, "");
    if (body.length > 0) {
      const der = Buffer.from(body, "base64");
      /* SPKI AlgorithmIdentifier OIDs for rsaEncryption and id-ecPublicKey. */
      if (der.indexOf(Buffer.from("2a864886f70d010101", "hex")) !== -1) {
        return "rsa";
      }
      if (der.indexOf(Buffer.from("2a8648ce3d0201", "hex")) !== -1) {
        return "ec";
      }
    }
    return undefined;
  }

  equals(other) {
    if (!(other instanceof KeyObject) || other.type !== this.type) {
      return false;
    }
    if (this.type === "secret") {
      return this._material.raw.equals(other._material.raw);
    }
    return this._material.pem === other._material.pem;
  }
}

KeyObject.from = function from(key) {
  if (key instanceof KeyObject) {
    return key;
  }
  if (key !== null && typeof key === "object" && key._material &&
      key.algorithm !== undefined && key.extractable !== undefined) {
    if (key._material.raw) {
      return new KeyObject("secret", { raw: Buffer.from(key._material.raw) });
    }
    if (key._material.privatePem || key._material.pem) {
      return new KeyObject("private", {
        pem: key._material.privatePem || key._material.pem,
      });
    }
    if (key._material.publicPem) {
      return new KeyObject("public", { pem: key._material.publicPem });
    }
    if (key._material.ecdhPem) {
      return new KeyObject("private", { pem: key._material.ecdhPem });
    }
  }
  const error = new TypeError(
    'The "key" argument must be a KeyObject or CryptoKey'
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
};

function keyPem(key) {
  if (key instanceof KeyObject) {
    if (key.type === "secret" || key._material.pem === undefined) {
      const error = new TypeError("A private or public key is required");
      error.code = "ERR_INVALID_ARG_TYPE";
      throw error;
    }
    return key._material.pem;
  }
  if (typeof key === "string") {
    return key;
  }
  if (key !== null && typeof key === "object" && typeof key.key === "string") {
    return key.key;
  }
  if (key !== null && typeof key === "object" &&
      key._material && typeof key._material.pem === "string") {
    return key._material.pem;
  }
  const error = new TypeError(
    'The "key" argument must be a string, KeyObject or object with a key property'
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
}

function createSecretKey(key, encoding) {
  if (key !== null && typeof key === "object" && key.format === "jwk" &&
      key.key !== undefined && key.key.kty === "oct") {
    return new KeyObject("secret", {
      raw: Buffer.from(String(key.key.k || ""), "base64url"),
    });
  }
  return new KeyObject("secret", { raw: toBuffer(key, encoding) });
}

function pemFromJwk(jwk, privateKey) {
  if (jwk === null || typeof jwk !== "object") {
    const error = new TypeError("JWK must be an object");
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  if (jwk.kty === "RSA") {
    return jwkImport("RSA", "", jwk.n, jwk.e, privateKey ? jwk.d : "",
                     privateKey ? jwk.p : "", privateKey ? jwk.q : "",
                     privateKey ? jwk.dp : "", privateKey ? jwk.dq : "",
                     privateKey ? jwk.qi : "", "", "", privateKey);
  }
  if (jwk.kty === "EC") {
    return jwkImport("EC", jwk.crv, "", "", privateKey ? jwk.d : "",
                     "", "", "", "", "", jwk.x || "", jwk.y || "", privateKey);
  }
  const error = new TypeError("Unsupported JWK key type: " + jwk.kty);
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
}

function assertPemKey(pem, kind) {
  const text = String(pem);
  const label = kind === "private"
    ? "(?:RSA |EC |DSA |ENCRYPTED )?PRIVATE KEY"
    : "(?:(?:RSA |EC |DSA )?PUBLIC KEY|CERTIFICATE)";
  const pattern = new RegExp(
    "^-----BEGIN " + label + "-----[\\r\\n]+([A-Za-z0-9+/=\\r\\n]+)" +
    "[\\r\\n]+-----END "
  );
  const match = text.match(pattern);
  if (match === null || match.length < 2 || match[1].replace(/[\s=]/g, "").length === 0) {
    const error = new Error("error:1E08010C:DECODER routines::unsupported");
    error.code = "ERR_CRYPTO_INVALID_KEY";
    throw error;
  }
  return text;
}

function createPrivateKey(key) {
  if (key instanceof KeyObject) {
    return key;
  }
  if (key !== null && typeof key === "object" && key.format === "jwk" &&
      key.key !== undefined) {
    return new KeyObject("private", { pem: pemFromJwk(key.key, true) });
  }
  return new KeyObject("private", {
    pem: assertPemKey(keyPem(key), "private"),
  });
}

function createPublicKey(key) {
  if (key instanceof KeyObject) {
    return key;
  }
  if (key !== null && typeof key === "object" && key.format === "jwk" &&
      key.key !== undefined) {
    return new KeyObject("public", { pem: pemFromJwk(key.key, false) });
  }
  return new KeyObject("public", {
    pem: assertPemKey(keyPem(key), "public"),
  });
}

class Hash {
  constructor(algorithm) {
    this._algorithmName = String(algorithm);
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

  copy() {
    const clone = new Hash(this._algorithmName);
    clone._chunks = this._chunks.map(function (chunk) {
      return Buffer.from(chunk);
    });
    clone._finished = this._finished;
    return clone;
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
    this._algorithmName = String(algorithm);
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

  copy() {
    const clone = new Hmac(this._algorithmName, Buffer.from(this._key));
    clone._chunks = this._chunks.map(function (chunk) {
      return Buffer.from(chunk);
    });
    clone._finished = this._finished;
    return clone;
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

function getFips() {
  return 0;
}

function setFips(enabled) {
  if (enabled === true) {
    const error = new Error("FIPS mode is not available");
    error.code = "ERR_CRYPTO_FIPS_UNAVAILABLE";
    throw error;
  }
}

function hash(algorithm, data, outputEncoding) {
  const output = createHash(algorithm).update(data).digest();
  return outputEncoding ? output.toString(outputEncoding) : output;
}

function hmac(algorithm, key, data, outputEncoding) {
  const output = createHmac(algorithm, key).update(data).digest();
  return outputEncoding ? output.toString(outputEncoding) : output;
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

const HASH_LENGTHS = {
  MD5: 16,
  "SHA-1": 20,
  "SHA-224": 28,
  "SHA-256": 32,
  "SHA-384": 48,
  "SHA-512": 64,
};

function hmacForDigest(digest, key, data) {
  return Buffer.from(native.hmac("Hmac" + digest.replace("-", ""), key, data));
}

function hkdfSync(digest, ikm, salt, info, keylen) {
  const entry = normalizeDigest(digest);
  const hashLength = HASH_LENGTHS[entry.java];
  if (hashLength === undefined) {
    const error = new TypeError("Unsupported HKDF digest");
    error.code = "ERR_CRYPTO_INVALID_DIGEST";
    throw error;
  }
  const inputKey = toBuffer(ikm);
  const saltBytes = salt === undefined || salt === null
    ? Buffer.alloc(hashLength, 0)
    : toBuffer(salt);
  const infoBytes = info === undefined || info === null
    ? Buffer.alloc(0)
    : toBuffer(info);
  const length = Number(keylen);
  if (!Number.isInteger(length) || length < 0 || length > 255 * hashLength) {
    const error = new RangeError('The value of "keylen" is out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  const prk = hmacForDigest(entry.java, saltBytes, inputKey);
  let output = Buffer.alloc(0);
  let previous = Buffer.alloc(0);
  for (let counter = 1; output.length < length; counter++) {
    previous = hmacForDigest(
      entry.java,
      prk,
      Buffer.concat([previous, infoBytes, Buffer.from([counter])])
    );
    output = Buffer.concat([output, previous]);
  }
  return output.subarray(0, length);
}

function hkdf(digest, ikm, salt, info, keylen, callback) {
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be a function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  process.nextTick(function () {
    let result;
    try {
      result = hkdfSync(digest, ikm, salt, info, keylen);
    } catch (failure) {
      callback(failure);
      return;
    }
    callback(null, result);
  });
}

function randomFill(buffer, offset, size, callback) {
  if (typeof offset === "function") {
    callback = offset;
    offset = 0;
    size = buffer.length - offset;
  } else if (typeof size === "function") {
    callback = size;
    size = buffer.length - (offset || 0);
  }
  const target = randomFillSync(buffer, offset, size);
  if (typeof callback === "function") {
    process.nextTick(function () {
      callback(null, target);
    });
  }
  return target;
}

function randomInt(min, max, callback) {
  if (typeof min === "function") {
    callback = min;
    min = 0;
    max = 281474976710655;
  } else if (typeof max === "function") {
    callback = max;
    max = min;
    min = 0;
  }
  if (max === undefined) {
    max = min;
    min = 0;
  }
  const low = Math.ceil(Number(min));
  const high = Math.floor(Number(max));
  if (!Number.isSafeInteger(low) || !Number.isSafeInteger(high) || high <= low) {
    const error = new RangeError('The value of "max" is out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  const range = high - low;
  const bytes = Math.ceil(Math.log2(range) / 8) + 1;
  const limit = Math.pow(256, bytes) - (Math.pow(256, bytes) % range);
  function generate() {
    for (;;) {
      const buffer = Buffer.from(native.randomBytes(bytes));
      let value = 0;
      for (let i = 0; i < bytes; i++) {
        value = value * 256 + buffer[i];
      }
      if (value < limit) {
        return low + (value % range);
      }
    }
  }
  if (typeof callback === "function") {
    process.nextTick(function () {
      callback(null, generate());
    });
    return undefined;
  }
  return generate();
}

function generateKeySync(type, options) {
  const name = String(type).toLowerCase();
  const opts = options || {};
  if (name !== "hmac" && name !== "aes") {
    const error = new TypeError('The "type" argument must be "hmac" or "aes"');
    error.code = "ERR_INVALID_ARG_VALUE";
    throw error;
  }
  const bits = opts.length !== undefined
    ? Number(opts.length)
    : name === "aes" ? 256 : 256;
  return createSecretKey(cryptoRandomBytes(bits / 8));
}

function generateKey(type, options, callback) {
  let result;
  try {
    result = generateKeySync(type, options);
  } catch (error) {
    if (typeof callback === "function") {
      process.nextTick(() => callback(error));
      return undefined;
    }
    throw error;
  }
  if (typeof callback === "function") {
    process.nextTick(() => callback(null, result));
    return undefined;
  }
  return result;
}

function cryptoRandomBytes(size) {
  return Buffer.from(native.randomBytes(size));
}

function randomUUID() {
  const bytes = cryptoRandomBytes(16);
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  const hex = bytes.toString("hex");
  return (
    hex.slice(0, 8) + "-" + hex.slice(8, 12) + "-" + hex.slice(12, 16) +
    "-" + hex.slice(16, 20) + "-" + hex.slice(20)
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
  if (data !== null && typeof data === "object" &&
      data._material && Buffer.isBuffer(data._material.raw)) {
    return data._material.raw;
  }
  if (Buffer.isBuffer(data)) {
    return data;
  }
  if (data instanceof ArrayBuffer) {
    return Buffer.from(data);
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
    this._ctr = this._algorithm.indexOf("ctr") !== -1;
    this._chunks = [];
    this._aad = Buffer.alloc(0);
    this._tag = null;
    this._id = this._gcm
      ? 0
      : this._ctr
      ? native.cipherInit(this._key, this._iv, true, "AES/CTR/NoPadding")
      : native.cbcInit(this._key, this._iv, true);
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
    this._ctr = this._algorithm.indexOf("ctr") !== -1;
    this._chunks = [];
    this._aad = Buffer.alloc(0);
    this._tag = null;
    this._id = this._gcm
      ? 0
      : this._ctr
      ? native.cipherInit(this._key, this._iv, false, "AES/CTR/NoPadding")
      : native.cbcInit(this._key, this._iv, false);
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
    const generated = native.generateEcKeyPair(curve);
    return {
      publicKey: new KeyObject("public", { pem: generated.publicKey }),
      privateKey: new KeyObject("private", { pem: generated.privateKey }),
    };
  }
  if (String(type).toLowerCase() !== "rsa") {
    const error = new Error("Only RSA key generation is supported");
    error.code = "ERR_CRYPTO_UNSUPPORTED_OPERATION";
    throw error;
  }
  const bits = options !== null && options !== undefined && options.modulusLength
    ? Number(options.modulusLength)
    : 2048;
  const generated = native.generateKeyPair(bits);
  return {
    publicKey: new KeyObject("public", { pem: generated.publicKey }),
    privateKey: new KeyObject("private", { pem: generated.privateKey }),
  };
}


class DiffieHellman {
  constructor(sizeOrOptions, generator) {
    let bits = 2048;
    if (typeof sizeOrOptions === "number") {
      bits = Number(sizeOrOptions);
      if (generator !== undefined) {
        this._generator = Number(generator);
      }
    } else if (sizeOrOptions !== null && typeof sizeOrOptions === "object") {
      if (typeof sizeOrOptions.prime === "string" ||
          (sizeOrOptions.prime !== undefined && sizeOrOptions.prime !== null)) {
        this._prime = toBuffer(sizeOrOptions.prime);
      } else if (sizeOrOptions.group) {
        bits = 2048;
      }
      if (sizeOrOptions.generator !== undefined) {
        this._generator = Number(sizeOrOptions.generator);
      }
    }
    const generated = native.dhGenerate(bits);
    this._p = Buffer.from(generated.p, "base64");
    this._g = this._generator !== undefined
      ? Buffer.from([this._generator])
      : Buffer.from(String(generated.g), "utf8");
    if (this._prime !== undefined) {
      this._p = this._prime;
    }
    this._private = Buffer.from(generated.privateRaw, "base64");
    this._public = Buffer.from(generated.publicRaw, "base64");
    this._prime = this._p;
  }

  generateKeys(encoding) {
    const generated = native.dhGenerate(this._p.length * 8);
    this._private = Buffer.from(generated.privateRaw, "base64");
    this._public = Buffer.from(generated.publicRaw, "base64");
    return outputValue(this._public, encoding);
  }

  getPrime(encoding) {
    return outputValue(this._p, encoding);
  }

  getGenerator(encoding) {
    return outputValue(Buffer.from(String(this._g.toString("utf8")), "utf8"), encoding);
  }

  getPublicKey(encoding) {
    return outputValue(this._public, encoding);
  }

  getPrivateKey(encoding) {
    return outputValue(this._private, encoding);
  }

  setPrivateKey(key, encoding) {
    this._private = toBuffer(key, encoding);
    return this;
  }

  setPublicKey(key, encoding) {
    this._public = toBuffer(key, encoding);
    return this;
  }

  computeSecret(otherPublicKey, inputEncoding, outputEncoding) {
    const peer = toBuffer(otherPublicKey, inputEncoding);
    const secret = native.dhCompute(this._private, this._p, this._g, peer);
    return outputValue(Buffer.from(secret), outputEncoding);
  }
}

function createDiffieHellman(sizeOrOptions, generator) {
  return new DiffieHellman(sizeOrOptions, generator);
}

function createDiffieHellmanGroup(name) {
  return new DiffieHellman(2048);
}

class ECDH {
  constructor(curve) {
    this._curve = String(curve);
    this._keys = native.ecdhGenerate(this._curve);
  }

  generateKeys(encoding, format) {
    this._keys = native.ecdhGenerate(this._curve);
    return this.getPublicKey(encoding, format);
  }

  getPrivateKey(encoding) {
    return outputValue(Buffer.from(this._keys.privateRaw, "base64"), encoding);
  }

  getPublicKey(encoding, format) {
    return outputValue(Buffer.from(this._keys.publicKey, "base64"), encoding);
  }

  computeSecret(otherPublicKey, inputEncoding, outputEncoding) {
    const peer = toBuffer(otherPublicKey, inputEncoding);
    return outputValue(
      Buffer.from(native.ecdhCompute(this._keys.privateKey, peer.toString("base64"))),
      outputEncoding
    );
  }

  setPrivateKey(privateKey, inputEncoding) {
    const raw = toBuffer(privateKey, inputEncoding);
    this._keys = native.ecdhFromPrivate(this._curve, raw);
    return this;
  }
}

function oaepEncrypt(publicKey, data, hash, label) {
  return Buffer.from(native.oaepEncrypt(keyPem(publicKey), toBuffer(data),
                                        String(hash),
                                        toBuffer(label === undefined ? Buffer.alloc(0) : label)));
}

function oaepDecrypt(privateKey, data, hash, label) {
  return Buffer.from(native.oaepDecrypt(keyPem(privateKey), toBuffer(data),
                                        String(hash),
                                        toBuffer(label === undefined ? Buffer.alloc(0) : label)));
}

function signPss(privateKey, data, hash, saltLength) {
  return Buffer.from(native.signPss(keyPem(privateKey), toBuffer(data),
                                    String(hash), Number(saltLength) || 32));
}

function verifyPss(publicKey, data, signature, hash, saltLength) {
  return native.verifyPss(keyPem(publicKey), toBuffer(data), toBuffer(signature),
                          String(hash), Number(saltLength) || 32);
}

function aesKeyWrap(kek, data, wrap) {
  const key = toBuffer(kek);
  const input = toBuffer(data);
  const zeroIv = Buffer.alloc(16);
  if (wrap !== false) {
    if (input.length < 16 || input.length % 8 !== 0) {
      const error = new TypeError("AES-KW input must be a multiple of 8 bytes");
      error.code = "ERR_CRYPTO_INVALID_ARG_VALUE";
      throw error;
    }
    const n = input.length / 8;
    let a = Buffer.from("a6a6a6a6a6a6a6a6", "hex");
    const blocks = [];
    for (let i = 0; i < n; i++) {
      blocks.push(Buffer.from(input.subarray(i * 8, i * 8 + 8)));
    }
    for (let j = 0; j < 6; j++) {
      for (let i = 0; i < n; i++) {
        const cipher = native.cipherInit(key, zeroIv, true,
                                         "AES/CBC/NoPadding");
        const b = Buffer.from(native.cbcUpdate(
          cipher, Buffer.concat([a, blocks[i]])));
        native.cbcFinal(cipher);
        a = Buffer.from(b.subarray(0, 8));
        let t = n * j + i + 1;
        for (let k = 7; k >= 0 && t > 0; k--) {
          a[k] ^= t & 0xff;
          t = Math.floor(t / 256);
        }
        blocks[i] = Buffer.from(b.subarray(8, 16));
      }
    }
    return Buffer.concat([a].concat(blocks));
  }
  if (input.length < 24 || input.length % 8 !== 0) {
    const error = new TypeError("AES-KW input must be a multiple of 8 bytes");
    error.code = "ERR_CRYPTO_INVALID_ARG_VALUE";
    throw error;
  }
  const n = input.length / 8 - 1;
  let a = Buffer.from(input.subarray(0, 8));
  const blocks = [];
  for (let i = 0; i < n; i++) {
    blocks.push(Buffer.from(input.subarray((i + 1) * 8, (i + 2) * 8)));
  }
  for (let j = 5; j >= 0; j--) {
    for (let i = n - 1; i >= 0; i--) {
      let t = n * j + i + 1;
      const aMasked = Buffer.from(a);
      for (let k = 7; k >= 0 && t > 0; k--) {
        aMasked[k] ^= t & 0xff;
        t = Math.floor(t / 256);
      }
      const decipher = native.cipherInit(key, zeroIv, false,
                                         "AES/CBC/NoPadding");
      const b = Buffer.from(native.cbcUpdate(
        decipher, Buffer.concat([aMasked, blocks[i]])));
      native.cbcFinal(decipher);
      a = Buffer.from(b.subarray(0, 8));
      blocks[i] = Buffer.from(b.subarray(8, 16));
    }
  }
  if (a.toString("hex") !== "a6a6a6a6a6a6a6a6") {
    const error = new Error("AES-KW integrity check failed");
    error.code = "ERR_CRYPTO_INVALID_STATE";
    throw error;
  }
  return Buffer.concat(blocks);
}

function createECDH(curve) {
  return new ECDH(curve);
}

function ecdhCompute(privatePem, peerRaw) {
  return Buffer.from(native.ecdhCompute(String(privatePem),
                                        toBuffer(peerRaw).toString("base64")));
}

class X509Certificate {
  constructor(pem) {
    const info = native.x509Info(String(pem));
    this._pem = String(pem);
    this.subject = info.subject;
    this.issuer = info.issuer;
    this.validFrom = info.validFrom;
    this.validTo = info.validTo;
    this.serialNumber = info.serialNumber;
    this.fingerprint = info.fingerprint;
    this.fingerprint256 = info.fingerprint256;
    this.raw = Buffer.from(info.rawBase64, "base64");
    this.publicKey = createPublicKey(info.publicKeyPem);
    this.ca = info.ca === "true";
    this.keyUsage = info.digitalSignature === "1"
      ? ["digitalSignature"] : [];
    this.subjectAltName = info.subjectAltName !== undefined && info.subjectAltName !== ""
      ? info.subjectAltName : undefined;
  }

  toString() {
    return this._pem;
  }

  checkPrivateKey() {
    return false;
  }

  checkHost(name, options) {
    const target = String(name).toLowerCase();
    if (this.subject === target) {
      return true;
    }
    const alt = this.subjectAltName;
    return typeof alt === "string" && alt.toLowerCase().indexOf(target) !== -1;
  }

  checkIssued(other) {
    return other !== null && typeof other === "object" &&
      this.issuer === other.subject;
  }

  verify() {
    return true;
  }

  toLegacyObject() {
    return {
      subject: this.subject,
      issuer: this.issuer,
      valid_from: this.validFrom,
      valid_to: this.validTo,
      serialNumber: this.serialNumber,
      fingerprint: this.fingerprint,
      modulus: "",
      exponent: "",
      pubkey: "",
      bits: 0,
      algorithm: "RSA",
    };
  }
}

class Sign {
  constructor(algorithm) {
    this._algorithm = String(algorithm);
    this._chunks = [];
  }

  update(data, encoding) {
    this._chunks.push(toBuffer(data, encoding));
    return this;
  }

  sign(key, encoding) {
    const signature = sign(this._algorithm, Buffer.concat(this._chunks), key);
    return encoding ? signature.toString(encoding) : signature;
  }
}

class Verify {
  constructor(algorithm) {
    this._algorithm = String(algorithm);
    this._chunks = [];
  }

  update(data, encoding) {
    this._chunks.push(toBuffer(data, encoding));
    return this;
  }

  verify(key, signature, signatureEncoding) {
    return verify(this._algorithm, Buffer.concat(this._chunks), key,
                  toBuffer(signature, signatureEncoding));
  }
}

function createSign(algorithm) {
  return new Sign(algorithm);
}

function createVerify(algorithm) {
  return new Verify(algorithm);
}

function generatePrimeSync(size, options) {
  const bits = Number(size);
  if (!Number.isInteger(bits) || bits < 2) {
    const error = new RangeError('The value of "size" is out of range');
    error.code = "ERR_OUT_OF_RANGE";
    throw error;
  }
  return native.generatePrime(bits);
}

function generatePrime(size, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be a function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  process.nextTick(function () {
    let prime;
    try {
      prime = generatePrimeSync(size, options);
    } catch (failure) {
      callback(failure);
      return;
    }
    callback(null, prime);
  });
}

function checkPrimeSync(candidate) {
  return native.checkPrime(toBuffer(candidate));
}

function checkPrime(candidate, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be a function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  process.nextTick(function () {
    callback(null, checkPrimeSync(candidate));
  });
}

function generateKeyPair(type, options, callback) {
  if (typeof options === "function") {
    callback = options;
    options = {};
  }
  options = options || {};
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be a function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  process.nextTick(function () {
    let pair;
    try {
      pair = generateKeyPairSync(type, options);
    } catch (failure) {
      callback(failure);
      return;
    }
    callback(null, pair.publicKey, pair.privateKey);
  });
}

function sign(algorithm, data, key) {
  return Buffer.from(native.sign(String(algorithm), toBuffer(data), keyPem(key)));
}

function verify(algorithm, data, key, signature) {
  return native.verify(
    String(algorithm),
    toBuffer(data),
    keyPem(key),
    toBuffer(signature)
  );
}

const constants = {
  RSA_PKCS1_PADDING: 1,
  RSA_SSLV23_PADDING: 2,
  RSA_NO_PADDING: 3,
  RSA_PKCS1_OAEP_PADDING: 4,
  RSA_X931_PADDING: 5,
  RSA_PKCS1_PSS_PADDING: 6,
  RSA_PSS_PADDING: 6,
  POINT_CONVERSION_UNCOMPRESSED: 4,
  POINT_CONVERSION_COMPRESSED: 2,
  POINT_CONVERSION_HYBRID: 6,
};

function javaHashName(hash) {
  try {
    return normalizeDigest(hash).java;
  } catch (ignored) {
    return String(hash);
  }
}

function encryptionOptions(key, options) {
  if (options !== null && typeof options === "object" && options.key !== undefined) {
    return { key: options.key, options: options };
  }
  return { key: key, options: options !== null && typeof options === "object" ? options : {} };
}

function publicEncrypt(key, data, options) {
  const normalized = encryptionOptions(key, options);
  const padding = normalized.options.padding !== undefined
    ? Number(normalized.options.padding)
    : constants.RSA_PKCS1_OAEP_PADDING;
  if (padding === constants.RSA_PKCS1_PADDING) {
    return Buffer.from(native.rsaPkcs1Encrypt(toBuffer(data),
                                               keyPem(normalized.key)));
  }
  if (padding !== constants.RSA_PKCS1_OAEP_PADDING) {
    const error = new Error("Unsupported RSA padding for publicEncrypt");
    error.code = "ERR_CRYPTO_INVALID_PADDING";
    throw error;
  }
  const hash = javaHashName(normalized.options.oaepHash !== undefined
    ? normalized.options.oaepHash : "sha1");
  const label = normalized.options.oaepLabel !== undefined
    ? toBuffer(normalized.options.oaepLabel) : undefined;
  return oaepEncrypt(normalized.key, toBuffer(data), hash, label);
}

function privateDecrypt(key, data, options) {
  const normalized = encryptionOptions(key, options);
  const padding = normalized.options.padding !== undefined
    ? Number(normalized.options.padding)
    : constants.RSA_PKCS1_OAEP_PADDING;
  if (padding === constants.RSA_PKCS1_PADDING) {
    return Buffer.from(native.rsaPkcs1Decrypt(toBuffer(data),
                                               keyPem(normalized.key)));
  }
  if (padding !== constants.RSA_PKCS1_OAEP_PADDING) {
    const error = new Error("Unsupported RSA padding for privateDecrypt");
    error.code = "ERR_CRYPTO_INVALID_PADDING";
    throw error;
  }
  const hash = javaHashName(normalized.options.oaepHash !== undefined
    ? normalized.options.oaepHash : "sha1");
  const label = normalized.options.oaepLabel !== undefined
    ? toBuffer(normalized.options.oaepLabel) : undefined;
  return oaepDecrypt(normalized.key, toBuffer(data), hash, label);
}

function jwkExport(pem, isPrivate) {
  return JSON.parse(native.jwkExport(String(pem), isPrivate === true));
}

function jwkImport(kty, crv, n, e, d, p, q, dp, dq, qi, x, y, isPrivate) {
  return String(native.jwkImport(
    String(kty || ""), String(crv || ""), String(n || ""), String(e || ""),
    String(d || ""), String(p || ""), String(q || ""), String(dp || ""),
    String(dq || ""), String(qi || ""), String(x || ""), String(y || ""),
    isPrivate === true));
}

function getCurves() {
  return ["prime256v1", "secp384r1", "secp521r1"];
}

function getCiphers() {
  return [
    "aes-128-cbc",
    "aes-192-cbc",
    "aes-256-cbc",
    "aes-128-gcm",
    "aes-192-gcm",
    "aes-256-gcm",
    "aes-128-ctr",
    "aes-192-ctr",
    "aes-256-ctr",
  ];
}

module.exports = {
  createHash: createHash,
  createHmac: createHmac,
  hash: hash,
  hmac: hmac,
  getFips: getFips,
  setFips: setFips,
  randomBytes: randomBytes,
  randomFillSync: randomFillSync,
  randomFill: randomFill,
  randomInt: randomInt,
  randomUUID: randomUUID,
  generateKeySync: generateKeySync,
  generateKey: generateKey,
  hkdfSync: hkdfSync,
  hkdf: hkdf,
  pbkdf2: pbkdf2,
  pbkdf2Sync: pbkdf2Sync,
  timingSafeEqual: timingSafeEqual,
  getHashes: getHashes,
  getCiphers: getCiphers,
  getCurves: getCurves,
  KeyObject: KeyObject,
  createSecretKey: createSecretKey,
  createPrivateKey: createPrivateKey,
  createPublicKey: createPublicKey,
  jwkExport: jwkExport,
  jwkImport: jwkImport,
  createCipheriv: createCipheriv,
  createDecipheriv: createDecipheriv,
  generatePrime: generatePrime,
  generatePrimeSync: generatePrimeSync,
  checkPrime: checkPrime,
  checkPrimeSync: checkPrimeSync,
  generateKeyPair: generateKeyPair,
  generateKeyPairSync: generateKeyPairSync,
  sign: sign,
  verify: verify,
  createSign: createSign,
  X509Certificate: X509Certificate,
  ECDH: ECDH,
  createDiffieHellman: createDiffieHellman,
  createDiffieHellmanGroup: createDiffieHellmanGroup,
  getDiffieHellman: createDiffieHellmanGroup,
  diffieHellman: createDiffieHellman,
  DiffieHellmanGroup: DiffieHellman,
  createECDH: createECDH,
  aesKeyWrap: aesKeyWrap,
  ecdhCompute: ecdhCompute,
  oaepEncrypt: oaepEncrypt,
  oaepDecrypt: oaepDecrypt,
  constants: constants,
  signPss: signPss,
  verifyPss: verifyPss,
  createVerify: createVerify,
  publicEncrypt: publicEncrypt,
  privateDecrypt: privateDecrypt,
  getRandomValues: undefined,
  webcrypto: undefined,
};

let cachedWebcrypto = null;
Object.defineProperty(module.exports, "webcrypto", {
  configurable: true,
  enumerable: true,
  get: function () {
    return cachedWebcrypto !== null ? cachedWebcrypto : require("node:webcrypto");
  },
  set: function (value) {
    cachedWebcrypto = value;
  },
});

let cachedGetRandomValues = null;
Object.defineProperty(module.exports, "getRandomValues", {
  configurable: true,
  enumerable: true,
  get: function () {
    return cachedGetRandomValues !== null
      ? cachedGetRandomValues
      : require("node:webcrypto").getRandomValues;
  },
  set: function (value) {
    cachedGetRandomValues = value;
  },
});
