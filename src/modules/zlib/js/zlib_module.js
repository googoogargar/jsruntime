// node:zlib — zlib/brotli/zstd compression.
//
// Synchronous and callback APIs are Node-compatible; `promises` is a runtime
// extension. Asynchronous operations (and their streams) go through the general
// 2-thread pool. Stream classes buffer their input and compress at flush.
"use strict";

const { Buffer } = require("node:buffer");
const { Transform } = require("node:stream");
const process = require("node:process");
const native = globalThis.__jsrt_zlib;

const constants = {
  Z_OK: 0,
  Z_STREAM_END: 1,
  Z_NEED_DICT: 2,
  Z_ERRNO: -1,
  Z_STREAM_ERROR: -2,
  Z_DATA_ERROR: -3,
  Z_MEM_ERROR: -4,
  Z_BUF_ERROR: -5,
  Z_VERSION_ERROR: -6,
  Z_NO_FLUSH: 0,
  Z_PARTIAL_FLUSH: 1,
  Z_SYNC_FLUSH: 2,
  Z_FULL_FLUSH: 3,
  Z_FINISH: 4,
  Z_BLOCK: 5,
  Z_TREES: 6,
  Z_NO_COMPRESSION: 0,
  Z_BEST_SPEED: 1,
  Z_BEST_COMPRESSION: 9,
  Z_DEFAULT_COMPRESSION: -1,
  Z_FILTERED: 1,
  Z_HUFFMAN_ONLY: 2,
  Z_RLE: 3,
  Z_FIXED: 4,
  Z_DEFAULT_STRATEGY: 0,
  BROTLI_OPERATION_PROCESS: 0,
  BROTLI_OPERATION_FLUSH: 1,
  BROTLI_OPERATION_FINISH: 2,
  BROTLI_OPERATION_EMIT_METADATA: 3,
  BROTLI_PARAM_MODE: 0,
  BROTLI_PARAM_QUALITY: 1,
  BROTLI_PARAM_LGWIN: 2,
  BROTLI_MODE_GENERIC: 0,
  BROTLI_MODE_TEXT: 1,
  BROTLI_MODE_FONT: 2,
};

function toBuffer(value) {
  if (typeof value === "string") {
    return Buffer.from(value);
  }
  if (Buffer.isBuffer(value)) {
    return value;
  }
  if (value instanceof Uint8Array) {
    return Buffer.from(value.buffer, value.byteOffset, value.byteLength);
  }
  if (value instanceof ArrayBuffer) {
    return Buffer.from(value);
  }
  const error = new TypeError(
    'The "buffer" argument must be a Buffer, TypedArray, DataView, ArrayBuffer or string'
  );
  error.code = "ERR_INVALID_ARG_TYPE";
  throw error;
}

function requireCallback(callback) {
  if (typeof callback !== "function") {
    const error = new TypeError('The "callback" argument must be of type function');
    error.code = "ERR_INVALID_ARG_TYPE";
    throw error;
  }
}

const operations = {
  deflate: { native: "deflate", sync: "deflateSync" },
  inflate: { native: "inflate", sync: "inflateSync" },
  gzip: { native: "gzip", sync: "gzipSync" },
  gunzip: { native: "gunzip", sync: "gunzipSync" },
  deflateRaw: { native: "deflateRaw", sync: "deflateRawSync" },
  inflateRaw: { native: "inflateRaw", sync: "inflateRawSync" },
  brotliCompress: { native: "brotliCompress", sync: "brotliCompressSync" },
  brotliDecompress: { native: "brotliDecompress", sync: "brotliDecompressSync" },
  zstdCompress: { native: "zstdCompress", sync: "zstdCompressSync" },
  zstdDecompress: { native: "zstdDecompress", sync: "zstdDecompressSync" },
};

function syncOperation(name, data, options) {
  const arrayBuffer = native[operations[name].sync](toBuffer(data), options || {});
  return Buffer.from(arrayBuffer);
}

function asyncOperation(name, data, options) {
  return native[operations[name].native](toBuffer(data), options || {});
}

function crc32(data, value) {
  const bytes = typeof data === "string" ? Buffer.from(data) : toBuffer(data);
  return native.crc32(bytes, value === undefined ? 0 : Number(value)) >>> 0;
}

