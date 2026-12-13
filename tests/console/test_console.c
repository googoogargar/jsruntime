/*
 * node:console tests: formatting, streams, counters, groups and the global.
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
    "globalThis.__consoleResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const exported = require('node:console');\n"
    "const Console = exported.Console;\n"
    "check('console module export', typeof exported.log === 'function' && typeof Console === 'function');\n"
    "function makeStream() { return { data: '', write(chunk) { this.data += String(chunk); return true; } }; }\n"
    "const out = makeStream();\n"
    "const err = makeStream();\n"
    "const c = new Console(out, err);\n"
    "c.log('hello', 42);\n"
    "check('log formatting', out.data === 'hello 42\\n');\n"
    "c.info('info');\n"
    "check('info writes to stdout', out.data.endsWith('info\\n'));\n"
    "const beforeDebug = out.data;\n"
    "c.debug({ a: 1 });\n"
    "check('debug inspects values', out.data.slice(beforeDebug.length) === '{ a: 1 }\\n');\n"
    "c.warn('warn');\n"
    "c.error('bad', 'value');\n"
    "check('warn/error write to stderr', err.data === 'warn\\nbad value\\n');\n"
    "c.count();\n"
    "c.count();\n"
    "check('count', out.data.endsWith('default: 1\\ndefault: 2\\n'));\n"
    "c.countReset();\n"
    "c.count();\n"
    "check('countReset', out.data.endsWith('default: 1\\n'));\n"
    "const beforeAssert = err.data;\n"
    "c.assert(false, 'boom');\n"
    "check('assert failure', err.data.slice(beforeAssert.length) === 'Assertion failed: boom\\n');\n"
    "const beforeAssertOk = err.data;\n"
    "c.assert(true);\n"
    "check('assert success is silent', err.data === beforeAssertOk);\n"
    "const beforeDir = out.data;\n"
    "c.dir({ a: 1 });\n"
    "check('dir', out.data.slice(beforeDir.length) === '{ a: 1 }\\n');\n"
    "c.group('group');\n"
    "c.log('inside');\n"
    "check('group indentation', out.data.endsWith('group\\n  inside\\n'));\n"
    "c.groupEnd();\n"
    "check('diagnostics methods', typeof c.timeStamp === 'function' && typeof c.profile === 'function' && typeof c.profileEnd === 'function' && typeof c.dirxml === 'function');\n"
    "const beforeClear = out.data;\n"
    "c.clear();\n"
    "const tableOut = makeStream();\n"
    "const tableConsole = new Console(tableOut, tableOut);\n"
    "tableConsole.table([{ a: 1, b: 'x' }, { a: 2, b: 'y' }]);\n"
    "check('console.table', tableOut.data.indexOf('(index)') !== -1 && tableOut.data.indexOf('b') !== -1 && tableOut.data.indexOf('x') !== -1);\n"
    "check('console.clear', out.data.slice(beforeClear.length) === '\\u001b[2J\\u001b[H');\n"
    "c.timeStamp('label');\n"
    "c.profile('p');\n"
    "c.profileEnd('p');\n"
    "c.dirxml('xml');\n"
    "c.log('after');\n"
    "check('groupEnd', out.data.endsWith('after\\n'));\n"
    "const beforeTrace = err.data;\n"
    "c.trace('where');\n"
    "check('trace', err.data.slice(beforeTrace.length).indexOf('Trace: where') !== -1);\n"
    "check('global console exists', typeof console === 'object' && typeof console.log === 'function');\n"
    "check('global console is the module export', console === exported);\n"
    "check('global console has Console', console.Console === Console);\n";

int main(void) {
  char directory[] = "/tmp/jsrt-console-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:console"),
        "console starts unloaded (lazy global)");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "console test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "console test loop ran");

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__consoleResults");
  check(JS_IsArray(ctx, results), "console results collected");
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
  printf("all console tests passed\n");
  return 0;
}
