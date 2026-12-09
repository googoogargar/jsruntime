/*
 * stream extras: stream/promises, stream/consumers and stream/iter.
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
    "globalThis.__streamExtraResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const { pipeline, finished } = require('node:stream/promises');\n"
    "const consumers = require('node:stream/consumers');\n"
    "const iter = require('node:stream/iter');\n"
    "const { Readable, PassThrough } = require('node:stream');\n"
    "check('exports', typeof pipeline === 'function' && typeof finished === 'function' && typeof consumers.buffer === 'function' && typeof iter.iterate === 'function');\n"
    "const watchdog = setTimeout(() => { globalThis.__streamExtraTimedOut = true; }, 5000);\n"
    "function makeStream(chunks) {\n"
    "  const stream = new Readable({ read() {} });\n"
    "  setTimeout(() => { for (const chunk of chunks) { stream.push(chunk); } stream.push(null); }, 0);\n"
    "  return stream;\n"
    "}\n"
    "(async () => {\n"
    "  try {\n"
    "    const source = new Readable({ read() {} });\n"
    "    const sink = new PassThrough();\n"
    "    const piped = [];\n"
    "    sink.on('data', (chunk) => piped.push(chunk.toString()));\n"
    "    const pipelinePromise = pipeline(source, sink);\n"
    "    setTimeout(() => { source.push('he'); source.push('llo'); source.push(null); }, 0);\n"
    "    await pipelinePromise;\n"
    "    check('promises.pipeline', piped.join('') === 'hello');\n"
    "\n"
    "    const ending = new PassThrough();\n"
    "    ending.resume();\n"
    "    ending.end('x');\n"
    "    await finished(ending);\n"
    "    check('promises.finished', ending.writableFinished === true);\n"
    "\n"
    "    const buffered = await consumers.buffer(makeStream(['ab', 'cd']));\n"
    "    check('consumers.buffer', Buffer.isBuffer(buffered) && buffered.toString() === 'abcd');\n"
    "    check('consumers.text', (await consumers.text(makeStream(['he', 'llo']))) === 'hello');\n"
    "    const parsed = await consumers.json(makeStream(['{\"a\":', '1}']));\n"
    "    check('consumers.json', parsed.a === 1);\n"
    "    const arrayBuffer = await consumers.arrayBuffer(makeStream(['xy']));\n"
    "    check('consumers.arrayBuffer', arrayBuffer.byteLength === 2 && new Uint8Array(arrayBuffer)[0] === 120);\n"
    "    let blobError = null;\n"
    "    try { await consumers.blob(makeStream(['x'])); } catch (error) { blobError = error; }\n"
    "    check('consumers.blob unsupported', blobError !== null && blobError.code === 'ERR_METHOD_NOT_IMPLEMENTED');\n"
    "\n"
    "    const objects = new Readable({ objectMode: true, read() {} });\n"
    "    setTimeout(() => { objects.push({}); objects.push(null); }, 0);\n"
    "    let invalid = null;\n"
    "    try { await consumers.buffer(objects); } catch (error) { invalid = error; }\n"
    "    check('consumers rejects non-byte chunks', invalid instanceof TypeError);\n"
    "\n"
    "    const iterated = [];\n"
    "    for await (const chunk of iter.iterate(makeStream(['a', 'b']))) { iterated.push(chunk.toString()); }\n"
    "    check('iter.iterate', iterated.join(',') === 'a,b');\n"
    "    const collected = await iter.collect(makeStream(['x', 'y']));\n"
    "    check('iter.collect', collected.length === 2 && collected[0].toString() === 'x');\n"
    "    const mapped = await iter.map(makeStream(['1', '2']), (chunk) => Number(chunk.toString()) * 2);\n"
    "    check('iter.map', mapped.join(',') === '2,4');\n"
    "    const filtered = await iter.filter(makeStream(['a', 'b', 'c']), (chunk) => chunk.toString() !== 'b');\n"
    "    check('iter.filter', filtered.map(String).join(',') === 'a,c');\n"
    "    const total = await iter.reduce(makeStream(['1', '2']), (accumulator, chunk) => accumulator + Number(chunk.toString()), 0);\n"
    "    check('iter.reduce', total === 3);\n"
    "    check('iter.toArray', (await iter.toArray(makeStream(['x', 'y']))).length === 2);\n"
    "    const flattened = [];\n"
    "    for await (const chunk of iter.flatMap(makeStream(['a', 'b']), (value) => [value.toString() + '1', value.toString() + '2'])) { flattened.push(chunk); }\n"
    "    check('iter.flatMap', flattened.join(',') === 'a1,a2,b1,b2');\n"
    "    const taken = [];\n"
    "    for await (const chunk of iter.take(makeStream(['a', 'b', 'c']), 2)) { taken.push(chunk.toString()); }\n"
    "    check('iter.take', taken.join(',') === 'a,b');\n"
    "    const found = await iter.find(makeStream(['a', 'b']), (chunk) => chunk.toString() === 'b');\n"
    "    check('iter.find', String(found) === 'b');\n"
    "    check('iter.some', (await iter.some(makeStream(['a']), (chunk) => chunk.toString() === 'a')) === true);\n"
    "    let invalidIterable = null;\n"
    "    try { iter.iterate({}); } catch (error) { invalidIterable = error; }\n"
    "    check('iter.iterate rejects non-streams', invalidIterable instanceof TypeError);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - stream extras crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__streamExtrasDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-stream-extra-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:stream/promises"),
        "stream/promises starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "stream extras main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:stream/promises"),
        "stream/promises loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:stream/consumers"),
        "stream/consumers loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:stream/iter"),
        "stream/iter loaded on demand");

  check(jsrt_context_run(context) == 0, "stream extras loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__streamExtrasDone");
  check(JS_ToBool(ctx, done) == 1, "async extras completed");
  JS_FreeValue(ctx, done);

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__streamExtraResults");
  check(JS_IsArray(ctx, results), "stream extras results collected");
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
  printf("all stream extras tests passed\n");
  return 0;
}
