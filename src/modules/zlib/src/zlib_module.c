/*
 * node:zlib C side.
 *
 * One-shot compression/decompression with zlib (system libz), brotli and zstd
 * (vendored libraries). Asynchronous operations run on the general 2-thread
 * pool; asynchronous file operations are left to the JS layer (fs streams).
 */
#define _GNU_SOURCE
#include "zlib/module.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include <brotli/decode.h>
#include <brotli/encode.h>
#include <zstd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_zlib_qbc[];
extern const uint32_t jsrt_zlib_qbc_size;

typedef enum {
  kDeflate,
  kInflate,
  kGzip,
  kGunzip,
  kDeflateRaw,
  kInflateRaw,
  kBrotliCompress,
  kBrotliDecompress,
  kZstdCompress,
  kZstdDecompress,
} zlib_op_t;

typedef struct {
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
  zlib_op_t op;
  unsigned char *input;
  size_t input_len;
  unsigned char *output;
  size_t output_len;
  int level;
  int window_bits;
  int mem_level;
  int strategy;
  int quality;
  int lgwin;
  int mode;
  int zstd_level;
  int error;
  char error_message[256];
} zlib_task_t;

static int deflate_window_bits(zlib_op_t op, int configured) {
  if (op == kGzip) {
    return 15 + 16;
  }
  if (op == kDeflateRaw) {
    return -15;
  }
  if (configured != 0) {
    return configured;
  }
  return 15;
}

static void set_error(zlib_task_t *task, const char *message) {
  snprintf(task->error_message, sizeof(task->error_message), "%s",
           message != NULL ? message : "compression failed");
  task->error = 1;
}

static int deflate_run(zlib_task_t *task) {
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  int window_bits = deflate_window_bits(task->op, task->window_bits);
  int level = task->level;
  int mem_level = task->mem_level != 0 ? task->mem_level : 8;
  int strategy = task->strategy;
  int rc = deflateInit2(&stream, level, Z_DEFLATED, window_bits, mem_level, strategy);
  if (rc != Z_OK) {
    set_error(task, zError(rc));
    return -1;
  }
  uLong bound = deflateBound(&stream, (uLong)task->input_len);
  unsigned char *output = malloc(bound > 0 ? bound : 64);
  if (output == NULL) {
    deflateEnd(&stream);
    set_error(task, "out of memory");
    return -1;
  }
  stream.next_in = task->input;
  stream.avail_in = (uInt)task->input_len;
  stream.next_out = output;
  stream.avail_out = (uInt)bound;
  for (;;) {
    rc = deflate(&stream, Z_FINISH);
    if (rc == Z_STREAM_END) {
      break;
    }
    if (rc != Z_OK && rc != Z_BUF_ERROR) {
      free(output);
      deflateEnd(&stream);
      set_error(task, zError(rc));
      return -1;
    }
    if (stream.avail_out == 0) {
      size_t used = bound;
      bound *= 2;
      unsigned char *grown = realloc(output, bound);
      if (grown == NULL) {
        free(output);
        deflateEnd(&stream);
        set_error(task, "out of memory");
        return -1;
      }
      output = grown;
      stream.next_out = output + used;
      stream.avail_out = (uInt)(bound - used);
    }
  }
  task->output = output;
  task->output_len = stream.total_out;
  deflateEnd(&stream);
  return 0;
}

static int inflate_run(zlib_task_t *task) {
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  int window_bits = task->op == kGunzip ? 15 + 16 : task->op == kInflateRaw ? -15 : 15;
  int rc = inflateInit2(&stream, window_bits);
  if (rc != Z_OK) {
    set_error(task, zError(rc));
    return -1;
  }
  size_t capacity = task->input_len > 0 ? task->input_len * 3 + 1024 : 1024;
  unsigned char *output = malloc(capacity);
  if (output == NULL) {
    inflateEnd(&stream);
    set_error(task, "out of memory");
    return -1;
  }
  stream.next_in = task->input;
  stream.avail_in = (uInt)task->input_len;
  stream.next_out = output;
  stream.avail_out = (uInt)capacity;
  for (;;) {
    rc = inflate(&stream, Z_NO_FLUSH);
    if (rc == Z_STREAM_END) {
      break;
    }
    if (rc != Z_OK && rc != Z_BUF_ERROR) {
      free(output);
      inflateEnd(&stream);
      set_error(task, stream.msg != NULL ? stream.msg : zError(rc));
      return -1;
    }
    if (stream.avail_out == 0) {
      size_t used = capacity;
      capacity *= 2;
      unsigned char *grown = realloc(output, capacity);
      if (grown == NULL) {
        free(output);
        inflateEnd(&stream);
        set_error(task, "out of memory");
        return -1;
      }
      output = grown;
      stream.next_out = output + used;
      stream.avail_out = (uInt)(capacity - used);
    }
    if (stream.avail_in == 0 && stream.avail_out > 0) {
      /* Truncated stream. */
      free(output);
      inflateEnd(&stream);
      set_error(task, "unexpected end of file");
      return -1;
    }
  }
  task->output = output;
  task->output_len = stream.total_out;
  inflateEnd(&stream);
  return 0;
}

