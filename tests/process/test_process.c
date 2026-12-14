/*
 * node:process tests: platform data, env, cwd, hrtime, nextTick ordering,
 * synchronous stdout/stderr and process exit semantics.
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

static void print_results(jsrt_context_t *context, const char *expression) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue results = jsrt_context_eval_value(context, "results.js", expression);
  if (!JS_IsArray(ctx, results)) {
    check(false, "process results collected");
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

static const char *const main_source =
    "const results = [];\n"
    "globalThis.__processResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const processModule = require('node:process');\n"
    "const path = require('node:path');\n"
    "check('global process exists', typeof process === 'object' && process !== null);\n"
    "check('require(node:process) returns the global', processModule === process);\n"
    "check('platform', process.platform === 'linux' || process.platform === 'android');\n"
    "check('arch', typeof process.arch === 'string' && process.arch.length > 0);\n"
    "check('pid', typeof process.pid === 'number' && process.pid > 0);\n"
    "check('cwd matches process.cwd()', process.cwd() === path.resolve('.'));\n"
    "const originalCwd = process.cwd();\n"
    "process.chdir('/tmp');\n"
    "check('process.chdir', process.cwd() === '/tmp');\n"
    "process.chdir(originalCwd);\n"
    "check('env object', typeof process.env === 'object' && process.env !== null && typeof process.env.PATH === 'string');\n"
    "check('version', /^v[0-9]+\\.[0-9]+\\.[0-9]+/.test(process.version));\n"
    "check('versions', typeof process.versions.jsruntime === 'string' && process.versions.node.split('.')[0] === '22');\n"
    "let capturedWarning = null;\n"
    "process.once('warning', (warning) => { capturedWarning = warning; });\n"
    "process.emitWarning('deprecated thing', { type: 'DeprecationWarning', code: 'DEP0001' });\n"
    "check('emitWarning', capturedWarning !== null && capturedWarning.name === 'DeprecationWarning' && capturedWarning.code === 'DEP0001');\n"
    "check('process.features', process.features.ipv6 === true && process.features.typescript === 'strip');\n"
    "check('argv', Array.isArray(process.argv) && process.argv.length >= 1);\n"
    "const t0 = process.hrtime();\n"
    "check('hrtime array', Array.isArray(t0) && t0.length === 2 && typeof t0[0] === 'number' && typeof t0[1] === 'number');\n"
    "const t1 = process.hrtime(t0);\n"
    "check('hrtime diff', Array.isArray(t1) && t1.length === 2 && t1[0] >= 0 && t1[1] >= 0);\n"
    "check('hrtime bigint', typeof process.hrtime.bigint() === 'bigint');\n"
    "check('uptime', typeof process.uptime() === 'number' && process.uptime() >= 0);\n"
    "check('stdout write', process.stdout.write('') === true);\n"
    "check('stderr write', process.stderr.write('') === true);\n"
    "check('stdout is not a TTY', process.stdout.isTTY === false);\n"
    "const order = [];\n"
    "process.nextTick((a, b) => order.push('tick:' + a + b), 1, 2);\n"
    "setTimeout(() => {\n"
    "  order.push('timer');\n"
    "  check('nextTick args and ordering', order.join(',') === 'tick:12,timer');\n"
    "}, 1);\n"
    "const stdinChunks = [];\n"
    "const stdinEnd = new Promise((resolve) => process.stdin.on('end', resolve));\n"
    "process.stdin.on('data', (chunk) => stdinChunks.push(chunk));\n"
    "let signalSeen = false;\n"
    "process.on('SIGUSR1', () => { signalSeen = true; });\n"
    "process.kill(process.pid, 'SIGUSR1');\n"
    "setTimeout(async () => {\n"
    "  await stdinEnd;\n"
    "  check('process.stdin epoll', Buffer.concat(stdinChunks).toString() === 'hello stdin\\n');\n"
    "  check('process signal self-pipe', signalSeen === true);\n"
    "  globalThis.__processAsyncDone = true;\n"
    "}, 10);\n"
    "const fsModule = require('node:fs');\n"
    "fsModule.writeFileSync('.env', 'JSRT_ENV_TEST=loaded\\n#comment\\nexport JSRT_ENV_EXPORT=\"yes\"\\n');\n"
    "process.loadEnvFile();\n"
    "const memoryUsage = process.memoryUsage();\n"
    "check('process.memoryUsage', memoryUsage.rss > 0 && memoryUsage.heapTotal > 0 && memoryUsage.heapUsed > 0 && memoryUsage.heapUsed <= memoryUsage.heapTotal);\n"
    "check('process.memoryUsage.rss', process.memoryUsage.rss() > 0);\n"
    "check('process uid/gid', process.getuid() >= 0 && process.geteuid() >= 0 && process.getgid() >= 0 && process.getegid() >= 0);\n"
    "const processMask = process.umask();\n"
    "check('process.umask', typeof processMask === 'number' && process.umask(processMask) === processMask);\n"
    "check('process active resources', Array.isArray(process.getActiveResourcesInfo()) && Array.isArray(process._getActiveHandles()) && Array.isArray(process._getActiveRequests()));\n"
    "check('process.getBuiltinModule', typeof process.getBuiltinModule('node:fs').readFileSync === 'function' && process.getBuiltinModule('not-a-builtin') === undefined);\n"
    "check('process.versions', process.versions.node === '22.0.0' && typeof process.versions.modules === 'string' && typeof process.versions.napi === 'string');\n"
    "check('report content', Array.isArray(process.report.getReport().javascriptStack) && typeof process.report.getReport().networkInterfaces === 'object');\n"
    "check('uncaught capture', typeof process.setUncaughtExceptionCaptureCallback === 'function' && process.hasUncaughtExceptionCaptureCallback() === false && process.setUncaughtExceptionCaptureCallback(() => {}) === undefined && process.hasUncaughtExceptionCaptureCallback() === true && process.setUncaughtExceptionCaptureCallback(null) === undefined && process.hasUncaughtExceptionCaptureCallback() === false);\n"
    "check('source map toggle', typeof process.setSourceMapsEnabled === 'function' && process.setSourceMapsEnabled(true) === undefined && process.setSourceMapsEnabled(false) === undefined);\n"
    "check('process ppid/argv0', typeof process.ppid === 'number' && process.argv0 === process.execPath);\n"
    "check('process metadata', Array.isArray(process.execArgv) && typeof process.title === 'string' && process.release.name === 'node' && process.features.inspector === false && process.features.require_module === true && process.allowedNodeEnvironmentFlags instanceof Set);\n"
    "const diagnosticReport = process.report.getReport();\n"
    "check('process.report', diagnosticReport.reportVersion === 3 && diagnosticReport.header.processId === process.pid && typeof process.report.writeReport === 'function');\n"
    "check('process.availableMemory', process.availableMemory() >= 0);\n"
    "check('process.constrainedMemory', process.constrainedMemory() === 0);\n"
    "const cpuUsage = process.cpuUsage();\n"
    "check('process.cpuUsage', cpuUsage.user >= 0 && cpuUsage.system >= 0);\n"
    "const cpuDelta = process.cpuUsage(cpuUsage);\n"
    "check('process.cpuUsage delta', cpuDelta.user >= 0 && cpuDelta.system >= 0);\n"
    "const resourceUsage = process.resourceUsage();\n"
    "check('process.resourceUsage', typeof resourceUsage.maxRSS === 'number' && resourceUsage.maxRSS > 0 && typeof resourceUsage.minorPageFault === 'number' && typeof resourceUsage.voluntaryContextSwitches === 'number');\n"
    "check('process.loadEnvFile', process.env.JSRT_ENV_TEST === 'loaded' && process.env.JSRT_ENV_EXPORT === 'yes');\n"
    "let exitCode = null;\n"
    "process.on('exit', (code) => { exitCode = code; });\n"
    "globalThis.__processExitListener = () => exitCode;\n";

int main(void) {
  char directory[] = "/tmp/jsrt-process-XXXXXX";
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

  int input_pipe[2];
  if (pipe(input_pipe) == 0) {
    const char *input = "hello stdin\n";
    ssize_t ignored = write(input_pipe[1], input, strlen(input));
    (void)ignored;
    close(input_pipe[1]);
    dup2(input_pipe[0], 0);
    close(input_pipe[0]);
  }

  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(!jsrt_context_exit_requested(context), "no exit requested initially");

  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "process test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(jsrt_context_js(context), exports);
  }
  check(jsrt_context_run(context) == 0, "process test loop ran");
  JSValue asyncDone =
      jsrt_context_eval_value(context, "done.js", "__processAsyncDone");
  check(JS_ToBool(jsrt_context_js(context), asyncDone) == 1,
        "stdin/signal async checks completed");
  JS_FreeValue(jsrt_context_js(context), asyncDone);
  print_results(context, "__processResults");

  /* process.exit(): emits 'exit', stores the code and stops the loop. */
  jsrt_context_t *exit_context = jsrt_context_new();
  check(exit_context != NULL, "exit test context created");
  if (exit_context != NULL) {
    check(jsrt_context_eval(exit_context, "exit.js",
                            "globalThis.__exitEvent = null;\n"
                            "process.on('exit', (code) => { __exitEvent = code; });\n"
                            "process.exit(7);\n") == 0,
          "process.exit() executed");
    check(jsrt_context_run(exit_context) == 0, "loop stopped by process.exit");
    check(jsrt_context_exit_requested(exit_context), "context records the exit request");
    check(jsrt_context_exit_code(exit_context) == 7, "exit code is 7");
    JSValue event =
        jsrt_context_eval_value(exit_context, "exit-code.js", "__exitEvent");
    int32_t event_code = -1;
    if (JS_IsNumber(event)) {
      JS_ToInt32(jsrt_context_js(exit_context), &event_code, event);
    }
    check(event_code == 7, "exit event delivered with the exit code");
    JS_FreeValue(jsrt_context_js(exit_context), event);
    jsrt_context_free(exit_context);
  }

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
  printf("all process tests passed\n");
  return 0;
}
