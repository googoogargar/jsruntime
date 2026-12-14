// node:zlib/iter — iterable compression helpers (runtime extension).
//
// Consumes an async iterable of chunks and yields a single Buffer with the
// requested compression/decompression applied (through node:zlib).
"use strict";

const zlib = require("node:zlib");
const { Buffer } = require("node:buffer");

async function collect(iterable) {
  const chunks = [];
  for await (const chunk of iterable) {
    chunks.push(Buffer.from(chunk));
  }
  return Buffer.concat(chunks);
}

function iterableOperation(operation, description) {
  return async function* iterate(source, options) {
    const input = await collect(source);
    const output = zlib[operation](input, options);
    if (output.length > 0) {
      yield output;
    }
  };
}

module.exports = {
  createGzip: iterableOperation("gzipSync", "gzip"),
  createGunzip: iterableOperation("gunzipSync", "gunzip"),
  createDeflate: iterableOperation("deflateSync", "deflate"),
  createInflate: iterableOperation("inflateSync", "inflate"),
  createBrotliCompress: iterableOperation("brotliCompressSync", "brotliCompress"),
  createBrotliDecompress: iterableOperation("brotliDecompressSync", "brotliDecompress"),
  createZstdCompress: iterableOperation("zstdCompressSync", "zstdCompress"),
  createZstdDecompress: iterableOperation("zstdDecompressSync", "zstdDecompress"),
  gzip: iterableOperation("gzipSync", "gzip"),
  gunzip: iterableOperation("gunzipSync", "gunzip"),
  deflate: iterableOperation("deflateSync", "deflate"),
  inflate: iterableOperation("inflateSync", "inflate"),
  brotliCompress: iterableOperation("brotliCompressSync", "brotliCompress"),
  brotliDecompress: iterableOperation("brotliDecompressSync", "brotliDecompress"),
  zstdCompress: iterableOperation("zstdCompressSync", "zstdCompress"),
  zstdDecompress: iterableOperation("zstdDecompressSync", "zstdDecompress"),
};
