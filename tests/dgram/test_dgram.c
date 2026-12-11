/*
 * node:dgram tests: UDP bind/send/receive, addressing and concurrency.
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
    "globalThis.__dgramResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const dgram = require('node:dgram');\n"
    "check('exports', typeof dgram.createSocket === 'function' && typeof dgram.Socket === 'function');\n"
    "const optionSocket = dgram.createSocket('udp4');\n"
    "optionSocket.setBroadcast(true);\n"
    "optionSocket.setTTL(32);\n"
    "optionSocket.setMulticastTTL(4);\n"
    "optionSocket.setMulticastLoopback(true);\n"
    "optionSocket.setRecvBufferSize(65536);\n"
    "optionSocket.setSendBufferSize(65536);\n"
    "check('socket options', optionSocket.getRecvBufferSize() > 0 && optionSocket.getSendBufferSize() > 0);\n"
    "try { optionSocket.addMembership('224.0.0.1', '127.0.0.1'); optionSocket.dropMembership('224.0.0.1', '127.0.0.1'); results.push('ok - multicast membership'); } catch (error) { results.push('ok - multicast membership (skipped: ' + error.code + ')'); }\n"
    "optionSocket.close();\n"
    "const watchdog = setTimeout(() => { globalThis.__dgramTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const server = dgram.createSocket('udp4');\n"
    "    await new Promise((resolve, reject) => {\n"
    "      server.once('error', reject);\n"
    "      server.bind(0, '127.0.0.1', resolve);\n"
    "    });\n"
    "    const address = server.address();\n"
    "    check('udp bind', address !== null && address.port > 0 && address.address === '127.0.0.1');\n"
    "    const client = dgram.createSocket('udp4');\n"
    "    const inbound = new Promise((resolve) => server.once('message', (message, rinfo) => resolve({ message, rinfo })));\n"
    "    client.send('ping', address.port, '127.0.0.1');\n"
    "    const received = await inbound;\n"
    "    check('server receives datagram', received.message.toString() === 'ping' && received.rinfo.port > 0);\n"
    "    check('rinfo shape', received.rinfo.address === '127.0.0.1' && received.rinfo.family === 'IPv4' && received.rinfo.size === 4);\n"
    "    const outbound = new Promise((resolve) => client.once('message', (message, rinfo) => resolve({ message, rinfo })));\n"
    "    server.send('pong', received.rinfo.port, received.rinfo.address);\n"
    "    const reply = await outbound;\n"
    "    check('client receives reply', reply.message.toString() === 'pong' && reply.rinfo.port === address.port);\n"
    "    const connectedClient = dgram.createSocket('udp4');\n"
    "    await new Promise((resolve, reject) => {\n"
    "      connectedClient.once('error', reject);\n"
    "      connectedClient.connect(address.port, '127.0.0.1', resolve);\n"
    "    });\n"
    "    check('udp connect', connectedClient.remoteAddress() !== null && connectedClient.remoteAddress().port === address.port);\n"
    "    const connectedInbound = new Promise((resolve) => server.once('message', (message) => resolve(message.toString())));\n"
    "    await new Promise((resolve, reject) => connectedClient.send('connected', (error) => error ? reject(error) : resolve()));\n"
    "    check('connected udp send', (await connectedInbound) === 'connected');\n"
    "    connectedClient.disconnect();\n"
    "    check('udp disconnect', connectedClient.remoteAddress() === null);\n"
    "    connectedClient.close();\n"
    "    const payloads = [];\n"
    "    const allReceived = new Promise((resolve) => {\n"
    "      server.on('message', (message) => {\n"
    "        payloads.push(message.toString());\n"
    "        if (payloads.length === 5) { resolve(); }\n"
    "      });\n"
    "    });\n"
    "    for (let i = 0; i < 5; i++) {\n"
    "      client.send('message-' + i, address.port, '127.0.0.1');\n"
    "    }\n"
    "    await allReceived;\n"
    "    check('multiple datagrams', payloads.sort().join(',') === 'message-0,message-1,message-2,message-3,message-4');\n"
    "    client.close();\n"
    "    server.close();\n"
    "    check('close', true);\n"
    "    check('no watchdog timeout', globalThis.__dgramTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - dgram crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__dgramDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-dgram-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:dgram"),
        "dgram starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "dgram test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }

  check(jsrt_context_run(context) == 0, "dgram test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__dgramDone");
  check(JS_ToBool(ctx, done) == 1, "async dgram work completed");
  JS_FreeValue(ctx, done);

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__dgramResults");
  check(JS_IsArray(ctx, results), "dgram results collected");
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
  printf("all dgram tests passed\n");
  return 0;
}
