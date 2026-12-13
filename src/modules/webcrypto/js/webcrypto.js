// node:webcrypto — Web Crypto API subset backed by node:crypto (JNI).
"use strict";

const crypto = require("node:crypto");

const DOMExceptionClass = typeof globalThis.DOMException === "function"
  ? globalThis.DOMException
  : class DOMException extends Error {
      constructor(message, name) {
        super(message === undefined ? "" : String(message));
        this.name = name === undefined ? "Error" : String(name);
        this.code = 0;
      }
    };

function toBuffer(data) {
  if (data instanceof ArrayBuffer) {
    return Buffer.from(data);
  }
  if (ArrayBuffer.isView(data)) {
    return Buffer.from(data.buffer, data.byteOffset, data.byteLength);
  }
  const error = new TypeError(
    'The "data" argument must be an ArrayBuffer or an ArrayBuffer view'
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
}

function algorithmName(algorithm) {
  if (typeof algorithm === "string") {
    return algorithm;
  }
  if (algorithm !== null && typeof algorithm === "object" && algorithm.name) {
    return String(algorithm.name);
  }
  throw new TypeError("Unsupported algorithm");
}

function arrayBuffer(buffer) {
  return buffer.buffer.slice(buffer.byteOffset, buffer.byteOffset + buffer.byteLength);
}

function bufferFrom(data) {
  if (data instanceof ArrayBuffer) {
    return Buffer.from(data);
  }
  if (ArrayBuffer.isView(data)) {
    return Buffer.from(data.buffer, data.byteOffset, data.byteLength);
  }
  return Buffer.from(data);
}

function base64UrlEncode(buffer) {
  return buffer.toString("base64").replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function base64UrlDecode(text) {
  const normalized = String(text).replace(/-/g, "+").replace(/_/g, "/");
  return Buffer.from(normalized, "base64");
}

function derFromPem(pem) {
  const lines = String(pem).split(/\r?\n/);
  let body = "";
  for (const line of lines) {
    if (line.indexOf("-----") === 0) {
      continue;
    }
    body += line.trim();
  }
  return Buffer.from(body, "base64");
}

function pemFromDer(der, label) {
  const body = der.toString("base64").replace(/(.{64})/g, "$1\n").replace(/\n$/, "");
  return "-----BEGIN " + label + "-----\n" + body + "\n-----END " + label + "-----\n";
}

function hashName(hash) {
  const name = typeof hash === "string" ? hash : hash && hash.name;
  return String(name || "SHA-256").toLowerCase().replace(/-/g, "");
}

function normalizeAlgorithm(algorithm) {
  if (typeof algorithm === "string") {
    return { name: algorithm };
  }
  if (algorithm === null || typeof algorithm !== "object" || !algorithm.name) {
    throw new TypeError("Unsupported algorithm");
  }
  return algorithm;
}

function makeKey(type, extractable, algorithm, usages, material) {
  return {
    type: type,
    extractable: extractable === true,
    algorithm: algorithm,
    usages: usages || [],
    _material: material || {},
  };
}

function aesKeyLength(algorithm) {
  const length = algorithm.length !== undefined ? Number(algorithm.length) : 256;
  if (length !== 128 && length !== 192 && length !== 256) {
    throw new TypeError("AES key length must be 128, 192 or 256 bits");
  }
  return length;
}

function ecdsaSize(key) {
  const curve = key !== null && key.algorithm !== undefined &&
    key.algorithm.namedCurve !== undefined
    ? String(key.algorithm.namedCurve)
    : "P-256";
  return curve === "P-384" ? 48 : curve === "P-521" ? 66 : 32;
}

function derReadLength(bytes, state) {
  let length = bytes[state.pos++];
  if ((length & 0x80) !== 0) {
    const count = length & 0x7f;
    length = 0;
    for (let i = 0; i < count; i++) {
      length = (length << 8) | bytes[state.pos++];
    }
  }
  return length;
}

function derIntToFixed(bytes, state, size) {
  if (bytes[state.pos++] !== 0x02) {
    throw new DOMExceptionClass("invalid DER signature", "OperationError");
  }
  const length = derReadLength(bytes, state);
  let value = bytes.slice(state.pos, state.pos + length);
  state.pos += length;
  if (value.length > size && value[0] === 0) {
    value = value.slice(1);
  }
  const output = Buffer.alloc(size);
  value.copy(output, size - value.length);
  return output;
}

function ecdsaDerToRaw(signature, size) {
  const bytes = bufferFrom(signature);
  const state = { pos: 0 };
  if (bytes[state.pos++] !== 0x30) {
    throw new DOMExceptionClass("invalid DER signature", "OperationError");
  }
  derReadLength(bytes, state);
  const r = derIntToFixed(bytes, state, size);
  const s = derIntToFixed(bytes, state, size);
  return Buffer.concat([r, s]);
}

function derEncodeLength(length) {
  if (length < 0x80) {
    return Buffer.from([length]);
  }
  const bytes = [];
  while (length > 0) {
    bytes.unshift(length & 0xff);
    length >>= 8;
  }
  return Buffer.from([0x80 | bytes.length].concat(bytes));
}

function derEncodeInt(value) {
  let bytes = value;
  while (bytes.length > 1 && bytes[0] === 0) {
    bytes = bytes.slice(1);
  }
  if ((bytes[0] & 0x80) !== 0) {
    bytes = Buffer.concat([Buffer.from([0]), bytes]);
  }
  return Buffer.concat([Buffer.from([0x02]), derEncodeLength(bytes.length), bytes]);
}

function ecdsaRawToDer(signature, size) {
  const bytes = bufferFrom(signature);
  if (bytes.length !== size * 2) {
    throw new DOMExceptionClass("invalid ECDSA signature length", "OperationError");
  }
  const body = Buffer.concat([
    derEncodeInt(bytes.subarray(0, size)),
    derEncodeInt(bytes.subarray(size)),
  ]);
  return Buffer.concat([Buffer.from([0x30]), derEncodeLength(body.length), body]);
}

function ensureAesKey(key) {
  if (!key || key.type !== "secret" || !key._material || !key._material.raw) {
    throw new TypeError("AES key is required");
  }
  return key._material.raw;
}

function ensurePrivateKey(key) {
  if (!key || key.type !== "private" || !key._material) {
    throw new TypeError("A private key is required");
  }
  if (key._material.privatePem) {
    return key._material.privatePem;
  }
  if (key._material.pem) {
    return key._material.pem;
  }
  throw new TypeError("A private key is required");
}

function ensurePublicKey(key) {
  if (!key || key.type !== "public" || !key._material) {
    throw new TypeError("A public key is required");
  }
  if (key._material.publicPem) {
    return key._material.publicPem;
  }
  if (key._material.pem) {
    return key._material.pem;
  }
  throw new TypeError("A public key is required");
}

const subtle = {
  digest: async function digest(algorithm, data) {
    const name = algorithmName(algorithm);
    const hash = crypto.createHash(name).update(toBuffer(data)).digest();
    return arrayBuffer(hash);
  },

  generateKey: async function generateKey(algorithm, extractable, usages) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (name === "AES-GCM" || name === "AES-CTR" || name === "AES-CBC" ||
        name === "AES-KW") {
      const bits = aesKeyLength(normalized);
      const raw = crypto.randomBytes(bits / 8);
      return makeKey("secret", extractable, { name: normalized.name, length: bits },
                     usages, { raw: raw });
    }
    if (name === "HMAC") {
      const bits = normalized.length !== undefined ? Number(normalized.length) : 256;
      const raw = crypto.randomBytes(bits / 8);
      return makeKey("secret", extractable,
                     { name: normalized.name, hash: normalized.hash || { name: "SHA-256" } },
                     usages, { raw: raw });
    }
    if (name === "ECDH") {
      const curve = normalized.namedCurve !== undefined
        ? String(normalized.namedCurve) : "P-256";
      const ecdh = crypto.createECDH(curve);
      ecdh.generateKeys();
      const publicRaw = ecdh.getPublicKey();
      return {
        publicKey: makeKey("public", extractable, normalized, usages,
                           { ecdhRaw: publicRaw }),
        privateKey: makeKey("private", extractable, normalized, usages,
                            { ecdhPem: ecdh._keys.privateKey,
                              ecdhRaw: publicRaw }),
      };
    }
    if (name === "ECDSA") {
      const pair = crypto.generateKeyPairSync("ec", {
        namedCurve: normalized.namedCurve !== undefined
          ? String(normalized.namedCurve)
          : "P-256",
      });
      return {
        publicKey: makeKey("public", extractable, normalized, usages,
                           { publicPem: pair.publicKey.export() }),
        privateKey: makeKey("private", extractable, normalized, usages,
                            { privatePem: pair.privateKey.export() }),
      };
    }
    if (name === "RSASSA-PKCS1-V1_5" || name === "RSA-PSS" || name === "RSA-OAEP") {
      const pair = crypto.generateKeyPairSync("rsa", {
        modulusLength: normalized.modulusLength !== undefined
          ? Number(normalized.modulusLength)
          : 2048,
      });
      return {
        publicKey: makeKey("public", extractable, normalized, usages,
                           { publicPem: pair.publicKey.export() }),
        privateKey: makeKey("private", extractable, normalized, usages,
                            { privatePem: pair.privateKey.export() }),
      };
    }
    throw new DOMExceptionClass("Unsupported algorithm: " + name, "NotSupportedError");
  },

  importKey: async function importKey(format, keyData, algorithm, extractable, usages) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (format === "jwk") {
      if (keyData === null || typeof keyData !== "object") {
        throw new DOMExceptionClass("Invalid JWK", "DataError");
      }
      if (keyData.kty === "RSA" || keyData.kty === "EC") {
        const isPrivate = keyData.d !== undefined;
        const pem = crypto.jwkImport(
          keyData.kty, keyData.crv, keyData.n, keyData.e, keyData.d,
          keyData.p, keyData.q, keyData.dp, keyData.dq, keyData.qi,
          keyData.x, keyData.y, isPrivate);
        return isPrivate
          ? makeKey("private", extractable, normalized, usages, { privatePem: pem })
          : makeKey("public", extractable, normalized, usages, { publicPem: pem });
      }
      if (keyData.kty !== "oct") {
        throw new DOMExceptionClass("Unsupported JWK kty", "NotSupportedError");
      }
      const raw = base64UrlDecode(keyData.k);
      if (name === "AES-GCM" || name === "AES-CBC" || name === "AES-CTR" ||
          name === "AES-KW") {
        return makeKey("secret", extractable, normalized, usages, { raw: raw });
      }
      if (name === "HMAC") {
        return makeKey("secret", extractable,
                       { name: normalized.name, hash: normalized.hash || { name: "SHA-256" } },
                       usages, { raw: raw });
      }
      throw new DOMExceptionClass("Unsupported JWK algorithm", "NotSupportedError");
    }
    if (format === "raw") {
      const raw = bufferFrom(keyData);
      if (name === "ECDH") {
        return makeKey("public", extractable, normalized, usages,
                       { ecdhRaw: raw });
      }
      if (name === "AES-GCM" || name === "AES-CBC" || name === "AES-CTR" ||
          name === "AES-KW") {
        return makeKey("secret", extractable, normalized, usages, { raw: raw });
      }
      if (name === "HMAC") {
        return makeKey("secret", extractable,
                       { name: normalized.name, hash: normalized.hash || { name: "SHA-256" } },
                       usages, { raw: raw });
      }
    }
    if (format === "spki") {
      return makeKey("public", extractable, normalized, usages,
                     { publicPem: pemFromDer(bufferFrom(keyData), "PUBLIC KEY") });
    }
    if (format === "pkcs8") {
      const pem = pemFromDer(bufferFrom(keyData), "PRIVATE KEY");
      if (name === "ECDH") {
        return makeKey("private", extractable, normalized, usages,
                       { ecdhPem: pem });
      }
      return makeKey("private", extractable, normalized, usages,
                     { privatePem: pem });
    }
    throw new DOMExceptionClass("Unsupported key format: " + format, "NotSupportedError");
  },

  exportKey: async function exportKey(format, key) {
    if (format === "raw" && key._material && key._material.ecdhRaw) {
      return arrayBuffer(Buffer.from(key._material.ecdhRaw));
    }
    if (format === "raw" && key._material && key._material.raw) {
      return arrayBuffer(Buffer.from(key._material.raw));
    }
    if (format === "spki" && key._material && key._material.publicPem) {
      return arrayBuffer(derFromPem(key._material.publicPem));
    }
    if (format === "pkcs8" && key._material && key._material.privatePem) {
      return arrayBuffer(derFromPem(key._material.privatePem));
    }
    if (format === "jwk") {
      if (key.type === "secret" && key._material && key._material.raw) {
        return {
          kty: "oct",
          k: base64UrlEncode(Buffer.from(key._material.raw)),
          alg: key.algorithm.name,
          ext: key.extractable,
          key_ops: key.usages.slice(),
        };
      }
      const pem = key._material && (key._material.privatePem || key._material.publicPem);
      if (pem === undefined) {
        throw new DOMExceptionClass("Key material is not exportable", "InvalidAccessError");
      }
      const jwk = crypto.jwkExport(pem, key._material.privatePem !== undefined);
      jwk.ext = key.extractable;
      jwk.key_ops = key.usages.slice();
      return jwk;
    }
    throw new DOMExceptionClass("Key is not extractable in this format", "InvalidAccessError");
  },

  encrypt: async function encrypt(algorithm, key, data) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (name === "RSA-OAEP") {
      const hash = hashName(normalized.hash);
      const label = normalized.label !== undefined
        ? bufferFrom(normalized.label) : Buffer.alloc(0);
      return arrayBuffer(crypto.oaepEncrypt(ensurePublicKey(key),
                                            bufferFrom(data), hash, label));
    }
    if (name === "AES-CTR") {
      const ctrKey = ensureAesKey(key);
      const counter = bufferFrom(normalized.counter);
      const ctr = crypto.createCipheriv(
        "aes-" + ctrKey.length * 8 + "-ctr", ctrKey, counter);
      return arrayBuffer(
        Buffer.concat([ctr.update(bufferFrom(data)), ctr.final()]));
    }
    if (name === "AES-CBC") {
      const cbcKey = ensureAesKey(key);
      const cbcIv = bufferFrom(normalized.iv);
      const cbc = crypto.createCipheriv(
        "aes-" + cbcKey.length * 8 + "-cbc", cbcKey, cbcIv);
      return arrayBuffer(
        Buffer.concat([cbc.update(bufferFrom(data)), cbc.final()]));
    }
    if (name !== "AES-GCM") {
      throw new DOMExceptionClass("Unsupported encryption algorithm: " + name,
                             "NotSupportedError");
    }
    const rawKey = ensureAesKey(key);
    const iv = bufferFrom(normalized.iv);
    const cipher = crypto.createCipheriv(
      "aes-" + rawKey.length * 8 + "-gcm", rawKey, iv);
    if (normalized.additionalData !== undefined) {
      cipher.setAAD(bufferFrom(normalized.additionalData));
    }
    const ciphertext = Buffer.concat([cipher.update(bufferFrom(data)), cipher.final()]);
    const tag = cipher.getAuthTag();
    return arrayBuffer(Buffer.concat([ciphertext, tag]));
  },

  decrypt: async function decrypt(algorithm, key, data) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (name === "RSA-OAEP") {
      const hash = hashName(normalized.hash);
      const label = normalized.label !== undefined
        ? bufferFrom(normalized.label) : Buffer.alloc(0);
      return arrayBuffer(crypto.oaepDecrypt(ensurePrivateKey(key),
                                            bufferFrom(data), hash, label));
    }
    if (name === "AES-CTR") {
      const ctrKey = ensureAesKey(key);
      const counter = bufferFrom(normalized.counter);
      const ctr = crypto.createDecipheriv(
        "aes-" + ctrKey.length * 8 + "-ctr", ctrKey, counter);
      return arrayBuffer(
        Buffer.concat([ctr.update(bufferFrom(data)), ctr.final()]));
    }
    if (name === "AES-CBC") {
      const cbcKey = ensureAesKey(key);
      const cbcIv = bufferFrom(normalized.iv);
      const cbc = crypto.createDecipheriv(
        "aes-" + cbcKey.length * 8 + "-cbc", cbcKey, cbcIv);
      return arrayBuffer(
        Buffer.concat([cbc.update(bufferFrom(data)), cbc.final()]));
    }
    if (name !== "AES-GCM") {
      throw new DOMExceptionClass("Unsupported decryption algorithm: " + name,
                             "NotSupportedError");
    }
    const rawKey = ensureAesKey(key);
    const iv = bufferFrom(normalized.iv);
    const combined = bufferFrom(data);
    const ciphertext = combined.subarray(0, combined.length - 16);
    const tag = combined.subarray(combined.length - 16);
    const decipher = crypto.createDecipheriv(
      "aes-" + rawKey.length * 8 + "-gcm", rawKey, iv);
    decipher.setAuthTag(tag);
    if (normalized.additionalData !== undefined) {
      decipher.setAAD(bufferFrom(normalized.additionalData));
    }
    return arrayBuffer(
      Buffer.concat([decipher.update(ciphertext), decipher.final()]));
  },

  sign: async function sign(algorithm, key, data) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (name === "HMAC") {
      return arrayBuffer(
        crypto.createHmac(hashName(key.algorithm.hash), ensureAesKey(key))
          .update(bufferFrom(data))
          .digest());
    }
    if (name === "RSA-PSS") {
      const hash = hashName(normalized.hash);
      const saltLength = normalized.saltLength !== undefined
        ? Number(normalized.saltLength)
        : hash === "SHA-384" ? 48 : hash === "SHA-512" ? 64 : 32;
      return arrayBuffer(crypto.signPss(ensurePrivateKey(key),
                                        bufferFrom(data), hash, saltLength));
    }
    if (name === "ECDSA" || name === "RSASSA-PKCS1-V1_5") {
      const signature = crypto.sign(hashName(normalized.hash),
                                    bufferFrom(data),
                                    ensurePrivateKey(key));
      if (name === "ECDH") {
      const curve = normalized.namedCurve !== undefined
        ? String(normalized.namedCurve) : "P-256";
      const ecdh = crypto.createECDH(curve);
      ecdh.generateKeys();
      const publicRaw = ecdh.getPublicKey();
      return {
        publicKey: makeKey("public", extractable, normalized, usages,
                           { ecdhRaw: publicRaw }),
        privateKey: makeKey("private", extractable, normalized, usages,
                            { ecdhPem: ecdh._keys.privateKey,
                              ecdhRaw: publicRaw }),
      };
    }
    if (name === "ECDSA") {
        return arrayBuffer(ecdsaDerToRaw(signature, ecdsaSize(key)));
      }
      return arrayBuffer(signature);
    }
    throw new DOMExceptionClass("Unsupported signing algorithm: " + name,
                           "NotSupportedError");
  },

  verify: async function verify(algorithm, key, signature, data) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (name === "HMAC") {
      const expected = crypto.createHmac(hashName(key.algorithm.hash), ensureAesKey(key))
        .update(bufferFrom(data))
        .digest();
      const provided = bufferFrom(signature);
      return expected.length === provided.length &&
        crypto.timingSafeEqual(expected, provided);
    }
    if (name === "RSA-PSS") {
      const hash = hashName(normalized.hash);
      const saltLength = normalized.saltLength !== undefined
        ? Number(normalized.saltLength)
        : hash === "SHA-384" ? 48 : hash === "SHA-512" ? 64 : 32;
      return crypto.verifyPss(ensurePublicKey(key), bufferFrom(data),
                              bufferFrom(signature), hash, saltLength);
    }
    if (name === "ECDSA" || name === "RSASSA-PKCS1-V1_5") {
      const provided = name === "ECDSA"
        ? ecdsaRawToDer(signature, ecdsaSize(key))
        : bufferFrom(signature);
      return crypto.verify(hashName(normalized.hash),
                           bufferFrom(data),
                           ensurePublicKey(key),
                           provided);
    }
    throw new DOMExceptionClass("Unsupported verification algorithm: " + name,
                           "NotSupportedError");
  },

  wrapKey: async function wrapKey(format, key, wrappingKey, wrapAlgorithm) {
    const wrapName = String(normalizeAlgorithm(wrapAlgorithm).name).toUpperCase();
    if (wrapName === "AES-KW") {
      if (key.type !== "secret" || !key._material.raw) {
        throw new DOMExceptionClass("AES-KW wraps secret keys only", "NotSupportedError");
      }
      return arrayBuffer(crypto.aesKeyWrap(ensureAesKey(wrappingKey),
                                           key._material.raw, true));
    }
    const exported = await subtle.exportKey(format, key);
    return subtle.encrypt(wrapAlgorithm, wrappingKey, exported);
  },

  unwrapKey: async function unwrapKey(format, wrappedKey, unwrappingKey,
                                      unwrapAlgorithm, unwrappedKeyAlgorithm,
                                      extractable, keyUsages) {
    const unwrapName = String(normalizeAlgorithm(unwrapAlgorithm).name).toUpperCase();
    let plaintext;
    if (unwrapName === "AES-KW") {
      plaintext = crypto.aesKeyWrap(ensureAesKey(unwrappingKey),
                                    bufferFrom(wrappedKey), false);
    } else {
      plaintext = await subtle.decrypt(unwrapAlgorithm, unwrappingKey,
                                       wrappedKey);
    }
    return subtle.importKey(format, plaintext, unwrappedKeyAlgorithm,
                            extractable, keyUsages || []);
  },

  deriveBits: async function deriveBits(algorithm, baseKey, length) {
    const normalized = normalizeAlgorithm(algorithm);
    const name = String(normalized.name).toUpperCase();
    if (name === "ECDH") {
      const peer = normalized.public;
      if (!peer || !peer._material || !peer._material.ecdhRaw ||
          !baseKey._material || !baseKey._material.ecdhPem) {
        throw new DOMExceptionClass("ECDH keys are not usable",
                                    "InvalidAccessError");
      }
      const bits = Number(length);
      const secret = crypto.ecdhCompute(baseKey._material.ecdhPem,
                                        peer._material.ecdhRaw);
      return arrayBuffer(secret.subarray(0, Math.ceil(bits / 8)));
    }
    if (name === "HKDF") {
      const bits = Number(length);
      if (!Number.isInteger(bits) || bits <= 0 || bits % 8 !== 0) {
        throw new DOMExceptionClass("Invalid HKDF length", "OperationError");
      }
      return crypto.hkdfSync(hashName(normalized.hash),
                             ensureAesKey(baseKey),
                             normalized.salt !== undefined
                               ? bufferFrom(normalized.salt) : undefined,
                             normalized.info !== undefined
                               ? bufferFrom(normalized.info) : undefined,
                             bits / 8);
    }
    if (name !== "PBKDF2") {
      throw new DOMExceptionClass("Unsupported derivation algorithm", "NotSupportedError");
    }
    const bits = Number(length);
    return arrayBuffer(
      crypto.pbkdf2Sync(ensureAesKey(baseKey),
                        bufferFrom(normalized.salt),
                        Number(normalized.iterations || 1),
                        Math.ceil(bits / 8),
                        hashName(normalized.hash)).subarray(0, Math.ceil(bits / 8)));
  },

  deriveKey: async function deriveKey(algorithm, baseKey, derivedKeyType,
                                      extractable, usages) {
    const normalized = normalizeAlgorithm(derivedKeyType);
    const raw = Buffer.from(
      await subtle.deriveBits(algorithm, baseKey,
                              normalized.length !== undefined
                                ? Number(normalized.length)
                                : 256));
    return makeKey("secret", extractable, normalized, usages, { raw: raw });
  },
};

