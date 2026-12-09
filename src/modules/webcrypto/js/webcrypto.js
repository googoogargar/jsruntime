// node:webcrypto — Web Crypto API subset backed by node:crypto (JNI).
"use strict";

const crypto = require("node:crypto");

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

const subtle = {
  digest: async function digest(algorithm, data) {
    const name = algorithmName(algorithm);
    const hash = crypto.createHash(name).update(toBuffer(data)).digest();
    return hash.buffer.slice(hash.byteOffset, hash.byteOffset + hash.byteLength);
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

const webcrypto = {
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
};
