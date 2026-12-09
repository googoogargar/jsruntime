/*
 * Temporal forwarding (@js-temporal/polyfill bundle), plus the bundled acorn
 * and minimatch extensions.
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
    "globalThis.__temporalResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const { Temporal } = require('node:temporal');\n"
    "check('Temporal module', typeof Temporal === 'object' && typeof Temporal.PlainDate === 'function');\n"
    "check('PlainDate add', Temporal.PlainDate.from('2020-01-31').add({ months: 1 }).toString() === '2020-02-29');\n"
    "check('PlainDate dayOfWeek', Temporal.PlainDate.from('2021-03-14').dayOfWeek === 7);\n"
    "check('PlainTime', Temporal.PlainTime.from('12:34:56').toString() === '12:34:56');\n"
    "check('PlainDateTime add', Temporal.PlainDateTime.from('2020-01-01T12:00').add({ hours: 13 }).toString() === '2020-01-02T01:00:00');\n"
    "check('Instant epoch', Temporal.Instant.fromEpochMilliseconds(0).epochMilliseconds === 0);\n"
    "check('Duration total', Temporal.Duration.from({ minutes: 90 }).total({ unit: 'hour' }) === 1.5);\n"
    "const acorn = require('acorn');\n"
    "const ast = acorn.parse('const a = 1;', { ecmaVersion: 2022 });\n"
    "check('acorn parser', ast.type === 'Program' && ast.body.length === 1);\n"
    "const minimatch = require('minimatch');\n"
    "check('minimatch matcher', minimatch.minimatch('foo.js', '*.js') === true && minimatch.minimatch('foo.ts', '*.js') === false);\n"
    "check('global Temporal', typeof globalThis.Temporal === 'object' && globalThis.Temporal === Temporal);\n";

int main(void) {
  char directory[] = "/tmp/jsrt-temporal-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:temporal"),
        "temporal starts unloaded");
  check(!jsrt_module_is_builtin_loaded(context, "node:acorn"),
        "acorn bundle starts unloaded");
  check(!jsrt_module_is_builtin_loaded(context, "node:minimatch"),
        "minimatch bundle starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "temporal test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:temporal"),
        "temporal loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:acorn"),
        "acorn bundle loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:minimatch"),
        "minimatch bundle loaded on demand");

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__temporalResults");
  check(JS_IsArray(ctx, results), "temporal results collected");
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
  check(jsrt_context_run(context) == 0, "loop runs cleanly");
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
  printf("all temporal/npm bundle tests passed\n");
  return 0;
}
