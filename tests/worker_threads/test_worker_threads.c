/*
 * node:worker_threads tests: ShadowRealm pseudo workers, messaging, terminate,
 * worker errors, MessageChannel and SharedArrayBuffer/Atomics availability.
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
    "globalThis.__workerResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const workers = require('node:worker_threads');\n"
    "check('main thread flags', workers.isMainThread === true && workers.threadId === 0 && workers.parentPort === null);\n"
    "check('exports', typeof workers.Worker === 'function' && typeof workers.MessageChannel === 'function' && typeof workers.receiveMessageOnPort === 'function' && typeof workers.postMessageToThread === 'function');\n"
    "const untransferable = {};\n"
    "workers.markAsUntransferable(untransferable);\n"
    "check('isMarkedAsUntransferable', workers.isMarkedAsUntransferable(untransferable) === true && workers.isMarkedAsUntransferable({}) === false);\n"
    "const uncloneableObject = {};\n"
    "workers.markAsUncloneable(uncloneableObject);\n"
    "check('markAsUncloneable', typeof workers.markAsUncloneable === 'function');\n"
    "check('SharedArrayBuffer/Atomics available', typeof SharedArrayBuffer === 'function' && typeof Atomics === 'object');\n"
    "const shared = new SharedArrayBuffer(16);\n"
    "const view = new Int32Array(shared);\n"
    "Atomics.store(view, 0, 5);\n"
    "check('Atomics operations', Atomics.add(view, 0, 2) === 5 && Atomics.load(view, 0) === 7 && Atomics.compareExchange(view, 0, 7, 9) === 7 && Atomics.exchange(view, 0, 1) === 9 && view[0] === 1);\n"
    "check('Atomics.isLockFree', Atomics.isLockFree(4) === true);\n"
    "workers.setEnvironmentData('k', 'v');\n"
    "check('environment data', workers.getEnvironmentData('k') === 'v' && typeof workers.SHARE_ENV === 'symbol');\n"
    "const channel = new workers.MessageChannel();\n"
    "let channelValue = null;\n"
    "channel.port2.on('message', (value) => { channelValue = value; });\n"
    "channel.port2.start();\n"
    "channel.port1.postMessage('hello');\n"
    "const queuedPort = new workers.MessagePort();\n"
    "const peer = new workers.MessagePort();\n"
    "queuedPort._other = peer;\n"
    "peer._other = queuedPort;\n"
    "const watchdog = setTimeout(() => { globalThis.__workerTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const evalWorker = new workers.Worker('postMessage(6 * 7)', { eval: true });\n"
    "    const evalMessage = await new Promise((resolve) => evalWorker.on('message', resolve));\n"
    "    check('Worker eval', evalMessage === 42);\n"
    "    await evalWorker.terminate();\n"
    "    const requireEvalWorker = new workers.Worker(\"const { parentPort } = require('worker_threads'); parentPort.postMessage('required');\", { eval: true });\n"
    "    const requiredMessage = await new Promise((resolve) => requireEvalWorker.on('message', resolve));\n"
    "    check('Worker eval require', requiredMessage === 'required');\n"
    "    await requireEvalWorker.terminate();\n"
    "    const echoWorker = new workers.Worker(\"const { parentPort } = require('worker_threads'); parentPort.on('message', (event) => parentPort.postMessage('echo:' + event.data));\", { eval: true });\n"
    "    await new Promise((resolve) => echoWorker.once('online', resolve));\n"
    "    const echoReply = new Promise((resolve) => echoWorker.once('message', resolve));\n"
    "    echoWorker.postMessage('hello');\n"
    "    check('Worker postMessage', (await echoReply) === 'echo:hello');\n"
    "    await echoWorker.terminate();\n"
    "    check('MessageChannel delivery', channelValue === 'hello');\n"
    "    check('MessagePort helpers', typeof channel.port1.onmessage !== 'undefined' && typeof channel.port1[Symbol.dispose] === 'function');\n"
    "    const broadcastA = new workers.BroadcastChannel('room');\n"
    "    const broadcastB = new workers.BroadcastChannel('room');\n"
    "    let broadcastValue = null;\n"
    "    broadcastB.on('message', (value) => { broadcastValue = value; });\n"
    "    broadcastA.postMessage('broadcast');\n"
    "    await new Promise((resolve) => setTimeout(resolve, 10));\n"
    "    check('BroadcastChannel delivery', broadcastValue === 'broadcast');\n"
    "    broadcastA.close();\n"
    "    broadcastB.close();\n"
    "\n"
    "    const worker = new workers.Worker('worker.js', { workerData: { a: 7 } });\n"
    "    const messages = [];\n"
    "    worker.on('message', (value) => messages.push(value));\n"
    "    const online = new Promise((resolve) => worker.once('online', resolve));\n"
    "    await online;\n"
    "    check('worker online', true);\n"
    "    worker.postMessage('ping');\n"
    "    await new Promise((resolve) => setTimeout(resolve, 10));\n"
    "    check('worker startup message', messages.length >= 1 && messages[0].hello === 'startup' && messages[0].workerData === 7);\n"
    "    check('worker echo', messages.length >= 2 && messages[1] === 'echo:ping');\n"
    "    const exit = new Promise((resolve) => worker.once('exit', resolve));\n"
    "    await worker.terminate();\n"
    "    check('worker terminate', (await exit) === 0);\n"
    "\n"
    "    const bad = new workers.Worker('bad.js');\n"
    "    const badError = new Promise((resolve) => bad.once('error', resolve));\n"
    "    const badExit = new Promise((resolve) => bad.once('exit', resolve));\n"
    "    const error = await badError;\n"
    "    check('worker error surfaces', error !== null && String(error.message).indexOf('worker boom') !== -1);\n"
    "    check('worker error exit code', (await badExit) === 1);\n"
    "\n"
    "    const portA = new workers.MessagePort();\n"
    "    const portB = new workers.MessagePort();\n"
    "    portA._other = portB;\n"
    "    portB._other = portA;\n"
    "    portB.postMessage('queued');\n"
    "    const received = workers.receiveMessageOnPort(portA);\n"
    "    check('receiveMessageOnPort', received !== undefined && received.message === 'queued');\n"
    "\n"
    "    check('no watchdog timeout', globalThis.__workerTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - worker_threads crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__workerDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-worker-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path, main_source);
  char worker_path[4096];
  snprintf(worker_path, sizeof(worker_path), "%s/worker.js", directory);
  write_file(worker_path,
             "globalThis.received = [];\n"
             "onmessage = function (event) {\n"
             "  received.push(event.data);\n"
             "  postMessage('echo:' + event.data);\n"
             "};\n"
             "postMessage({ hello: 'startup', workerData: workerData && workerData.a });\n");
  char bad_path[4096];
  snprintf(bad_path, sizeof(bad_path), "%s/bad.js", directory);
  write_file(bad_path, "throw new Error('worker boom');\n");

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
  check(!jsrt_module_is_builtin_loaded(context, "node:worker_threads"),
        "worker_threads starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "worker_threads test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:worker_threads"),
        "worker_threads loaded on demand");

  check(jsrt_context_run(context) == 0, "worker_threads test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__workerDone");
  check(JS_ToBool(ctx, done) == 1, "async worker work completed");
  JS_FreeValue(ctx, done);

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__workerResults");
  check(JS_IsArray(ctx, results), "worker results collected");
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
  printf("all worker_threads tests passed\n");
  return 0;
}
