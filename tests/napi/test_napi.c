/*
 * napi tests: load a .node addon and call exported functions.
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

#ifndef ADDON_PATH
#error "ADDON_PATH must be defined"
#endif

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

int main(void) {
  char source[4096];
  snprintf(source, sizeof(source),
           "const results = [];\n"
           "globalThis.__napiResults = results;\n"
           "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
           "const addon = require('%s');\n"
           "check('exports', typeof addon.add === 'function' && typeof addon.greet === 'function' && typeof addon.makeObject === 'function');\n"
           "check('add', addon.add(2, 3) === 5);\n"
           "check('greet', addon.greet('napi') === 'hello napi');\n"
           "const object = addon.makeObject();\n"
           "check('object property', object !== null && object.answer === 42);\n"
           "check('module cache', require('%s') === addon);\n"
           "check('class export type', typeof addon.Counter === 'function');\n"
           "const counter = new addon.Counter();\n"
           "check('ctor prototype method', typeof addon.Counter.prototype.increment === 'function');\n"
           "check('instance prototype', Object.getPrototypeOf(counter) === addon.Counter.prototype);\n"
           "check('instance method type', typeof counter.increment === 'function');\n"
           "check('napi class method', counter.increment() === 1 && counter.increment() === 2);\n"
           "check('napi class getter', counter.value === 2);\n"
           "check('napi_define_properties', addon.definedValue === 42);\n"
           "(async () => {\n"
           "  try {\n"
           "    const value = await new Promise((resolve, reject) => {\n"
           "      try { addon.startThread((threadValue) => resolve(threadValue), 1234); }\n"
           "      catch (error) { reject(error); }\n"
           "      setTimeout(() => reject(new Error('threadsafe timeout')), 2000);\n"
           "    });\n"
           "    check('napi threadsafe function', value === 1234);\n"
           "  } catch (error) {\n"
           "    results.push('not ok - threadsafe function: ' + error.message);\n"
           "  } finally {\n"
           "    globalThis.__napiAsyncDone = true;\n"
           "  }\n"
           "})();\n",
           ADDON_PATH, ADDON_PATH);

  char directory[] = "/tmp/jsrt-napi-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path, source);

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
  check(!jsrt_module_is_builtin_loaded(context, "node:napi"),
        "napi starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "napi test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "napi test loop ran");
  JSValue asyncDone =
      jsrt_context_eval_value(context, "done.js", "__napiAsyncDone");
  check(JS_ToBool(ctx, asyncDone) == 1, "napi async checks completed");
  JS_FreeValue(ctx, asyncDone);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__napiResults");
  check(JS_IsArray(ctx, results), "napi results collected");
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
  printf("all napi tests passed\n");
  return 0;
}
