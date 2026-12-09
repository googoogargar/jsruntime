/*
 * node:domain tests: error routing, bind/intercept, emitters and active stack.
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
    "globalThis.__domainResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const domain = require('node:domain');\n"
    "const EventEmitter = require('node:events');\n"
    "check('module shape', typeof domain.create === 'function' && typeof domain.Domain === 'function' && domain.createDomain === domain.create);\n"
    "check('active initially', domain.active === null);\n"
    "const d = domain.create();\n"
    "check('create', d instanceof domain.Domain && typeof d.run === 'function');\n"
    "check('domain is an EventEmitter', d instanceof EventEmitter);\n"
    "let activeInside = false;\n"
    "const runResult = d.run(() => { activeInside = domain.active === d; return 42; });\n"
    "check('run returns the value', runResult === 42);\n"
    "check('active during run', activeInside === true);\n"
    "check('active after run', domain.active === null);\n"
    "let caught = null;\n"
    "d.on('error', (error) => { caught = error; });\n"
    "d.run(() => { throw new Error('boom'); });\n"
    "check('run routes errors to the domain', caught !== null && caught.message === 'boom');\n"
    "check('active cleared after routed error', domain.active === null);\n"
    "const bound = d.bind(() => { throw new Error('bound'); });\n"
    "let boundCaught = null;\n"
    "const d2 = domain.create();\n"
    "d2.on('error', (error) => { boundCaught = error; });\n"
    "d2.bind(() => { throw new Error('bound'); })();\n"
    "check('bind routes errors', boundCaught !== null && boundCaught.message === 'bound');\n"
    "let intercepted = null;\n"
    "const d3 = domain.create();\n"
    "d3.on('error', (error) => { intercepted = error; });\n"
    "d3.intercept(function () { throw new Error('intercepted'); })();\n"
    "check('intercept routes errors', intercepted !== null && intercepted.message === 'intercepted');\n"
    "let thrown = null;\n"
    "try { domain.create().run(() => { throw new Error('unhandled'); }); } catch (error) { thrown = error; }\n"
    "check('domain without error listener rethrows', thrown !== null && thrown.message === 'unhandled');\n"
    "check('active cleared after rethrow', domain.active === null);\n"
    "const outer = domain.create();\n"
    "const inner = domain.create();\n"
    "let nesting = [];\n"
    "outer.run(() => { nesting.push(domain.active === outer); inner.run(() => { nesting.push(domain.active === inner); }); nesting.push(domain.active === outer); });\n"
    "check('nested domains', nesting.join(',') === 'true,true,true' && domain.active === null);\n"
    "const emitter = new EventEmitter();\n"
    "const d4 = domain.create();\n"
    "let routed = null;\n"
    "d4.on('error', (error) => { routed = error; });\n"
    "d4.add(emitter);\n"
    "emitter.emit('error', new Error('routed'));\n"
    "check('add() routes emitter errors', routed !== null && routed.message === 'routed');\n"
    "d4.remove(emitter);\n"
    "let unhandled = null;\n"
    "try { emitter.emit('error', new Error('unhandled')); } catch (error) { unhandled = error; }\n"
    "check('remove() restores default error behaviour', unhandled !== null && unhandled.message === 'unhandled');\n"
    "d4.add(emitter);\n"
    "d4.dispose();\n"
    "let disposed = null;\n"
    "try { emitter.emit('error', new Error('disposed')); } catch (error) { disposed = error; }\n"
    "check('dispose() removes handlers', disposed !== null && disposed.message === 'disposed');\n";

int main(void) {
  char directory[] = "/tmp/jsrt-domain-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:domain"),
        "domain starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "domain test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__domainResults");
  check(JS_IsArray(ctx, results), "domain results collected");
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
  printf("all domain tests passed\n");
  return 0;
}