function getRandomValues(array) {
  if (!ArrayBuffer.isView(array) || array instanceof DataView) {
    const error = new TypeError(
      'The "array" argument must be an integer typed array'
    );
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
  const bytes = crypto.randomBytes(array.byteLength);
  new Uint8Array(array.buffer, array.byteOffset, array.byteLength).set(bytes);
  return array;
}

function randomUUID() {
  const bytes = crypto.randomBytes(16);
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  const hex = bytes.toString("hex");
  return (
    hex.slice(0, 8) +
    "-" +
    hex.slice(8, 12) +
    "-" +
    hex.slice(12, 16) +
    "-" +
    hex.slice(16, 20) +
    "-" +
    hex.slice(20)
  );
}

class Crypto {
  constructor() {
    this.subtle = subtle;
  }

  getRandomValues(array) {
    return getRandomValues(array);
  }

  randomUUID() {
    return randomUUID();
  }
}

const cryptoSingleton = new Crypto();

const webcrypto = {
  Crypto: Crypto,
  subtle: subtle,
  getRandomValues: getRandomValues,
  randomUUID: randomUUID,
};

crypto.webcrypto = webcrypto;
crypto.getRandomValues = getRandomValues;
crypto.randomUUID = randomUUID;

module.exports = {
  subtle: subtle,
  getRandomValues: getRandomValues,
  randomUUID: randomUUID,
  webcrypto: webcrypto,
  Crypto: Crypto,
};
