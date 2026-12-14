/*
 * Degraded stub modules: diagnostic_channel, inspector, perf_hooks, v8 and
 * the global performance object.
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
    "globalThis.__stubResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const dc = require('node:diagnostic_channel');\n"
    "const inspector = require('node:inspector');\n"
    "const perf = require('node:perf_hooks');\n"
    "const v8 = require('node:v8');\n"
    "check('diagnostic_channel exports', typeof dc.channel === 'function' && typeof dc.tracingChannel === 'function');\n"
    "const channel = dc.channel('test');\n"
    "let published = null;\n"
    "check('channel initially empty', channel.hasSubscribers === false);\n"
    "const subscription = channel.subscribe((value) => { published = value; });\n"
    "channel.publish('hello');\n"
    "check('channel publish', published === 'hello' && channel.hasSubscribers === true);\n"
    "subscription.dispose();\n"
    "check('channel dispose', channel.hasSubscribers === false);\n"
    "const tracing = dc.tracingChannel('trace');\n"
    "check('tracingChannel', tracing.start && tracing.asyncStart && tracing.traceSync(() => 5) === 5);\n"
    "check('inspector exports', typeof inspector.open === 'function' && typeof inspector.Session === 'function');\n"
    "const session = new inspector.Session();\n"
    "check('performance basics', typeof perf.performance.now() === 'number' && perf.performance.now() > 0 && typeof perf.performance.timeOrigin === 'number');\n"
    "check('global performance is the module instance', performance === perf.performance);\n"
    "check('nodeTiming/eventLoopUtilization', typeof perf.performance.nodeTiming === 'object' && perf.performance.nodeTiming.entryType === 'node' && typeof perf.performance.eventLoopUtilization().utilization === 'number');\n"
    "perf.performance.mark('a');\n"
    "perf.performance.measure('m', 'a');\n"
    "check('performance entries', perf.performance.getEntriesByType('mark').length === 1 && perf.performance.getEntriesByType('measure').length === 1);\n"
    "check('PerformanceObserver', typeof perf.PerformanceObserver === 'function');\n"
    "check('eventLoopUtilization', typeof perf.eventLoopUtilization().utilization === 'number');\n"
    "check('monitorEventLoopDelay', typeof perf.monitorEventLoopDelay().enable === 'function');\n"
    "check('v8 heap stats', v8.getHeapStatistics().total_heap_size === 0 && typeof v8.getHeapStatistics().heap_size_limit === 'number');\n"
    "check('v8 serialize/deserialize', Buffer.isBuffer(v8.serialize({})) && v8.deserialize() === undefined);\n"
    "check('v8 misc', v8.cachedDataVersionTag() === 0 && typeof v8.writeHeapSnapshot() === 'string');\n"
    "const watchdog = setTimeout(() => { globalThis.__stubTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    await new Promise((resolve) => session.connect(resolve));\n"
    "    const response = await new Promise((resolve) => session.post('Runtime.enable', {}, (error, result) => resolve({ error, result })));\n"
    "    check('inspector session round trip', response.error === null && typeof response.result === 'object');\n"
    "    await new Promise((resolve) => session.disconnect(resolve));\n"
    "    check('no watchdog timeout', globalThis.__stubTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - stubs crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__stubsDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-stubs-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:perf_hooks"),
        "stubs start unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "stub test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "stub test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__stubsDone");
  check(JS_ToBool(ctx, done) == 1, "async stub work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__stubResults");
  check(JS_IsArray(ctx, results), "stub results collected");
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
  printf("all stub tests passed\n");
  return 0;
}
