/*
 * node:stream/web tests: WHATWG ReadableStream/WritableStream/TransformStream,
 * text streams, queuing strategies and lazy globals.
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
    "globalThis.__webStreamResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "check('globals exist before require', typeof ReadableStream === 'function' && typeof WritableStream === 'function' && typeof TransformStream === 'function');\n"
    "const web = require('node:stream/web');\n"
    "check('globals are the module classes', ReadableStream === web.ReadableStream && WritableStream === web.WritableStream && TextEncoderStream === web.TextEncoderStream);\n"
    "const watchdog = setTimeout(() => { globalThis.__webStreamTimedOut = true; }, 5000);\n"
    "async function readAll(reader) {\n"
    "  const values = [];\n"
    "  for (;;) { const result = await reader.read(); if (result.done) { break; } values.push(result.value); }\n"
    "  return values;\n"
    "}\n"
    "(async () => {\n"
    "  try {\n"
    "    const stream = new ReadableStream({ start(controller) { controller.enqueue('a'); controller.enqueue('b'); controller.close(); } });\n"
    "    check('readable locked=false', stream.locked === false);\n"
    "    const reader = stream.getReader();\n"
    "    check('readable locks on getReader', stream.locked === true);\n"
    "    let doubleLock = null;\n"
    "    try { stream.getReader(); } catch (error) { doubleLock = error; }\n"
    "    check('second getReader throws', doubleLock instanceof TypeError);\n"
    "    check('reader reads queued chunks', (await readAll(reader)).join(',') === 'a,b');\n"
    "    check('reader done after close', (await reader.read()).done === true);\n"
    "\n"
    "    const iterable = new ReadableStream({ start(controller) { controller.enqueue(1); controller.enqueue(2); controller.close(); } });\n"
    "    const seen = [];\n"
    "    for await (const value of iterable) { seen.push(value); }\n"
    "    check('async iteration', seen.join(',') === '1,2');\n"
    "    const teeSource = new ReadableStream({ start(controller) { controller.enqueue('a'); controller.enqueue('b'); controller.close(); } });\n"
    "    const [teeBranch1, teeBranch2] = teeSource.tee();\n"
    "    const teeValues1 = [];\n"
    "    for await (const value of teeBranch1) { teeValues1.push(value); }\n"
    "    const teeValues2 = [];\n"
    "    for await (const value of teeBranch2) { teeValues2.push(value); }\n"
    "    check('ReadableStream.tee', teeValues1.join('') === 'ab' && teeValues2.join('') === 'ab');\n"
    "    const fromValues = [];\n"
    "    for await (const value of ReadableStream.from(['x', 'y'])) { fromValues.push(value); }\n"
    "    check('ReadableStream.from', fromValues.join('') === 'xy');\n"
    "    const byobSource = new ReadableStream({ start(controller) { controller.enqueue(new Uint8Array([1, 2, 3, 4])); controller.close(); } });\n"
    "    const byobReader = byobSource.getReader({ mode: 'byob' });\n"
    "    const byobFirst = await byobReader.read(new Uint8Array(2));\n"
    "    const byobSecond = await byobReader.read(new Uint8Array(2));\n"
    "    const byobThird = await byobReader.read(new Uint8Array(1));\n"
    "    check('BYOB reader', byobFirst.value.join(',') === '1,2' && byobSecond.value.join(',') === '3,4' && byobThird.done === true);\n"
    "    byobReader.releaseLock();\n"
    "    let bytePulls = 0;\n"
    "    const byteStream = new ReadableStream({\n"
    "      type: 'bytes',\n"
    "      pull(controller) {\n"
    "        bytePulls++;\n"
    "        const request = controller.byobRequest;\n"
    "        if (request !== null) {\n"
    "          request.view[0] = 1;\n"
    "          request.view[1] = 2;\n"
    "          request.respond(2);\n"
    "          controller.close();\n"
    "        }\n"
    "      },\n"
    "    });\n"
    "    const byteReader = byteStream.getReader({ mode: 'byob' });\n"
    "    const byteFirst = await byteReader.read(new Uint8Array(4));\n"
    "    const byteSecond = await byteReader.read(new Uint8Array(4));\n"
    "    check('byte stream BYOBRequest', byteFirst.value.length === 2 && byteFirst.value[0] === 1 && byteFirst.value[1] === 2 && byteSecond.done === true);\n"
    "    const nodeStreams = require('node:stream');\n"
    "    const nodeSource = nodeStreams.Readable.from(['a', 'b']);\n"
    "    const webFromNode = nodeStreams.Readable.toWeb(nodeSource);\n"
    "    const convertedChunks = [];\n"
    "    for await (const chunk of webFromNode) { convertedChunks.push(chunk); }\n"
    "    check('Readable.toWeb', convertedChunks.join('') === 'ab');\n"
    "    const webInput = new ReadableStream({ start(controller) { controller.enqueue('x'); controller.enqueue('y'); controller.close(); } });\n"
    "    const nodeFromWeb = nodeStreams.Readable.fromWeb(webInput);\n"
    "    const nodeBack = [];\n"
    "    for await (const chunk of nodeFromWeb) { nodeBack.push(chunk); }\n"
    "    check('Readable.fromWeb', nodeBack.join('') === 'xy');\n"
    "    const writableCollected = [];\n"
    "    const nodeWritable = new nodeStreams.Writable({ write(chunk, encoding, callback) { writableCollected.push(String(chunk)); callback(); } });\n"
    "    const webWritable = nodeStreams.Writable.toWeb(nodeWritable);\n"
    "    const webWriter = webWritable.getWriter();\n"
    "    await webWriter.write('m');\n"
    "    await webWriter.close();\n"
    "    check('Writable.toWeb', writableCollected.join('') === 'm');\n"
    "    const webSink = new WritableStream({ write(chunk) { writableCollected.push(String(chunk)); } });\n"
    "    const nodeSink = nodeStreams.Writable.fromWeb(webSink);\n"
    "    nodeSink.write('n');\n"
    "    await new Promise((resolve, reject) => nodeSink.end((error) => error ? reject(error) : resolve()));\n"
    "    check('Writable.fromWeb', writableCollected.join('') === 'mn');\n"
    "    check('WritableStream close/locked', typeof webSink.close === 'function' && typeof webSink.locked === 'boolean');\n"
    "\n"
    "    let pulls = 0;\n"
    "    const pulled = new ReadableStream({ pull(controller) { pulls++; if (pulls <= 2) { controller.enqueue(pulls); } else { controller.close(); } } });\n"
    "    const pulledValues = await readAll(pulled.getReader());\n"
    "    check('pull source', pulledValues.join(',') === '1,2');\n"
    "\n"
    "    let cancelled = null;\n"
    "    const cancellable = new ReadableStream({ pull() {}, cancel(reason) { cancelled = reason; } });\n"
    "    await cancellable.cancel('stop');\n"
    "    check('cancel invokes the source', cancelled === 'stop' && cancellable.locked === false);\n"
    "\n"
    "    const collected = [];\n"
    "    const sink = new WritableStream({ write(chunk) { collected.push(chunk); }, close() { collected.push('closed'); } });\n"
    "    const source = new ReadableStream({ start(controller) { controller.enqueue('x'); controller.enqueue('y'); controller.close(); } });\n"
    "    await source.pipeTo(sink);\n"
    "    check('pipeTo transfers data', collected.join(',') === 'x,y,closed');\n"
    "\n"
    "    const transform = new TransformStream({\n"
    "      transform(chunk, controller) { controller.enqueue(String(chunk).toUpperCase()); },\n"
    "      flush(controller) { controller.enqueue('!'); },\n"
    "    });\n"
    "    const output = readAll(transform.readable.getReader());\n"
    "    const writer = transform.writable.getWriter();\n"
    "    await writer.write('ab');\n"
    "    await writer.close();\n"
    "    check('transform stream', (await output).join('') === 'AB!');\n"
    "\n"
    "    const encoder = new TextEncoderStream();\n"
    "    const encoderWriter = encoder.writable.getWriter();\n"
    "    const encoderRead = readAll(encoder.readable.getReader());\n"
    "    await encoderWriter.write('hé😀');\n"
    "    await encoderWriter.close();\n"
    "    const encoded = await encoderRead;\n"
    "    check('TextEncoderStream', encoded.length === 1 && Buffer.isBuffer(encoded[0]) && encoded[0].length === 7 && encoder.encoding === 'utf-8');\n"
    "\n"
    "    const decoder = new TextDecoderStream();\n"
    "    const decoderWriter = decoder.writable.getWriter();\n"
    "    const decoderRead = readAll(decoder.readable.getReader());\n"
    "    for (const chunk of encoded) { await decoderWriter.write(chunk); }\n"
    "    await decoderWriter.close();\n"
    "    check('TextDecoderStream roundtrip', (await decoderRead).join('') === 'hé😀');\n"
    "    const latinDecoder = new TextDecoderStream('latin1');\n"
    "    check('TextDecoderStream encoding', latinDecoder.encoding === 'latin1' && typeof latinDecoder.fatal === 'boolean');\n"
    "\n"
    "    const count = new CountQueuingStrategy({ highWaterMark: 3 });\n"
    "    const bytes = new ByteLengthQueuingStrategy({ highWaterMark: 64 });\n"
    "    check('queuing strategies', count.highWaterMark === 3 && count.size() === 1 && bytes.highWaterMark === 64 && bytes.size(Buffer.alloc(5)) === 5);\n"
    "\n"
    "    const slow = new WritableStream({ write(chunk) { return new Promise((resolve) => setTimeout(resolve, 5)); } }, { highWaterMark: 1 });\n"
    "    const slowWriter = slow.getWriter();\n"
    "    const pendingWrite = slowWriter.write('p');\n"
    "    check('writer desiredSize under backpressure', slowWriter.desiredSize === 0);\n"
    "    await slowWriter.ready;\n"
    "    await pendingWrite;\n"
    "    check('writer ready after drain', slowWriter.desiredSize === 1);\n"
    "    await slowWriter.close();\n"
    "    check('writable closed', slowWriter.closed instanceof Promise);\n"
    "\n"
    "    let aborted = null;\n"
    "    const abortable = new WritableStream({ write() {}, abort(reason) { aborted = reason; } });\n"
    "    await abortable.abort('nope');\n"
    "    check('abort invokes the sink', aborted === 'nope');\n"
    "\n"
    "    const compression = new CompressionStream('gzip');\n"
    "    const compressionWriter = compression.writable.getWriter();\n"
    "    compressionWriter.write(Buffer.from('compress me'));\n"
    "    compressionWriter.close();\n"
    "    const compressedChunks = [];\n"
    "    const compressionReader = compression.readable.getReader();\n"
    "    for (;;) {\n"
    "      const chunk = await compressionReader.read();\n"
    "      if (chunk.done) break;\n"
    "      compressedChunks.push(Buffer.from(chunk.value));\n"
    "    }\n"
    "    const compressed = Buffer.concat(compressedChunks);\n"
    "    check('CompressionStream', compressed.length > 0 && compressed[0] === 0x1f);\n"
    "    const decompression = new DecompressionStream('gzip');\n"
    "    const decompressionWriter = decompression.writable.getWriter();\n"
    "    decompressionWriter.write(compressed);\n"
    "    decompressionWriter.close();\n"
    "    const decompressedChunks = [];\n"
    "    const decompressionReader = decompression.readable.getReader();\n"
    "    for (;;) {\n"
    "      const chunk = await decompressionReader.read();\n"
    "      if (chunk.done) break;\n"
    "      decompressedChunks.push(Buffer.from(chunk.value));\n"
    "    }\n"
    "    check('DecompressionStream', Buffer.concat(decompressedChunks).toString() === 'compress me');\n"
    "    check('no watchdog timeout', globalThis.__webStreamTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - web streams crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__webStreamsDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-webstreams-XXXXXX";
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
    fprintf(stderr, "chdir failed: %s\n", strerror(errno));
    return 2;
  }

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(!jsrt_module_is_builtin_loaded(context, "node:stream/web"),
        "stream/web starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "web streams main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:stream/web"),
        "stream/web loaded by its globals");

  check(jsrt_context_run(context) == 0, "web streams loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__webStreamsDone");
  check(JS_ToBool(ctx, done) == 1, "async web streams work completed");
  JS_FreeValue(ctx, done);

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__webStreamResults");
  check(JS_IsArray(ctx, results), "web streams results collected");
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
  printf("all web streams tests passed\n");
  return 0;
}
