/*
 * node:events tests — static helpers, async iteration and abort listeners.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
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

static const char *const main_source =
    "const events = require('node:events');\n"
    "const results = [];\n"
    "globalThis.__eventResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const mixed = function () {};\n"
    "Object.setPrototypeOf(mixed, events.EventEmitter.prototype);\n"
    "mixed.on('mount', () => {});\n"
    "check('EventEmitter mixin', mixed._events !== undefined && mixed._eventsCount === 1);\n"
    "const emitter = new events.EventEmitter();\n"
    "function listener() {}\n"
    "emitter.on('x', listener);\n"
    "check('getEventListeners', events.getEventListeners(emitter, 'x').length === 1 && events.getEventListeners(emitter, 'x')[0] === listener);\n"
    "check('listenerCount', events.listenerCount(emitter, 'x') === 1);\n"
    "const onceTarget = new events.EventEmitter();\n"
    "const onceDelegate = new events.EventEmitter();\n"
    "const originalOn = onceTarget.on.bind(onceTarget);\n"
    "onceTarget.on = (type, listener) => onceDelegate.on(type, listener);\n"
    "let onceHits = 0;\n"
    "onceTarget.once('delegated', () => { onceHits++; });\n"
    "onceDelegate.emit('delegated');\n"
    "check('once delegates to on', onceHits === 1);\n"
    "check('getMaxListeners', events.getMaxListeners(emitter) === 10);\n"
    "const asyncEmitter = new events.EventEmitterAsyncResource({ name: 'async-emitter' });\n"
    "let asyncEmitterHits = 0;\n"
    "asyncEmitter.on('event', () => { asyncEmitterHits++; });\n"
    "asyncEmitter.emit('event');\n"
    "check('EventEmitterAsyncResource', asyncEmitterHits === 1 && typeof asyncEmitter.asyncId === 'number' && typeof asyncEmitter.triggerAsyncId === 'number' && asyncEmitter.asyncResource !== null);\n"
    "asyncEmitter.emitDestroy();\n"
    "check('symbols', typeof events.errorMonitor === 'symbol' && events.captureRejectionSymbol === Symbol.for('nodejs.rejection'));\n"
    "(async () => {\n"
    "  try {\n"
    "    const iterator = events.on(emitter, 'tick');\n"
    "    const pending = iterator.next();\n"
    "    emitter.emit('tick', 'a', 'b');\n"
    "    const result = await pending;\n"
    "    check('events.on async iterator', result.value.join(',') === 'a,b');\n"
    "    await iterator.return();\n"
    "    const rejectionEmitter = new events.EventEmitter({ captureRejections: true });\n"
    "    let capturedRejection = null;\n"
    "    rejectionEmitter.on('error', (error) => { capturedRejection = error; });\n"
    "    rejectionEmitter.on('work', async () => { throw new Error('captured'); });\n"
    "    rejectionEmitter.emit('work');\n"
    "    await new Promise((resolve) => setTimeout(resolve, 1));\n"
    "    check('captureRejections', capturedRejection !== null && capturedRejection.message === 'captured');\n"
    "    const abortController = new AbortController();\n"
    "    const abortingOnce = events.once(new events.EventEmitter(), 'never', { signal: abortController.signal });\n"
    "    abortController.abort();\n"
    "    let onceAbortError = null;\n"
    "    try { await abortingOnce; } catch (error) { onceAbortError = error; }\n"
    "    check('events.once signal abort', onceAbortError !== null && onceAbortError.name === 'AbortError');\n"
    "    const onAbortController = new AbortController();\n"
    "    const abortingIterator = events.on(new events.EventEmitter(), 'never', { signal: onAbortController.signal });\n"
    "    const abortingNext = abortingIterator.next();\n"
    "    onAbortController.abort();\n"
    "    let onAbortError = null;\n"
    "    try { await abortingNext; } catch (error) { onAbortError = error; }\n"
    "    check('events.on signal abort', onAbortError !== null && onAbortError.name === 'AbortError');\n"
    "    if (typeof AbortController === 'function') {\n"
    "      const controller = new AbortController();\n"
    "      let aborted = false;\n"
    "      const handle = events.addAbortListener(controller.signal, () => { aborted = true; });\n"
    "      controller.abort();\n"
    "      await new Promise((resolve) => setTimeout(resolve, 0));\n"
    "      handle.dispose();\n"
    "      check('addAbortListener', aborted === true);\n"
    "    } else {\n"
    "      results.push('ok - addAbortListener (skipped)');\n"
    "    }\n"
    "  } catch (error) {\n"
    "    results.push('not ok - events async: ' + error.message);\n"
    "  } finally {\n"
    "    globalThis.__eventDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  char directory[] = "/tmp/jsrt-events-XXXXXX";
  check(mkdtemp(directory) != NULL, "temp directory created");
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  FILE *main_file = fopen(main_path, "wb");
  if (main_file != NULL) {
    fputs(main_source, main_file);
    fclose(main_file);
  }
  JSValue exports = jsrt_module_load_main(context, main_path);
  bool loaded = !JS_IsException(exports);
  if (!loaded) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(jsrt_context_js(context), exports);
  }
  check(loaded, "events script evaluated");
  check(jsrt_context_run(context) == 0, "events loop ran");
  JSContext *ctx = jsrt_context_js(context);
  JSValue done = jsrt_context_eval_value(context, "done.js", "__eventDone");
  check(JS_ToBool(ctx, done) == 1, "events async checks completed");
  JS_FreeValue(ctx, done);
  JSValue results_value =
      jsrt_context_eval_value(context, "results.js", "__eventResults");
  check(JS_IsArray(ctx, results_value), "events results collected");
  if (JS_IsArray(ctx, results_value)) {
    uint32_t length = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, results_value, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    for (uint32_t i = 0; i < length; i++) {
      JSValue item = JS_GetPropertyUint32(ctx, results_value, i);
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
  JS_FreeValue(ctx, results_value);
  jsrt_context_free(context);
  rmdir(directory);
  if (failures == 0) {
    printf("all events tests passed\n");
  }
  return failures == 0 ? 0 : 1;
}