static int brotli_compress_run(zlib_task_t *task) {
  size_t bound = BrotliEncoderMaxCompressedSize(task->input_len);
  if (bound == 0) {
    bound = task->input_len + 1024;
  }
  unsigned char *output = malloc(bound);
  if (output == NULL) {
    set_error(task, "out of memory");
    return -1;
  }
  size_t encoded = bound;
  BROTLI_BOOL ok = BrotliEncoderCompress(
      task->quality, task->lgwin, (BrotliEncoderMode)task->mode, task->input_len,
      task->input, &encoded, output);
  if (!ok) {
    free(output);
    set_error(task, "brotli compression failed");
    return -1;
  }
  task->output = output;
  task->output_len = encoded;
  return 0;
}

static int brotli_decompress_run(zlib_task_t *task) {
  BrotliDecoderState *state = BrotliDecoderCreateInstance(NULL, NULL, NULL);
  if (state == NULL) {
    set_error(task, "out of memory");
    return -1;
  }
  size_t capacity = task->input_len > 0 ? task->input_len * 4 + 1024 : 1024;
  unsigned char *output = malloc(capacity);
  if (output == NULL) {
    BrotliDecoderDestroyInstance(state);
    set_error(task, "out of memory");
    return -1;
  }
  size_t available_in = task->input_len;
  const uint8_t *next_in = task->input;
  size_t used = 0;
  for (;;) {
    size_t available_out = capacity - used;
    uint8_t *next_out = output + used;
    BrotliDecoderResult result = BrotliDecoderDecompressStream(
        state, &available_in, &next_in, &available_out, &next_out, NULL);
    used = capacity - available_out;
    if (result == BROTLI_DECODER_RESULT_SUCCESS) {
      task->output = output;
      task->output_len = used;
      BrotliDecoderDestroyInstance(state);
      return 0;
    }
    if (result == BROTLI_DECODER_RESULT_ERROR || result == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT) {
      free(output);
      BrotliDecoderDestroyInstance(state);
      set_error(task, "brotli decompression failed");
      return -1;
    }
    if (used == capacity) {
      capacity *= 2;
      unsigned char *grown = realloc(output, capacity);
      if (grown == NULL) {
        free(output);
        BrotliDecoderDestroyInstance(state);
        set_error(task, "out of memory");
        return -1;
      }
      output = grown;
    }
  }
}

static int zstd_compress_run(zlib_task_t *task) {
  size_t bound = ZSTD_compressBound(task->input_len);
  unsigned char *output = malloc(bound);
  if (output == NULL) {
    set_error(task, "out of memory");
    return -1;
  }
  size_t encoded = ZSTD_compress(output, bound, task->input, task->input_len,
                                 task->zstd_level);
  if (ZSTD_isError(encoded)) {
    free(output);
    set_error(task, ZSTD_getErrorName(encoded));
    return -1;
  }
  task->output = output;
  task->output_len = encoded;
  return 0;
}

static int zstd_decompress_run(zlib_task_t *task) {
  unsigned long long content_size = ZSTD_getFrameContentSize(task->input, task->input_len);
  size_t capacity;
  if (content_size == ZSTD_CONTENTSIZE_UNKNOWN || content_size == ZSTD_CONTENTSIZE_ERROR) {
    capacity = task->input_len * 4 + 1024;
  } else {
    capacity = (size_t)content_size;
  }
  unsigned char *output = malloc(capacity > 0 ? capacity : 1);
  if (output == NULL) {
    set_error(task, "out of memory");
    return -1;
  }
  size_t decoded = ZSTD_decompress(output, capacity, task->input, task->input_len);
  if (ZSTD_isError(decoded)) {
    if (content_size == ZSTD_CONTENTSIZE_UNKNOWN || content_size == ZSTD_CONTENTSIZE_ERROR) {
      free(output);
      set_error(task, ZSTD_getErrorName(decoded));
      return -1;
    }
    free(output);
    set_error(task, ZSTD_getErrorName(decoded));
    return -1;
  }
  task->output = output;
  task->output_len = decoded;
  return 0;
}

