/*
 * node:async_hooks / node:async_context tests (AsyncResource, hooks,
 * AsyncLocalStorage).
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
    "globalThis.__asyncResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const asyncHooks = require('node:async_hooks');\n"
    "const asyncContext = require('node:async_context');\n"
    "check('exports', typeof asyncHooks.createHook === 'function' && typeof asyncHooks.AsyncResource === 'function' && typeof asyncHooks.AsyncLocalStorage === 'function');\n"
    "check('async_context forwards AsyncLocalStorage', asyncContext.AsyncLocalStorage === asyncHooks.AsyncLocalStorage);\n"
    "const storage = new asyncHooks.AsyncLocalStorage();\n"
    "const seen = [];\n"
    "storage.run('outer', () => {\n"
    "  seen.push(storage.getStore());\n"
    "  storage.run('inner', () => seen.push(storage.getStore()));\n"
    "  seen.push(storage.getStore());\n"
    "});\n"
    "check('AsyncLocalStorage nesting', seen.join(',') === 'outer,inner,outer' && storage.getStore() === undefined);\n"
    "storage.enterWith('entered');\n"
    "check('AsyncLocalStorage enterWith', storage.getStore() === 'entered');\n"
    "storage.disable();\n"
    "check('AsyncLocalStorage disable', storage.getStore() === undefined);\n"
    "const events = [];\n"
    "const hook = asyncHooks.createHook({\n"
    "  init(id, type) { events.push('init:' + type); },\n"
    "  before() { events.push('before'); },\n"
    "  after() { events.push('after'); },\n"
    "  destroy() { events.push('destroy'); },\n"
    "});\n"
    "hook.enable();\n"
    "const resource = new asyncHooks.AsyncResource('TEST');\n"
    "let scopedId = null;\n"
    "resource.runInAsyncScope(() => { scopedId = asyncHooks.executionAsyncId(); });\n"
    "resource.emitDestroy();\n"
    "hook.disable();\n"
    "check('hook events', events.indexOf('init:TEST') !== -1 && events.indexOf('before') !== -1 && events.indexOf('after') !== -1 && events.indexOf('destroy') !== -1);\n"
    "check('AsyncResource async id', scopedId === resource.asyncId && resource.asyncId > 1);\n"
    "check('execution ids', typeof asyncHooks.executionAsyncId() === 'number' && typeof asyncHooks.triggerAsyncId() === 'number');\n"
    "const bound = resource.bind(() => asyncHooks.executionAsyncId());\n"
    "check('AsyncResource.bind', bound() === resource.asyncId);\n"
    "const fsHookTypes = new Map();\n"
    "const fsHookEvents = [];\n"
    "const fsHook = asyncHooks.createHook({\n"
    "  init(id, type) { fsHookTypes.set(id, type); if (type === 'FSREQ') fsHookEvents.push('init'); },\n"
    "  before(id) { if (fsHookTypes.get(id) === 'FSREQ') fsHookEvents.push('before'); },\n"
    "  after(id) { if (fsHookTypes.get(id) === 'FSREQ') fsHookEvents.push('after'); },\n"
    "  destroy(id) { if (fsHookTypes.get(id) === 'FSREQ') { fsHookEvents.push('destroy'); fsHookTypes.delete(id); } },\n"
    "});\n"
    "fsHook.enable();\n"
    "let fsStatSucceeded = false;\n"
    "require('node:fs').stat('.', (error) => { fsStatSucceeded = error === null || error === undefined; });\n"
    "setTimeout(() => {\n"
    "  fsHook.disable();\n"
    "  check('fs async hooks', fsStatSucceeded && fsHookEvents.indexOf('init') !== -1 && fsHookEvents.indexOf('before') !== -1 && fsHookEvents.indexOf('after') !== -1 && fsHookEvents.indexOf('destroy') !== -1);\n"
    "}, 0);\n"
    "(async () => {\n"
    "  const promiseEvents = [];\n"
    "  const promiseResolved = [];\n"
    "  const promiseIds = new Set();\n"
    "  const promisePhases = [];\n"
    "  const promiseHook = asyncHooks.createHook({\n"
    "    init(id, type, trigger, resource) { if (type === 'PROMISE') { promiseEvents.push(resource); promiseIds.add(id); } },\n"
    "    promiseResolve(id) { promiseResolved.push(id); },\n"
    "    before(id) { if (promiseIds.has(id)) promisePhases.push('before'); },\n"
    "    after(id) { if (promiseIds.has(id)) promisePhases.push('after'); },\n"
    "  });\n"
    "  promiseHook.enable();\n"
    "  await Promise.resolve(1).then((value) => value + 1);\n"
    "  await new Promise((resolve) => setTimeout(resolve, 1));\n"
    "  promiseHook.disable();\n"
    "  check('promise async hooks', promiseEvents.length > 0 && promiseEvents.every((entry) => entry instanceof Promise));\n"
    "  check('promise resolve hooks', promiseResolved.length > 0);\n"
    "  check('executionAsyncResource shape', typeof asyncHooks.executionAsyncResource() === 'object' && typeof asyncHooks.triggerAsyncId() === 'number');\n"
    "  check('promise before/after hooks', promisePhases.indexOf('before') !== -1 && promisePhases.indexOf('after') !== -1);\n"
    "  const alsAwait = new asyncHooks.AsyncLocalStorage();\n"
    "  const awaitedStore = await alsAwait.run('stored', async () => {\n"
    "    await new Promise((resolve) => setTimeout(resolve, 1));\n"
    "    return alsAwait.getStore();\n"
    "  });\n"
    "  check('ALS across await', awaitedStore === 'stored');\n"
    "  const bindStorage = new asyncHooks.AsyncLocalStorage();\n"
    "  const boundFn = bindStorage.run('bound', () => asyncHooks.AsyncLocalStorage.bind(() => bindStorage.getStore()));\n"
    "  check('AsyncLocalStorage.bind', boundFn() === 'bound' && bindStorage.getStore() === undefined);\n"
    "  const snapshotFn = bindStorage.run('snap', () => asyncHooks.AsyncLocalStorage.snapshot());\n"
    "  check('AsyncLocalStorage.snapshot', snapshotFn(() => bindStorage.getStore()) === 'snap');\n"
    "})();\n"
    "const dnsHookTypes = new Map();\n"
    "const dnsHookEvents = [];\n"
    "const dnsHook = asyncHooks.createHook({\n"
    "  init(id, type) { dnsHookTypes.set(id, type); if (type === 'DNSREQ') dnsHookEvents.push('init'); },\n"
    "  before(id) { if (dnsHookTypes.get(id) === 'DNSREQ') dnsHookEvents.push('before'); },\n"
    "  after(id) { if (dnsHookTypes.get(id) === 'DNSREQ') dnsHookEvents.push('after'); },\n"
    "  destroy(id) { if (dnsHookTypes.get(id) === 'DNSREQ') { dnsHookEvents.push('destroy'); dnsHookTypes.delete(id); } },\n"
    "});\n"
    "dnsHook.enable();\n"
    "let dnsSucceeded = false;\n"
    "require('node:dns').lookup('localhost', (error) => {\n"
    "  dnsSucceeded = error === null || error === undefined;\n"
    "  setTimeout(() => {\n"
    "    dnsHook.disable();\n"
    "    check('dns async hooks', dnsSucceeded && dnsHookEvents.indexOf('init') !== -1 && dnsHookEvents.indexOf('before') !== -1 && dnsHookEvents.indexOf('after') !== -1 && dnsHookEvents.indexOf('destroy') !== -1);\n"
    "  }, 0);\n"
    "});\n"
    "const timerEvents = [];\n"
    "const timerHook = asyncHooks.createHook({\n"
    "  init(id, type) { if (type === 'Timeout' || type === 'TickObject') timerEvents.push('init:' + type); },\n"
    "  before() { timerEvents.push('before'); },\n"
    "  after() { timerEvents.push('after'); },\n"
    "  destroy() { timerEvents.push('destroy'); },\n"
    "});\n"
    "timerHook.enable();\n"
    "const timerStorage = new asyncHooks.AsyncLocalStorage();\n"
    "let timerStore = null;\n"
    "timerStorage.run('timer-store', () => {\n"
    "  setTimeout(() => { timerStore = timerStorage.getStore(); }, 1);\n"
    "});\n"
    "process.nextTick(() => {});\n"
    "setTimeout(() => {\n"
    "  timerHook.disable();\n"
    "  check('timer async id events', timerEvents.indexOf('init:Timeout') !== -1 && timerEvents.indexOf('init:TickObject') !== -1 && timerEvents.indexOf('before') !== -1 && timerEvents.indexOf('after') !== -1 && timerEvents.indexOf('destroy') !== -1);\n"
    "  check('ALS timer propagation', timerStore === 'timer-store');\n"
    "  globalThis.__asyncAsyncDone = true;\n"
    "}, 20);\n";

int main(void) {
  char directory[] = "/tmp/jsrt-async-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:async_hooks"),
        "async_hooks starts unloaded");
  check(!jsrt_module_is_builtin_loaded(context, "node:async_context"),
        "async_context starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "async test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "async test loop ran");
  JSValue asyncDone =
      jsrt_context_eval_value(context, "done.js", "__asyncAsyncDone");
  check(JS_ToBool(ctx, asyncDone) == 1, "async timer/ALS checks completed");
  JS_FreeValue(ctx, asyncDone);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__asyncResults");
  check(JS_IsArray(ctx, results), "async results collected");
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
  printf("all async_hooks tests passed\n");
  return 0;
}