const exported = { constants: constants, crc32: crc32 };

for (const name of Object.keys(operations)) {
  const syncName = operations[name].sync;
  exported[syncName] = function syncWrapper(data, options) {
    return syncOperation(name, data, options);
  };
  exported[name] = function asyncWrapper(data, options, callback) {
    if (typeof options === "function") {
      callback = options;
      options = {};
    }
    requireCallback(callback);
    asyncOperation(name, data, options).then(
      (arrayBuffer) => {
        try {
          callback(null, Buffer.from(arrayBuffer));
        } catch (callbackError) {
          callback(callbackError);
        }
      },
      (error) => callback(error)
    );
  };
}

const promises = {};
for (const name of Object.keys(operations)) {
  promises[name] = async function promiseWrapper(data, options) {
    const arrayBuffer = await asyncOperation(name, data, options);
    return Buffer.from(arrayBuffer);
  };
}
exported.promises = promises;

/* Streaming wrappers: buffered one-shot compression at flush time. */
class ZlibTransform extends Transform {
  constructor(operation, options) {
    const chunks = [];
    const settings = options || {};
    super(
      Object.assign({}, settings, {
        transform(chunk, encoding, callback) {
          chunks.push(Buffer.from(chunk));
          callback();
        },
        flush(callback) {
          try {
            const input = Buffer.concat(chunks);
            const output = syncOperation(operation, input, settings);
            if (output.length > 0) {
              this.push(output);
            }
            callback();
          } catch (error) {
            callback(error);
          }
        },
      })
    );
    this._settings = settings;
    this._chunks = chunks;
    this._operation = operation;
    this._flushed = false;
  }

  flush() {
    if (this._chunks.length === 0) {
      return this;
    }
    try {
      const input = Buffer.concat(this._chunks);
      this._chunks.length = 0;
      const output = syncOperation(this._operation, input, this._settings || {});
      if (output.length > 0) {
        this.push(output);
      }
      this._flushed = true;
    } catch (error) {
      this.emit("error", error);
    }
    return this;
  }
}

function defineStreamClass(name, operation) {
  const Ctor = class extends ZlibTransform {
    constructor(options) {
      super(operation, options);
    }
  };
  Object.defineProperty(Ctor, "name", { value: name, configurable: true });
  return Ctor;
}

const Deflate = defineStreamClass("Deflate", "deflate");
const Inflate = defineStreamClass("Inflate", "inflate");
const Gzip = defineStreamClass("Gzip", "gzip");
const Gunzip = defineStreamClass("Gunzip", "gunzip");
const DeflateRaw = defineStreamClass("DeflateRaw", "deflateRaw");
const InflateRaw = defineStreamClass("InflateRaw", "inflateRaw");
const BrotliCompress = defineStreamClass("BrotliCompress", "brotliCompress");
const BrotliDecompress = defineStreamClass("BrotliDecompress", "brotliDecompress");
const ZstdCompress = defineStreamClass("ZstdCompress", "zstdCompress");
const ZstdDecompress = defineStreamClass("ZstdDecompress", "zstdDecompress");

function createStream(Ctor) {
  return function factory(options) {
    return new Ctor(options);
  };
}

exported.Unzip = Inflate;
exported.Deflate = Deflate;
exported.Inflate = Inflate;
exported.Gzip = Gzip;
exported.Gunzip = Gunzip;
exported.DeflateRaw = DeflateRaw;
exported.InflateRaw = InflateRaw;
exported.BrotliCompress = BrotliCompress;
exported.BrotliDecompress = BrotliDecompress;
exported.ZstdCompress = ZstdCompress;
exported.ZstdDecompress = ZstdDecompress;
exported.createDeflate = createStream(Deflate);
exported.createInflate = createStream(Inflate);
exported.createGzip = createStream(Gzip);
exported.createGunzip = createStream(Gunzip);
exported.createDeflateRaw = createStream(DeflateRaw);
exported.createInflateRaw = createStream(InflateRaw);
exported.createBrotliCompress = createStream(BrotliCompress);
exported.createBrotliDecompress = createStream(BrotliDecompress);
exported.createZstdCompress = createStream(ZstdCompress);
exported.createZstdDecompress = createStream(ZstdDecompress);

module.exports = exported;