static void run_task(void *arg) {
  zlib_task_t *task = arg;
  switch (task->op) {
    case kDeflate:
    case kGzip:
    case kDeflateRaw:
      deflate_run(task);
      break;
    case kInflate:
    case kGunzip:
    case kInflateRaw:
      inflate_run(task);
      break;
    case kBrotliCompress:
      brotli_compress_run(task);
      break;
    case kBrotliDecompress:
      brotli_decompress_run(task);
      break;
    case kZstdCompress:
      zstd_compress_run(task);
      break;
    case kZstdDecompress:
      zstd_decompress_run(task);
      break;
  }
}

static void free_task(JSContext *ctx, zlib_task_t *task) {
  free(task->input);
  free(task->output);
  if (!JS_IsUndefined(task->resolve)) {
    JS_FreeValue(ctx, task->resolve);
  }
  if (!JS_IsUndefined(task->reject)) {
    JS_FreeValue(ctx, task->reject);
  }
  free(task);
}

static JSValue zlib_error_value(JSContext *ctx, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "compression failed"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code",
                            JS_NewString(ctx, "ERR_ZLIB_ERROR"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return error;
}

static void task_after(void *arg, int status) {
  zlib_task_t *task = arg;
  JSContext *ctx = jsrt_context_js(task->context);
  if (status != JSRT_THREADPOOL_OK && task->error == 0) {
    set_error(task, "compression task cancelled");
  }
  if (task->error != 0) {
    JSValue error = zlib_error_value(ctx, task->error_message);
    JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else {
    JSValue result = JS_NewArrayBufferCopy(ctx, task->output, task->output_len);
    JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, resolved);
    JS_FreeValue(ctx, result);
  }
  free_task(ctx, task);
}

static int32_t option_int(JSContext *ctx, JSValueConst options, const char *name,
                          int32_t fallback) {
  if (JS_IsObject(options)) {
    JSValue value = JS_GetPropertyStr(ctx, options, name);
    if (JS_IsNumber(value)) {
      int32_t result = fallback;
      JS_ToInt32(ctx, &result, value);
      JS_FreeValue(ctx, value);
      return result;
    }
    JS_FreeValue(ctx, value);
  }
  return fallback;
}

static JSValue build_task(JSContext *ctx, zlib_op_t op, JSValueConst input,
                          JSValueConst options, bool async_mode) {
  size_t byte_offset = 0;
  size_t byte_length = 0;
  size_t bytes_per_element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, input, &byte_offset, &byte_length,
                                        &bytes_per_element);
  if (JS_IsException(view)) {
    JS_FreeValue(ctx, view);
    return JS_ThrowTypeError(ctx, "input must be a Buffer, typed array or ArrayBuffer");
  }
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
  JS_FreeValue(ctx, view);
  if (base == NULL) {
    return JS_ThrowTypeError(ctx, "input must be a Buffer, typed array or ArrayBuffer");
  }
  zlib_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = op;
  task->resolve = JS_UNDEFINED;
  task->reject = JS_UNDEFINED;
  task->input = malloc(byte_length != 0 ? byte_length : 1);
  if (task->input == NULL) {
    free(task);
    return JS_ThrowOutOfMemory(ctx);
  }
  memcpy(task->input, base + byte_offset, byte_length);
  task->input_len = byte_length;
  task->level = option_int(ctx, options, "level", Z_DEFAULT_COMPRESSION);
  task->window_bits = option_int(ctx, options, "windowBits", 0);
  task->mem_level = option_int(ctx, options, "memLevel", 8);
  task->strategy = option_int(ctx, options, "strategy", Z_DEFAULT_STRATEGY);
  task->quality = option_int(ctx, options, "quality", 11);
  task->lgwin = option_int(ctx, options, "lgwin", 22);
  task->mode = option_int(ctx, options, "mode", BROTLI_MODE_GENERIC);
  task->zstd_level = option_int(ctx, options, "zstdLevel", 3);

  if (!async_mode) {
    run_task(task);
    if (task->error != 0) {
      JSValue error = zlib_error_value(ctx, task->error_message);
      int error_code = task->error;
      (void)error_code;
      free_task(ctx, (zlib_task_t *)task);
      return JS_Throw(ctx, error);
    }
    JSValue result = JS_NewArrayBufferCopy(ctx, task->output, task->output_len);
    free_task(ctx, task);
    return result;
  }
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free_task(ctx, task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  jsrt_threadpool_t *pool = jsrt_context_threadpool(task->context);
  if (pool == NULL || jsrt_threadpool_submit(pool, run_task, task_after, task) != JSRT_OK) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    task->resolve = JS_UNDEFINED;
    task->reject = JS_UNDEFINED;
    free_task(ctx, task);
    return JS_ThrowInternalError(ctx, "zlib thread pool is not available");
  }
  return promise;
}

