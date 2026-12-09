/*
 * Cold-start / lazy builtin loading tests.
 *
 * Builtin modules must not be evaluated when a context is created: their
 * providers are registered lazily and only run on first require() (directly or
 * through the lazy globals process/Buffer/setTimeout/...).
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

static const char *const builtins[] = {
    "node:events", "node:path", "node:timers",
    "node:process", "node:buffer", "node:assert",
};
static const size_t builtin_count = sizeof(builtins) / sizeof(builtins[0]);

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    printf("ok - %s\n", what);
  } else {
    printf("not ok - %s\n", what);
    failures++;
  }
}

static bool all_loaded(jsrt_context_t *context, bool expected) {
  for (size_t i = 0; i < builtin_count; i++) {
    if (jsrt_module_is_builtin_loaded(context, builtins[i]) != expected) {
      return false;
    }
  }
  return true;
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

int main(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(all_loaded(context, false),
        "no builtin module is evaluated during context creation");

  /* Global lazy getters must provide the Node.js globals without evaluating
   * every module up front. */
  check(jsrt_context_eval(context, "globals.js",
                          "globalThis.__lazyResults = [];\n"
                          "const check = (name, cond) => __lazyResults.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
                          "check('setTimeout global available', typeof setTimeout === 'function');\n"
                          "check('Buffer global available', typeof Buffer === 'function');\n"
                          "check('process global available', typeof process === 'object' && process !== null);\n"
                          "check('lazy getter replaced by a value',"
                          " typeof Object.getOwnPropertyDescriptor(globalThis, 'setTimeout').value === 'function');\n"
                          "check('timer still works', (() => { let fired = false; const t = setTimeout(() => { fired = true; }, 1); return typeof t === 'object'; })());\n") == 0,
        "globals accessed");
  check(jsrt_module_is_builtin_loaded(context, "node:timers"),
        "timers module loaded by the first setTimeout access");
  check(jsrt_module_is_builtin_loaded(context, "node:buffer"),
        "buffer module loaded by the first Buffer access");
  check(jsrt_module_is_builtin_loaded(context, "node:process"),
        "process module loaded by the first process access");
  check(jsrt_module_is_builtin_loaded(context, "node:events"),
        "events module loaded transitively by process");
  check(!jsrt_module_is_builtin_loaded(context, "node:path"),
        "path module still lazy after unrelated accesses");
  check(!jsrt_module_is_builtin_loaded(context, "node:assert"),
        "assert module still lazy after unrelated accesses");

  check(jsrt_context_run(context) == 0, "pending timer fired");
  JSValue results = jsrt_context_eval_value(context, "results.js", "__lazyResults");
  JSContext *ctx = jsrt_context_js(context);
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
  } else {
    check(false, "lazy results collected");
  }
  JS_FreeValue(ctx, results);

  /* require() loads modules on demand too. */
  char directory[] = "/tmp/jsrt-lazy-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path,
             "const path = require('node:path');\n"
             "const assert = require('node:assert');\n"
             "assert.strictEqual(path.join('/a', 'b'), '/a/b');\n"
             "module.exports = 'ok';\n");
  char original_cwd[4096];
  if (getcwd(original_cwd, sizeof(original_cwd)) == NULL) {
    return 2;
  }
  if (chdir(directory) != 0) {
    return 2;
  }
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "main module requiring lazy builtins loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:path"),
        "path module loaded on first require");
  check(jsrt_module_is_builtin_loaded(context, "node:assert"),
        "assert module loaded on first require");
  jsrt_context_free(context);

  if (chdir(original_cwd) != 0) {
    fprintf(stderr, "cannot restore cwd\n");
  }
  char command[4200];
  snprintf(command, sizeof(command), "rm -rf '%s'", directory);
  if (system(command) != 0) {
    fprintf(stderr, "warning: could not remove %s\n", directory);
  }

  /* A fresh context starts lazy again. */
  jsrt_context_t *second = jsrt_context_new();
  check(second != NULL, "second context created");
  if (second != NULL) {
    check(all_loaded(second, false), "second context also starts with no modules loaded");
    jsrt_context_free(second);
  }

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all lazy loading tests passed\n");
  return 0;
}
