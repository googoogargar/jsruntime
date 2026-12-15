/*
 * node:stream tests: flowing/paused reads, encodings, async iteration,
 * writable backpressure, duplex/transform/passthrough, pipeline and finished.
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
    "globalThis.__streamResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const Stream = require('node:stream');\n"
    "const { Readable, Writable, Duplex, Transform, PassThrough, pipeline, finished } = Stream;\n"
    "check('export shape', typeof Stream === 'function' && Stream.Readable === Readable && typeof Stream.pipeline === 'function' && typeof Stream.finished === 'function');\n"
    "check('callable constructors', Stream.Stream === Stream && ['Stream','Readable','Writable','Duplex'].every((name) => { try { Stream[name].call({}); return true; } catch (e) { return false; } }));\n"
    "const watchdog = setTimeout(() => { globalThis.__streamTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    check('wrap/duplexPair exports', typeof Readable.wrap === 'function' && typeof Stream.duplexPair === 'function');\n"
    "    const pipeDrainTarget = new Writable({ highWaterMark: 4, write(chunk, enc, cb) { setTimeout(cb, 1); } });\n"
    "    const pipeDrainSource = Readable.from([Buffer.from('aaaa'), Buffer.from('bbbb'), Buffer.from('cccc')]);\n"
    "    let pipeDrained = 0;\n"
    "    pipeDrainTarget.on('drain', () => { pipeDrained++; });\n"
    "    await new Promise((resolve, reject) => { pipeDrainTarget.on('finish', resolve); pipeDrainTarget.on('error', reject); pipeDrainSource.pipe(pipeDrainTarget); });\n"
    "    check('pipe resumes on drain', pipeDrained > 0);\n"
    "    const baseStream = new Stream();\n"
    "    check('Readable.toArray', typeof Stream.Readable.toArray === 'function' && typeof Readable.prototype.toArray === 'function');\n"
    "    check('Readable.iterator', typeof Readable.prototype.iterator === 'function' && typeof Readable.from(['a']).iterator({ destroyOnReturn: true }).next === 'function');\n"
    "    const syncRead = new Readable({ read() { this.push(Buffer.from('sync')); } });\n"
    "    const syncChunk = syncRead.read();\n"
    "    check('Readable.read sync push', syncChunk !== null && syncChunk.toString() === 'sync');\n"
    "    check('Readable.of', typeof Readable.of === 'function');\n"
    "    check('Stream destroy', baseStream.destroy() === baseStream && baseStream.destroyed === true);\n"
    "    const abortedReadable = new Readable({ read() {} });\n"
    "    abortedReadable.destroy();\n"
    "    const abortedWritable = new Writable({ write(chunk, encoding, callback) { callback(); } });\n"
    "    abortedWritable.destroy();\n"
    "    check('aborted getters', abortedReadable.readableAborted === true && abortedWritable.writableAborted === true);\n"
    "    const closeOrder = [];\n"
    "    const closeTarget = new PassThrough();\n"
    "    closeTarget.on('finish', () => closeOrder.push('finish'));\n"
    "    closeTarget.on('close', () => closeOrder.push('close'));\n"
    "    closeTarget.end('x');\n"
    "    await new Promise((resolve) => setTimeout(resolve, 20));\n"
    "    check('autoDestroy close', closeOrder.join(',') === 'finish,close');\n"
    "    check('default highWaterMark', Stream.getDefaultHighWaterMark(false) === 16384 && Stream.getDefaultHighWaterMark(true) === 16);\n"
    "    Stream.setDefaultHighWaterMark(false, 32768);\n"
    "    check('set default highWaterMark', Stream.getDefaultHighWaterMark(false) === 32768);\n"
    "    Stream.setDefaultHighWaterMark(false, 16384);\n"
    "    const abortStream = new Readable({ read() {} });\n"
    "    const abortController = new AbortController();\n"
    "    Stream.addAbortSignal(abortController.signal, abortStream);\n"
    "    abortController.abort();\n"
    "    check('addAbortSignal', abortStream.readableAborted === true);\n"
    "    const disposedStream = new Readable({ read() {} });\n"
    "    check('Stream dispose', typeof disposedStream[Symbol.dispose] === 'function');\n"
    "    disposedStream[Symbol.dispose]();\n"
    "    check('Stream disposed', disposedStream.destroyed === true);\n"
    "    const corkedWritable = new Writable({ write(chunk, encoding, callback) { callback(); } });\n"
    "    corkedWritable.cork();\n"
    "    corkedWritable.write('buffered');\n"
    "    check('writable cork state', corkedWritable.writableCorked === 1 && Array.isArray(corkedWritable.writableBuffer));\n"
    "    const didReadStream = new Readable({ read() {} });\n"
    "    didReadStream.push('data');\n"
    "    didReadStream.read();\n"
    "    check('readableDidRead', didReadStream.readableDidRead === true);\n"
    "    const objectStream = new Readable({ objectMode: true, read() {} });\n"
    "    objectStream.setEncoding('utf8');\n"
    "    const objectWritable = new Writable({ objectMode: true, write(chunk, encoding, callback) { callback(); } });\n"
    "    check('stream mode getters', objectStream.readableObjectMode === true && objectStream.readableEncoding === 'utf8' && objectWritable.writableObjectMode === true);\n"
    "    check('Readable.toArray', (await Readable.from(['a', 'b']).toArray()).join('') === 'ab');\n"
    "    check('Readable.from Buffer', (await Readable.from(Buffer.from('abc')).toArray()).join('') === 'abc');\n"
    "check('Readable.from string', (await Readable.from('hello').toArray()).join('') === 'hello');\n"
    "    objectWritable.destroy();\n"
    "    corkedWritable.uncork();\n"
    "    await new Promise((resolve) => corkedWritable.end(resolve));\n"
    "    const pair = Stream.duplexPair();\n"
    "    const pairChunks = [];\n"
    "    pair[1].on('data', (chunk) => pairChunks.push(chunk.toString()));\n"
    "    const pairEnded = new Promise((resolve) => pair[1].on('end', resolve));\n"
    "    pair[0].end('pair');\n"
    "    await pairEnded;\n"
    "    check('duplexPair', pairChunks.join('') === 'pair');\n"
    "    const oldStream = new (require('node:events').EventEmitter)();\n"
    "    oldStream.pause = () => {};\n"
    "    oldStream.resume = () => {};\n"
    "    const wrapped = Readable.wrap(oldStream);\n"
    "    const wrappedChunks = [];\n"
    "    wrapped.on('data', (chunk) => wrappedChunks.push(chunk.toString()));\n"
    "    const wrappedEnded = new Promise((resolve) => wrapped.on('end', resolve));\n"
    "    oldStream.emit('data', Buffer.from('old'));\n"
    "    oldStream.emit('end');\n"
    "    await wrappedEnded;\n"
    "    check('Readable.wrap', wrappedChunks.join('') === 'old');\n"
    "    const composed = Stream.compose(new PassThrough(), new Transform({ transform(chunk, encoding, callback) { callback(null, chunk.toString().toUpperCase()); } }));\n"
    "    let composedOut = '';\n"
    "    composed.on('data', (chunk) => { composedOut += chunk.toString(); });\n"
    "    const composedEnded = new Promise((resolve) => composed.on('end', resolve));\n"
    "    composed.end('abc');\n"
    "    await composedEnded;\n"
    "    check('stream.compose', composedOut === 'ABC');\n"
    "    const flowing = new Readable({ read() {} });\n"
    "    const chunks = [];\n"
    "    flowing.on('data', (chunk) => chunks.push(chunk.toString()));\n"
    "    const ended = new Promise((resolve) => flowing.on('end', resolve));\n"
    "    flowing.push('one');\n"
    "    flowing.push('two');\n"
    "    flowing.push(null);\n"
    "    await ended;\n"
    "    check('flowing data per chunk', chunks.join(',') === 'one,two');\n"
    "\n"
    "    const paused = new Readable({ read() {} });\n"
    "    paused.push('hello');\n"
    "    paused.push(' world');\n"
    "    paused.push(null);\n"
    "    check('paused read returns one chunk', paused.read().toString() === 'hello');\n"
    "    check('paused read second chunk', paused.read().toString() === ' world');\n"
    "    check('read after end', paused.read() === null);\n"
    "\n"
    "    const sized = new Readable({ read() {} });\n"
    "    sized.push('abcdef');\n"
    "    check('read(n) slices', sized.read(3).toString() === 'abc' && sized.read(3).toString() === 'def');\n"
    "\n"
    "    const decoded = new Readable({ read() {} });\n"
    "    decoded.setEncoding('utf8');\n"
    "    const decodedChunks = [];\n"
    "    decoded.on('data', (chunk) => decodedChunks.push(chunk));\n"
    "    const decodedEnd = new Promise((resolve) => decoded.on('end', resolve));\n"
    "    decoded.push(Buffer.from([0xc3]));\n"
    "    decoded.push(Buffer.from([0xa9]));\n"
    "    decoded.push('!');\n"
    "    decoded.push(null);\n"
    "    await decodedEnd;\n"
    "    check('setEncoding splits multibyte', decodedChunks.join('') === 'é!');\n"
    "\n"
    "    const iterated = new Readable({ read() {} });\n"
    "    const iteratedChunks = [];\n"
    "    const iteration = (async () => {\n"
    "      for await (const chunk of iterated) { iteratedChunks.push(chunk.toString()); }\n"
    "      return iteratedChunks.join(',');\n"
    "    })();\n"
    "    iterated.push('a');\n"
    "    setTimeout(() => { iterated.push('b'); iterated.push(null); }, 0);\n"
    "    check('async iterator', (await iteration) === 'a,b');\n"
    "\n"
    "    const written = [];\n"
    "    const writable = new Writable({ write(chunk, encoding, callback) { written.push(chunk.toString()); setTimeout(callback, 0); } });\n"
    "    const writableFinished = new Promise((resolve) => writable.on('finish', resolve));\n"
    "    check('write returns true below hwm', writable.write('a') === true);\n"
    "    writable.end('c');\n"
    "    await writableFinished;\n"
    "    check('writable order', written.join(',') === 'a,c');\n"
    "    check('writable finished flags', writable.writableFinished === true && writable.writableEnded === true);\n"
    "\n"
    "    const slow = new Writable({ highWaterMark: 2, write(chunk, encoding, callback) { setTimeout(callback, 10); } });\n"
    "    check('backpressure write returns false', slow.write('ab') === false);\n"
    "    const drained = new Promise((resolve) => slow.once('drain', resolve));\n"
    "    await drained;\n"
    "    check('drain emitted', slow.writableLength === 0);\n"
    "    slow.end();\n"
    "\n"
    "    const upper = new Transform({ transform(chunk, encoding, callback) { callback(null, chunk.toString().toUpperCase()); } });\n"
    "    const upperChunks = [];\n"
    "    upper.on('data', (chunk) => upperChunks.push(chunk.toString()));\n"
    "    const upperEnd = new Promise((resolve) => upper.on('end', resolve));\n"
    "    upper.write('ab');\n"
    "    upper.end('cd');\n"
    "    await upperEnd;\n"
    "    check('transform', upperChunks.join('') === 'ABCD');\n"
    "\n"
    "    const through = new PassThrough();\n"
    "    const throughChunks = [];\n"
    "    through.on('data', (chunk) => throughChunks.push(chunk.toString()));\n"
    "    const throughEnd = new Promise((resolve) => through.on('end', resolve));\n"
    "    through.end('x');\n"
    "    await throughEnd;\n"
    "    check('passthrough', throughChunks.join('') === 'x');\n"
    "\n"
    "    const duplex = new Duplex({ read() {}, write(chunk, encoding, callback) { this.push(chunk); callback(); } });\n"
    "    const duplexChunks = [];\n"
    "    duplex.on('data', (chunk) => duplexChunks.push(chunk.toString()));\n"
    "    const duplexEnd = new Promise((resolve) => duplex.on('end', resolve));\n"
    "    duplex.write('echo');\n"
    "    duplex.push(null);\n"
    "    await duplexEnd;\n"
    "    check('duplex', duplexChunks.join('') === 'echo');\n"
    "\n"
    "    const source = new Readable({ read() {} });\n"
    "    const sink = new PassThrough();\n"
    "    const sinkChunks = [];\n"
    "    sink.on('data', (chunk) => sinkChunks.push(chunk.toString()));\n"
    "    const piped = new Promise((resolve, reject) => pipeline(source, sink, (error) => error ? reject(error) : resolve()));\n"
    "    setTimeout(() => { source.push('he'); source.push('llo'); source.push(null); }, 0);\n"
    "    await piped;\n"
    "    check('pipeline transfers data', sinkChunks.join('') === 'hello');\n"
    "\n"
    "    const failingSource = new Readable({ read() {} });\n"
    "    const failing = new Transform({ transform(chunk, encoding, callback) { callback(new Error('boom')); } });\n"
    "    const failingSink = new PassThrough();\n"
    "    failingSink.resume();\n"
    "    const pipelineError = await new Promise((resolve) => {\n"
    "      pipeline(failingSource, failing, failingSink, (error) => resolve(error));\n"
    "      setTimeout(() => failingSource.push('x'), 0);\n"
    "    });\n"
    "    check('pipeline propagates errors', pipelineError !== null && pipelineError.message === 'boom');\n"
    "\n"
    "    const fin = new PassThrough();\n"
    "    fin.resume();\n"
    "    const finishedEvent = new Promise((resolve) => finished(fin, (error) => resolve(error)));\n"
    "    fin.end('z');\n"
    "    check('finished callback', (await finishedEvent) === null);\n"
    "\n"
    "    const objects = new Readable({ objectMode: true, read() {} });\n"
    "    const values = [];\n"
    "    objects.on('data', (value) => values.push(value));\n"
    "    const objectsEnd = new Promise((resolve) => objects.on('end', resolve));\n"
    "    objects.push({ a: 1 });\n"
    "    objects.push(2);\n"
    "    objects.push(null);\n"
    "    await objectsEnd;\n"
    "    check('object mode', values.length === 2 && values[0].a === 1 && values[1] === 2);\n"
    "\n"
    "    check('no watchdog timeout', globalThis.__streamTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - stream test crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__streamDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-stream-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:stream"),
        "stream starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "stream test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:stream"),
        "stream loaded on demand");

  check(jsrt_context_run(context) == 0, "stream test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__streamDone");
  check(JS_ToBool(ctx, done) == 1, "async stream work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__streamResults");
  check(JS_IsArray(ctx, results), "stream results collected");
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
  printf("all stream tests passed\n");
  return 0;
}
