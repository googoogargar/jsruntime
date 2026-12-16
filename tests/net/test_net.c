/*
 * node:net tests: TCP server/client, echo round trips, concurrency,
 * half-close, connection refused and address helpers.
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
    "globalThis.__netResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const net = require('node:net');\n"
    "check('BlockList.addRule', (() => { const b = new net.BlockList(); b.addRule('127.0.0.1'); b.addRule('10.0.0.0/8'); return b.check('127.0.0.1') && b.check('10.1.2.3'); })());\n"
    "check('exports', typeof net.createServer === 'function' && typeof net.connect === 'function' && typeof net.Socket === 'function' && typeof net.isIP === 'function');\n"
    "check('net destroySoon', typeof net.Socket.prototype.destroySoon === 'function');\n"
    "const refServer = net.createServer();\n"
    "check('Server ref/unref', refServer.ref() === refServer && refServer.unref() === refServer);\n"
    "check('isIP helpers', net.isIP('127.0.0.1') === 4 && net.isIP('::1') === 6 && net.isIP('nope') === 0 && net.isIPv4('10.0.0.1') === true && net.isIPv6('::1') === true);\n"
    "function once(emitter, event) { return new Promise((resolve) => emitter.once(event, (...args) => resolve(args))); }\n"
    "const watchdog = setTimeout(() => { globalThis.__netTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const server = net.createServer((socket) => {\n"
    "      socket.on('data', (chunk) => socket.write(chunk));\n"
    "      socket.on('error', () => {});\n"
    "    });\n"
    "    await new Promise((resolve, reject) => {\n"
    "      server.once('error', reject);\n"
    "      server.listen(0, '127.0.0.1', resolve);\n"
    "    });\n"
    "    const address = server.address();\n"
    "    check('server listening', server.listening === true && address !== null && address.port > 0 && address.address === '127.0.0.1');\n"
    "    const initialConnections = await new Promise((resolve, reject) => server.getConnections((error, count) => error ? reject(error) : resolve(count)));\n"
    "    check('getConnections', initialConnections === 0 && typeof server.closeAllConnections === 'function' && typeof server.closeIdleConnections === 'function');\n"
    "    const connectAbort = new AbortController();\n"
    "    connectAbort.abort();\n"
    "    const connectAbortError = await new Promise((resolve) => {\n"
    "      const abortedSocket = net.connect({ port: address.port, host: '127.0.0.1', signal: connectAbort.signal });\n"
    "      abortedSocket.on('error', resolve);\n"
    "      abortedSocket.on('connect', () => resolve(new Error('unexpected connect')));\n"
    "    });\n"
    "    check('net connect signal', connectAbortError.name === 'AbortError');\n"
    "\n"
    "    const asyncHooks = require('node:async_hooks');\n"
    "    const netHookTypes = new Map();\n"
    "    const netHookEvents = [];\n"
    "    const netHook = asyncHooks.createHook({\n"
    "      init(id, type) { netHookTypes.set(id, type); if (type === 'TCPWRAP' || type === 'TCPSERVERWRAP') netHookEvents.push('init:' + type); },\n"
    "      before(id) { if (netHookTypes.get(id) === 'TCPWRAP') netHookEvents.push('before'); },\n"
    "      after(id) { if (netHookTypes.get(id) === 'TCPWRAP') netHookEvents.push('after'); },\n"
    "      destroy(id) { if (netHookTypes.get(id) === 'TCPWRAP') { netHookEvents.push('destroy'); netHookTypes.delete(id); } },\n"
    "    });\n"
    "    netHook.enable();\n"
    "    const client = net.connect(address.port, '127.0.0.1');\n"
    "    await once(client, 'connect');\n"
    "    check('client connected', client.remoteAddress === '127.0.0.1' && client.remotePort === address.port && client.localPort > 0);\n"
    "    check('readyState open', client.readyState === 'open' && client.pending === false);\n"
    "    const echoed = new Promise((resolve) => {\n"
    "      let received = '';\n"
    "      client.on('data', (chunk) => { received += chunk.toString(); if (received === 'hello') { resolve(received); } });\n"
    "    });\n"
    "    client.write('hello');\n"
    "    check('echo round trip', (await echoed) === 'hello');\n"
    "    check('socket byte counters', client.bytesWritten >= 5 && client.bytesRead >= 5);\n"
    "    check('setNoDelay chains', client.setNoDelay(true) === client);\n"
    "    const closed = once(client, 'close');\n"
    "    client.end();\n"
    "    await closed;\n"
    "    check('socket closes after half-close', client.destroyed === true && client.readyState === 'closed');\n"
    "    const resetClient = net.connect(address.port, '127.0.0.1');\n"
    "    await once(resetClient, 'connect');\n"
    "    const resetClosed = once(resetClient, 'close');\n"
    "    check('resetAndDestroy chains', resetClient.resetAndDestroy() === resetClient);\n"
    "    await resetClosed;\n"
    "    check('resetAndDestroy destroys', resetClient.destroyed === true);\n"
    "    netHook.disable();\n"
    "    const limitedServer = net.createServer((socket) => { socket.on('error', () => {}); });\n"
    "    await new Promise((resolve, reject) => { limitedServer.once('error', reject); limitedServer.listen(0, '127.0.0.1', resolve); });\n"
    "    limitedServer.maxConnections = 1;\n"
    "    const limitedFirst = net.connect(limitedServer.address().port, '127.0.0.1');\n"
    "    await once(limitedFirst, 'connect');\n"
    "    const limitedSecond = net.connect(limitedServer.address().port, '127.0.0.1');\n"
    "    const limitedSecondClosed = new Promise((resolve) => {\n"
    "      limitedSecond.once('close', () => resolve(true));\n"
    "      limitedSecond.once('error', () => resolve(true));\n"
    "    });\n"
    "    const limitedClosed = await Promise.race([limitedSecondClosed, new Promise((resolve) => setTimeout(() => resolve(false), 1500))]);\n"
    "    check('server maxConnections', limitedClosed === true);\n"
    "    limitedFirst.destroy();\n"
    "    limitedSecond.destroy();\n"
    "    limitedServer.close();\n"
    "    check('net async hooks', netHookEvents.indexOf('init:TCPWRAP') !== -1 && netHookEvents.indexOf('before') !== -1 && netHookEvents.indexOf('after') !== -1 && netHookEvents.indexOf('destroy') !== -1);\n"
    "\n"
    "    const clients = [];\n"
    "    for (let i = 0; i < 3; i++) {\n"
    "      const connection = net.connect(address.port, '127.0.0.1');\n"
    "      clients.push(connection);\n"
    "    }\n"
    "    await Promise.all(clients.map((connection) => once(connection, 'connect')));\n"
    "    const echoes = await Promise.all(clients.map((connection, index) => new Promise((resolve) => {\n"
    "      const payload = 'client-' + index;\n"
    "      const collect = (chunk) => { if (chunk.toString() === payload) { resolve(payload); } };\n"
    "      connection.on('data', collect);\n"
    "      connection.write(payload);\n"
    "    })));\n"
    "    check('concurrent echo', echoes.join(',') === 'client-0,client-1,client-2');\n"
    "    await Promise.all(clients.map((connection) => {\n"
    "      const closedPromise = once(connection, 'close');\n"
    "      connection.end();\n"
    "      return closedPromise;\n"
    "    }));\n"
    "    check('server accepted all clients', server.connections >= 4);\n"
    "    const blockList = new net.BlockList();\n"

    "    blockList.addAddress('1.2.3.4');\n"
    "    blockList.addSubnet('10.0.0.0', 8);\n"
    "    blockList.addRange('192.168.0.1', '192.168.0.10');\n"
    "    blockList.addAddress('2001:db8::1');\n"
    "    blockList.addSubnet('2001:db8:1::', 48);\n"
    "    check('BlockList addresses', blockList.check('1.2.3.4') === true && blockList.check('1.2.3.5') === false);\n"
    "    check('BlockList subnets', blockList.check('10.20.30.40') === true && blockList.check('11.0.0.1') === false);\n"
    "    check('BlockList ranges', blockList.check('192.168.0.5') === true && blockList.check('192.168.0.11') === false);\n"
    "    check('BlockList ipv6', blockList.check('2001:db8::1') === true && blockList.check('2001:db8::2') === false && blockList.check('2001:db8:1::5') === true);\n"
    "    check('BlockList rules', blockList.rules.length === 5);\n"
    "\n"
    "    const localhostSocket = net.connect(address.port, 'localhost');\n"
    "    const localhostResult = await new Promise((resolve) => {\n"
    "      localhostSocket.on('error', (error) => resolve({ error: error.message }));\n"
    "      localhostSocket.on('connect', () => { localhostSocket.write('ping'); });\n"
    "      localhostSocket.on('data', (chunk) => resolve({ data: chunk.toString() }));\n"
    "    });\n"
    "    check('localhost IPv4 fallback', localhostResult.data === 'ping');\n"
    "    localhostSocket.destroy();\n"
    "    const refused = net.connect(address.port + 1, '127.0.0.1');\n"
    "    const refusedError = await new Promise((resolve) => { refused.on('error', resolve); refused.on('connect', () => resolve(null)); });\n"
    "    check('connection refused error', refusedError !== null && refusedError.code === 'ECONNREFUSED');\n"
    "    refused.destroy();\n"
    "\n"
    "    await new Promise((resolve) => server.close(resolve));\n"
    "    check('server closed', server.listening === false);\n"
    "    check('no watchdog timeout', globalThis.__netTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - net crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__netDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-net-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:net"), "net starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "net test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:net"), "net loaded on demand");

  check(jsrt_context_run(context) == 0, "net test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__netDone");
  check(JS_ToBool(ctx, done) == 1, "async net work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__netResults");
  check(JS_IsArray(ctx, results), "net results collected");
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
  printf("all net tests passed\n");
  return 0;
}