#define DEFINE_OP(name, op)                                                        \
  static JSValue native_##name##_sync(JSContext *ctx, JSValueConst this_val,       \
                                      int argc, JSValueConst *argv) {              \
    (void)this_val;                                                                \
    return build_task(ctx, op, argv[0], argc >= 2 ? argv[1] : JS_UNDEFINED, false); \
  }                                                                                \
  static JSValue native_##name(JSContext *ctx, JSValueConst this_val, int argc,    \
                               JSValueConst *argv) {                               \
    (void)this_val;                                                                \
    return build_task(ctx, op, argv[0], argc >= 2 ? argv[1] : JS_UNDEFINED, true);  \
  }

DEFINE_OP(deflate, kDeflate)
DEFINE_OP(inflate, kInflate)
DEFINE_OP(gzip, kGzip)
DEFINE_OP(gunzip, kGunzip)
DEFINE_OP(deflate_raw, kDeflateRaw)
DEFINE_OP(inflate_raw, kInflateRaw)
DEFINE_OP(brotli_compress, kBrotliCompress)
static JSValue native_crc32(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "crc32 requires data");
  }
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, argv[0]);
  uLong crc = crc32(0L, Z_NULL, 0);
  if (argc >= 2) {
    int64_t previous = 0;
    JS_ToInt64(ctx, &previous, argv[1]);
    crc = (uLong)previous;
  }
  if (base != NULL) {
    crc = crc32(crc, base, (uInt)total);
  } else {
    JS_FreeValue(ctx, JS_GetException(ctx));
    size_t length = 0;
    const char *text = JS_ToCStringLen(ctx, &length, argv[0]);
    if (text == NULL) {
      return JS_EXCEPTION;
    }
    crc = crc32(crc, (const Bytef *)text, (uInt)length);
    JS_FreeCString(ctx, text);
  }
  return JS_NewInt64(ctx, (int64_t)(uint32_t)crc);
}

DEFINE_OP(brotli_decompress, kBrotliDecompress)
DEFINE_OP(zstd_compress, kZstdCompress)
DEFINE_OP(zstd_decompress, kZstdDecompress)

int jsrt_zlib_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
#define REGISTER(name, fn, length)                                           \
  JS_DefinePropertyValueStr(ctx, native, name,                               \
                            JS_NewCFunction(ctx, fn, name, length),          \
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE)
  REGISTER("deflateSync", native_deflate_sync, 2);
  REGISTER("deflate", native_deflate, 2);
  REGISTER("inflateSync", native_inflate_sync, 2);
  REGISTER("inflate", native_inflate, 2);
  REGISTER("gzipSync", native_gzip_sync, 2);
  REGISTER("gzip", native_gzip, 2);
  REGISTER("gunzipSync", native_gunzip_sync, 2);
  REGISTER("gunzip", native_gunzip, 2);
  REGISTER("deflateRawSync", native_deflate_raw_sync, 2);
  REGISTER("deflateRaw", native_deflate_raw, 2);
  REGISTER("inflateRawSync", native_inflate_raw_sync, 2);
  REGISTER("inflateRaw", native_inflate_raw, 2);
  REGISTER("brotliCompressSync", native_brotli_compress_sync, 2);
  REGISTER("brotliCompress", native_brotli_compress, 2);
  REGISTER("brotliDecompressSync", native_brotli_decompress_sync, 2);
  REGISTER("brotliDecompress", native_brotli_decompress, 2);
  REGISTER("zstdCompressSync", native_zstd_compress_sync, 2);
  REGISTER("zstdCompress", native_zstd_compress, 2);
  REGISTER("zstdDecompressSync", native_zstd_decompress_sync, 2);
  REGISTER("zstdDecompress", native_zstd_decompress, 2);
  REGISTER("crc32", native_crc32, 2);
#undef REGISTER
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_zlib", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:zlib", jsrt_zlib_qbc,
                                      jsrt_zlib_qbc_size);
}
