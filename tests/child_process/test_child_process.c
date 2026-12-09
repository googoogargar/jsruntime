/*
 * node:child_process host-side checks: API shape and JNI-required behaviour.
 * Real process spawning is covered by the JVM smoke test.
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
    "globalThis.__childProcessResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const childProcess = require('node:child_process');\n"
    "check('exports', typeof childProcess.spawn === 'function' && typeof childProcess.exec === 'function' && typeof childProcess.execFile === 'function' && typeof childProcess.ChildProcess === 'function');\n"
    "let forkResult = null;\n"
    "let forkError = null;\n"
    "try { forkResult = childProcess.fork('x.js'); } catch (error) { forkError = error; }\n"
    "check('fork approximates spawn', (forkResult !== null && forkResult.constructor.name === 'ChildProcess') || (forkError !== null && forkError.code === 'ERR_JNI_UNAVAILABLE'));\n"
    "const watchdog = setTimeout(() => { globalThis.__childProcessTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const child = childProcess.spawn('echo', ['hello']);\n"
    "    check('spawn returns a ChildProcess', child instanceof childProcess.ChildProcess);\n"
    "    const spawnError = await new Promise((resolve) => child.once('error', resolve));\n"
    "    check('spawn requires JNI', spawnError !== null && spawnError.code === 'ERR_JNI_UNAVAILABLE');\n"
    "  } catch (error) {\n"
    "    results.push('not ok - child_process crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__childProcessDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-child-process-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:child_process"),
        "child_process starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "child_process test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "child_process test loop ran");
  JSValue done =
      jsrt_context_eval_value(context, "done.js", "__childProcessDone");
  check(JS_ToBool(ctx, done) == 1, "async child_process checks completed");
  JS_FreeValue(ctx, done);

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__childProcessResults");
  check(JS_IsArray(ctx, results), "child_process results collected");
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
  printf("all child_process host tests passed\n");
  return 0;
}
