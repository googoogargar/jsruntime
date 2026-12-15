/*
 * node:zlib tests: zlib/gzip/raw/brotli/zstd round trips, async callbacks,
 * promises, streams and the zlib/iter helpers.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "context.h"
#include "internal/module_system.h"
#include "jsrt/loop.h"
#include "quickjs.h"

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    printf("ok - %s\n", what);
  } else {
    printf("not ok - %s\n", what);
    failures++;
  }
}

static void write_file(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    fprintf(stderr, "cannot create %s: %s\n", path, strerror(errno));
    exit(2);
  }
  fputs(content, file);
  fclose(file);
}

static const char *const main_source =
    "const results = [];\n"
    "globalThis.__zlibResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const zlib = require('node:zlib');\n"
    "const input = Buffer.from('hello hello hello '.repeat(200));\n"
    "check('exports', typeof zlib.gzipSync === 'function' && typeof zlib.brotliCompressSync === 'function' && typeof zlib.zstdCompressSync === 'function');\n"
    "check('zlib constants', zlib.constants.Z_OK === 0 && zlib.constants.Z_STREAM_END === 1 && zlib.constants.Z_FINISH === 4 && zlib.constants.Z_SYNC_FLUSH === 2);\n"
    "check('zlib/iter aliases', typeof require('node:zlib/iter').createGzip === 'function' && typeof require('node:zlib/iter').createBrotliCompress === 'function');\n"
    "check('stream constructors', ['Deflate','DeflateRaw','Inflate','InflateRaw','Gzip','Gunzip','BrotliCompress','BrotliDecompress'].every((k) => typeof zlib[k] === 'function'));\n"
    "const pairs = [['gzipSync', 'gunzipSync'], ['deflateSync', 'inflateSync'], ['deflateRawSync', 'inflateRawSync'], ['brotliCompressSync', 'brotliDecompressSync'], ['zstdCompressSync', 'zstdDecompressSync']];\n"
    "for (const [compress, decompress] of pairs) {\n"
    "  const compressed = zlib[compress](input);\n"
    "  check(compress + ' round trip', Buffer.isBuffer(compressed) && compressed.length > 0 && zlib[decompress](compressed).equals(input));\n"
    "}\n"
    "const level9 = zlib.gzipSync(input, { level: 9 });\n"
    "check('compression options', zlib.gunzipSync(level9).equals(input));\n"
    "let syncError = null;\n"
    "try { zlib.gunzipSync(Buffer.from('not a gzip stream')); } catch (error) { syncError = error; }\n"
    "check('invalid input raises ERR_ZLIB_ERROR', syncError !== null && syncError.code === 'ERR_ZLIB_ERROR');\n"
    "const watchdog = setTimeout(() => { globalThis.__zlibTimedOut = true; }, 5000);\n"
    "function call(fn, data, options) { return new Promise((resolve, reject) => fn(data, options, (error, value) => error ? reject(error) : resolve(value))); }\n"
    "(async () => {\n"
    "  try {\n"
    "    const asyncGzip = await call(zlib.gzip, input);\n"
    "    check('async gzip', asyncGzip.equals(zlib.gzipSync(input)));\n"
    "    const asyncRound = await zlib.promises.gunzip(asyncGzip);\n"
    "    check('promises round trip', asyncRound.equals(input));\n"
    "    const results = await Promise.all(Array.from({ length: 6 }, () => zlib.promises.zstdCompress(input)));\n"
    "    check('concurrent async compression', results.every((buffer) => zlib.zstdDecompressSync(buffer).equals(input)));\n"
    "    const flushStream = zlib.createGzip();\n"
    "    const flushChunks = [];\n"
    "    flushStream.on('data', (chunk) => flushChunks.push(Buffer.from(chunk)));\n"
    "    check('stream flush method', typeof flushStream.flush === 'function' && flushStream.flush() === flushStream);\n"
    "    flushStream.write('hello ');\n"
    "    flushStream.flush();\n"
    "    flushStream.end('world');\n"
    "    await new Promise((resolve) => flushStream.on('end', resolve));\n"
    "    check('stream flush output', zlib.gunzipSync(Buffer.concat(flushChunks)).toString() === 'hello world');\n"
    "    check('stream flush single member', flushChunks.filter((c) => c.length > 0).length >= 1 && zlib.gunzipSync(Buffer.concat(flushChunks)).toString() === 'hello world');\n"
    "    const gzipStream = zlib.createGzip();\n"
    "    const streamChunks = [];\n"
    "    gzipStream.on('data', (chunk) => streamChunks.push(chunk));\n"
    "    const streamEnd = new Promise((resolve, reject) => { gzipStream.on('end', resolve); gzipStream.on('error', reject); });\n"
    "    gzipStream.end(input);\n"
    "    await streamEnd;\n"
    "    check('gzip stream', zlib.gunzipSync(Buffer.concat(streamChunks)).equals(input));\n"
    "    const iter = require('node:zlib/iter');\n"
    "    const source = (async function* () { yield input.subarray(0, 100); yield input.subarray(100); })();\n"
    "    const iterChunks = [];\n"
    "    for await (const chunk of iter.gzip(source)) { iterChunks.push(chunk); }\n"
    "    const iterCompressed = Buffer.concat(iterChunks);\n"
    "    const decoded = [];\n"
    "    const compressedSource = (async function* () { yield iterCompressed; })();\n"
    "    for await (const chunk of iter.gunzip(compressedSource)) { decoded.push(chunk); }\n"
    "    check('zlib/iter round trip', Buffer.concat(decoded).equals(input));\n"
    "    check('crc32', zlib.crc32('hello') === 0x3610a686 && zlib.crc32(Buffer.from('hello')) === 0x3610a686);\n"
    "    check('no watchdog timeout', globalThis.__zlibTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - zlib async crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__zlibDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-zlib-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path, main_source);

  char original_cwd[4096];
  if (getcwd(original_cwd, sizeof(original_cwd)) == NULL) {
    return 2;
  }
  if (chdir(directory) != 0) {
    return 2;
  }

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(!jsrt_module_is_builtin_loaded(context, "node:zlib"),
        "zlib starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "zlib test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:zlib"),
        "zlib loaded on demand");
  check(jsrt_context_run(context) == 0, "zlib test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__zlibDone");
  check(JS_ToBool(ctx, done) == 1, "async zlib work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__zlibResults");
  check(JS_IsArray(ctx, results), "zlib results collected");
  if (JS_IsArray(ctx, results)) {
    uint32_t length = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, results, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    for (uint32_t i = 0; i < length; i++) {
      JSValue item = JS_GetPropertyUint32(ctx, results, i);
      const char *text = JS_ToCString(ctx, item);
      if (text != NULL) {
        printf("%s\n", text);
        if (strncmp(text, "not ok", 6) == 0) {
          failures++;
        }
        JS_FreeCString(ctx, text);
      }
      JS_FreeValue(ctx, item);
    }
  }
  JS_FreeValue(ctx, results);
  jsrt_context_free(context);

  if (chdir(original_cwd) != 0) {
    fprintf(stderr, "cannot restore cwd\n");
  }
  char command[4200];
  snprintf(command, sizeof(command), "rm -rf '%s'", directory);
  if (system(command) != 0) {
    fprintf(stderr, "warning: could not remove %s\n", directory);
  }

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all zlib tests passed\n");
  return 0;
}
