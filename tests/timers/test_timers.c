/*
 * node:timers tests: globals, ordering, arguments, intervals, clearing,
 * ref/unref semantics and Timeout#refresh.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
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

static void print_results(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue results = jsrt_context_eval_value(context, "results.js", "__timerResults");
  if (!JS_IsArray(ctx, results)) {
    check(false, "timer results collected");
    JS_FreeValue(ctx, results);
    return;
  }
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
  JS_FreeValue(ctx, results);
}

int main(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  JSContext *ctx = jsrt_context_js(context);

  const char *setup =
      "globalThis.__timerResults = [];\n"
      "const results = __timerResults;\n"
      "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
      "check('timer globals exist', typeof setTimeout === 'function' &&"
      " typeof setInterval === 'function' && typeof setImmediate === 'function' &&"
      " typeof clearTimeout === 'function');\n"
      "const order = [];\n"
      "setTimeout((a, b) => order.push('t10:' + a + ':' + b), 10, 'x', 2);\n"
      "setImmediate(() => order.push('immediate'));\n"
      "setTimeout(() => order.push('t0'), 0);\n"
      "let intervalTicks = 0;\n"
      "const interval = setInterval(() => {\n"
      "  intervalTicks++;\n"
      "  if (intervalTicks === 3) { clearInterval(interval); }\n"
      "}, 1);\n"
      "let nested = 0;\n"
      "setTimeout(() => { nested++; setTimeout(() => { nested++; }, 1); }, 1);\n"
      "let clearedRan = false;\n"
      "const cleared = setTimeout(() => { clearedRan = true; }, 1);\n"
      "clearTimeout(cleared);\n"
      "const primitive = setTimeout(() => {}, 1000);\n"
      "check('timeout converts to a handle', Number(primitive) > 0);\n"
      "check('timeout hasRef', primitive.hasRef() === true);\n"
      "clearTimeout(primitive);\n"
      "let refreshed = false;\n"
      "const refreshTimer = setTimeout(() => { refreshed = true; }, 100);\n"
      "refreshTimer.refresh();\n"
      "setTimeout(() => {\n"
      "  check('timeout ordering', order.join(',') === 'immediate,t0,t10:x:2');\n"
      "  check('interval fired three times', intervalTicks === 3);\n"
      "  check('nested timer executed', nested === 2);\n"
      "  check('clearTimeout prevents the callback', clearedRan === false);\n"
      "  check('refreshed timer fired', refreshed === true);\n"
      "}, 150);\n";

  check(jsrt_context_eval(context, "timers-setup.js", setup) == 0, "timers script evaluated");
  check(jsrt_context_run(context) == 0, "timers loop ran to completion");
  print_results(context);

  /* unref(): must not keep the loop alive, but must still fire when ref'd. */
  check(jsrt_context_eval(context, "unref.js",
                          "globalThis.__unrefFired = false;\n"
                          "const quiet = setTimeout(() => { __unrefFired = true; }, 30);\n"
                          "quiet.unref();\n"
                          "globalThis.__quietTimer = quiet;\n") == 0,
        "unref timer scheduled");
  check(jsrt_context_run(context) == 0, "loop returned despite the unref'd timer");
  JSValue fired = jsrt_context_eval_value(context, "unref-check.js", "__unrefFired");
  check(JS_ToBool(ctx, fired) == 0, "unref'd timer did not keep the loop alive");
  JS_FreeValue(ctx, fired);

  check(jsrt_context_eval(context, "ref.js",
                          "__quietTimer.ref();\n"
                          "__quietTimer.hasRef() === true;\n") == 0,
        "timer re-referenced");
  check(jsrt_context_run(context) == 0, "loop waited for the referenced timer");
  fired = jsrt_context_eval_value(context, "unref-check2.js", "__unrefFired");
  check(JS_ToBool(ctx, fired) == 1, "referenced timer fired");
  JS_FreeValue(ctx, fired);

  jsrt_context_free(context);

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all timer tests passed\n");
  return 0;
}
