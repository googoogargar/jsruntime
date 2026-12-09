// node:stream/consumers — consume a readable stream into common values.
"use strict";

const { Buffer } = require("node:buffer");

function invalidChunk(chunk) {
  return new TypeError(
    "Unexpected stream chunk type: expected string or Buffer, received " +
      (chunk === null ? "null" : typeof chunk)
  );
}

async function buffer(input) {
  const chunks = [];
  for await (const chunk of input) {
    if (typeof chunk === "string") {
      chunks.push(Buffer.from(chunk, "utf8"));
    } else if (chunk instanceof Uint8Array) {
      chunks.push(Buffer.from(chunk));
    } else {
      throw invalidChunk(chunk);
    }
  }
  return Buffer.concat(chunks);
}

async function text(input) {
  return (await buffer(input)).toString("utf8");
}

async function json(input) {
  return JSON.parse(await text(input));
}

async function arrayBuffer(input) {
  const value = await buffer(input);
  return value.buffer.slice(value.byteOffset, value.byteOffset + value.byteLength);
}

function blob() {
  const error = new Error("stream/consumers.blob() is not supported on this runtime");
  error.code = "ERR_METHOD_NOT_IMPLEMENTED";
  return Promise.reject(error);
}

module.exports = {
  arrayBuffer: arrayBuffer,
  blob: blob,
  buffer: buffer,
  json: json,
  text: text,
};
