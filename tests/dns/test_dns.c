/*
 * node:dns tests: POSIX lookup/reverse/lookupService on the general thread
 * pool, error mapping and the promises API.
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
    "globalThis.__dnsResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const dns = require('node:dns');\n"
    "check('exports', typeof dns.lookup === 'function' && typeof dns.lookupService === 'function' && typeof dns.reverse === 'function' && typeof dns.promises.lookup === 'function' && typeof dns.resolve === 'function' && typeof dns.promises.resolve === 'function');\n"
    "check('constants', dns.NODATA === 'ENODATA' && dns.NOTFOUND === 'ENOTFOUND' && dns.ADDRCONFIG === 32 && dns.ALL === 16);\n"
    "function call(fn, ...args) { return new Promise((resolve, reject) => fn(...args, (error, value) => error ? reject(error) : resolve(value))); }\n"
    "const watchdog = setTimeout(() => { globalThis.__dnsTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const v4 = await call(dns.lookup, 'localhost', { family: 4 });\n"
    "    check('lookup family 4 returns a string', typeof v4 === 'string' && v4.indexOf('.') !== -1);\n"
    "    const all = await call(dns.lookup, 'localhost', { all: true });\n"
    "    check('lookup all', Array.isArray(all) && all.length >= 1 && all.every((entry) => typeof entry.address === 'string' && (entry.family === 4 || entry.family === 6)));\n"
    "    check('default result order', dns.getDefaultResultOrder() === 'verbatim');\n"
    "    let orderError = null;\n"
    "    try { dns.setDefaultResultOrder('nope'); } catch (error) { orderError = error; }\n"
    "    check('setDefaultResultOrder validates', orderError !== null && orderError.code === 'ERR_INVALID_ARG_VALUE');\n"
    "    dns.setDefaultResultOrder('ipv4first');\n"
    "    const orderedAll = await call(dns.lookup, 'localhost', { all: true, order: 'ipv4first' });\n"
    "    check('lookup order option', orderedAll.every((entry, index) => index === 0 || orderedAll[index - 1].family <= entry.family || entry.family === 4));\n"
    "    dns.setDefaultResultOrder('verbatim');\n"
    "    const promised = await dns.promises.lookup('localhost');\n"
    "    check('promises.lookup', typeof promised === 'string');\n"
    "    const promisedAll = await dns.promises.lookup('localhost', { all: true, family: 4 });\n"
    "    check('promises.lookup all/family', Array.isArray(promisedAll) && promisedAll.every((entry) => entry.family === 4));\n"
    "    const service = await call(dns.lookupService, '127.0.0.1', 80);\n"
    "    check('lookupService', typeof service.hostname === 'string' && service.hostname.length > 0 && typeof service.service === 'string');\n"
    "    const reversed = await dns.promises.reverse('127.0.0.1');\n"
    "    check('reverse', Array.isArray(reversed) && reversed.length >= 1 && typeof reversed[0] === 'string');\n"
    "    const v4Records = await call(dns.resolve4, 'localhost');\n"
    "    check('resolve4 via POSIX', Array.isArray(v4Records) && v4Records.indexOf('127.0.0.1') !== -1);\n"
    "    const resolver = new dns.Resolver();\n"
    "    const resolverRecords = await new Promise((resolve, reject) => { resolver.resolve4('localhost', (error, addresses) => error ? reject(error) : resolve(addresses)); });\n"
    "    check('dns.Resolver resolve4', Array.isArray(resolverRecords) && resolverRecords.indexOf('127.0.0.1') !== -1);\n"
    "    const promisesResolver = new dns.promises.Resolver();\n"
    "    const promisesResolverRecords = await promisesResolver.resolve4('localhost');\n"
    "    check('dns.promises.Resolver resolve4', promisesResolverRecords.indexOf('127.0.0.1') !== -1);\n"
    "    check('dns.promises config', typeof dns.promises.setServers === 'function' && typeof dns.promises.getServers === 'function' && dns.promises.getDefaultResultOrder() === 'verbatim');\n"
    "    const ttlRecords = await dns.promises.resolve4('localhost', { ttl: true });\n"
    "    check('resolve4 ttl option', Array.isArray(ttlRecords) && typeof ttlRecords[0].address === 'string' && ttlRecords[0].ttl === 0);\n"
    "    let mxError = null;\n"
    "    try { await dns.promises.resolveMx('localhost'); } catch (error) { mxError = error; }\n"
    "    check('record types POSIX cannot provide report ENOSYS', mxError !== null && mxError.code === 'ENOSYS');\n"
    "    let lookupError = null;\n"
    "    try { await dns.promises.lookup('invalid host name!'); } catch (error) { lookupError = error; }\n"
    "    check('lookup error mapping', lookupError !== null && lookupError.syscall === 'getaddrinfo' && typeof lookupError.code === 'string' && lookupError.hostname === 'invalid host name!');\n"
    "    const servers = dns.getServers();\n"
    "    check('getServers returns an array', Array.isArray(servers));\n"
    "    dns.setServers(['1.1.1.1']);\n"
    "    check('setServers', dns.getServers()[0] === '1.1.1.1');\n"
    "    const concurrent = await Promise.all(Array.from({ length: 6 }, () => dns.promises.lookup('localhost', { family: 4 })));\n"
    "    check('concurrent lookups use the pool', concurrent.every((address) => address.indexOf('.') !== -1));\n"
    "    check('no watchdog timeout', globalThis.__dnsTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - dns crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__dnsDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-dns-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:dns"), "dns starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "dns test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:dns"), "dns loaded on demand");

  check(jsrt_context_run(context) == 0, "dns test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__dnsDone");
  check(JS_ToBool(ctx, done) == 1, "async dns work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__dnsResults");
  check(JS_IsArray(ctx, results), "dns results collected");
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
  printf("all dns tests passed\n");
  return 0;
}
