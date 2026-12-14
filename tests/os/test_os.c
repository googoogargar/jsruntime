/*
 * node:os tests: platform primitives, memory/CPU data and constants.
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
    "globalThis.__osResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const os = require('node:os');\n"
    "check('EOL', os.EOL === '\\n');\n"
    "check('devNull', os.devNull === '/dev/null');\n"
    "check('platform', os.platform() === 'linux' || os.platform() === 'android');\n"
    "check('arch', typeof os.arch() === 'string' && os.arch().length > 0);\n"
    "check('type', os.type() === 'Linux');\n"
    "check('release/version/machine', typeof os.release() === 'string' && os.release().length > 0 && typeof os.version() === 'string' && typeof os.machine() === 'string');\n"
    "check('hostname', typeof os.hostname() === 'string' && os.hostname().length > 0);\n"
    "check('homedir', os.homedir().charCodeAt(0) === 47);\n"
    "check('tmpdir', typeof os.tmpdir() === 'string' && os.tmpdir().length > 0);\n"
    "const previousTmpdir = process.env.TMPDIR;\n"
    "process.env.TMPDIR = '/tmp/os-tmpdir-check';\n"
    "check('tmpdir env override', os.tmpdir() === '/tmp/os-tmpdir-check');\n"
    "if (previousTmpdir === undefined) { delete process.env.TMPDIR; } else { process.env.TMPDIR = previousTmpdir; }\n"
    "const total = os.totalmem();\n"
    "const free = os.freemem();\n"
    "check('totalmem', typeof total === 'number' && total > 0);\n"
    "check('freemem', typeof free === 'number' && free > 0 && free <= total);\n"
    "check('uptime', typeof os.uptime() === 'number' && os.uptime() > 0);\n"
    "const load = os.loadavg();\n"
    "check('loadavg', Array.isArray(load) && load.length === 3 && load.every((value) => typeof value === 'number'));\n"
    "const cpus = os.cpus();\n"
    "check('cpus', Array.isArray(cpus) && cpus.length >= 1);\n"
    "check('cpu entry', cpus[0] && typeof cpus[0].model === 'string' && typeof cpus[0].speed === 'number' && cpus[0].times && typeof cpus[0].times.user === 'number');\n"
    "check('availableParallelism', Number.isInteger(os.availableParallelism()) && os.availableParallelism() >= 1);\n"
    "check('endianness', os.endianness() === 'LE' || os.endianness() === 'BE');\n"
    "const user = os.userInfo();\n"
    "check('userInfo', typeof user.uid === 'number' && typeof user.gid === 'number' && typeof user.username === 'string' && typeof user.shell === 'string');\n"
    "check('networkInterfaces', typeof os.networkInterfaces() === 'object' && os.networkInterfaces() !== null);\n"
    "const interfaces = os.networkInterfaces();\n"
    "const hasCidr = Object.keys(interfaces).some((name) => interfaces[name].some((entry) => typeof entry.cidr === 'string' && entry.cidr.indexOf('/') !== -1));\n"
    "check('networkInterfaces cidr', hasCidr === true && Object.keys(interfaces).every((name) => interfaces[name].every((entry) => typeof entry.cidr !== 'string' || entry.cidr.indexOf('/') !== -1)));\n"
    "check('signals constants', os.constants.signals.SIGTERM === 15 && os.constants.signals.SIGINT === 2);\n"
    "check('errno constants', os.constants.errno.ENOENT === 2 && os.constants.errno.EACCES === 13 && os.constants.errno.ETIMEDOUT === 110 && os.constants.errno.EAI_AGAIN === -3 && os.constants.errno.EAI_NONAME === -2 && os.constants.errno.EAI_SYSTEM === -11);\n"
    "check('priority constants', os.constants.priority.PRIORITY_LOW === 19 && os.constants.priority.PRIORITY_HIGHEST === -20);\n"
    "const currentPriority = os.getPriority();\n"
    "check('getPriority', typeof currentPriority === 'number');\n"
    "os.setPriority(currentPriority);\n"
    "check('setPriority', os.getPriority() === currentPriority);\n"
    "check('dlopen constants', os.constants.dlopen.RTLD_LAZY === 1 && os.constants.dlopen.RTLD_NOW === 2);\n";

int main(void) {
  char directory[] = "/tmp/jsrt-os-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:os"), "os starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "os test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:os"), "os loaded on demand");

  JSValue results = jsrt_context_eval_value(context, "results.js", "__osResults");
  check(JS_IsArray(ctx, results), "os results collected");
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
  printf("all os tests passed\n");
  return 0;
}
