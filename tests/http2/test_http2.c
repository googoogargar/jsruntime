/*
 * node:http2 h2c server test: the runtime serves an HTTP/2 request and the
 * system curl (HTTP/2 prior knowledge) verifies the response.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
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
    "const http2 = require('node:http2');\n"
    "const fs = require('node:fs');\n"
    "const results = [];\n"
    "globalThis.__h2Results = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const server = http2.createServer((request, response) => {\n"
    "  let body = '';\n"
    "  request.on('data', (chunk) => { body += chunk; });\n"
    "  request.on('end', () => {\n"
    "    check('http2 stream session', request.stream.session instanceof http2.Http2Session && request.stream.session.type === 'server');\n"
    "    request.stream.session.setLocalWindowSize(32768);\n"
    "    check('http2 server session window', request.stream.session.state.localWindowSize === 32768);\n"
    "    response.setHeader('x-method', request.method || 'GET');\n"
    "    response.end('http2 hello ' + (request.url || '/') + body);\n"
    "  });\n"
    "});\n"
    "server.on('error', (error) => results.push('not ok - http2 server error: ' + error.message));\n"
    "server.listen(0, '127.0.0.1', () => {\n"
    "  check('http2 server listening', server.address() !== null && server.address().port > 0);\n"
    "  check('http2 stream close API', typeof http2.Http2Stream.prototype.close === 'function' && typeof http2.ClientHttp2Stream.prototype.close === 'function');\n"
    "  const sessionProbe = new http2.ClientHttp2Session('http://127.0.0.1');\n"
    "  check('http2 session state', typeof sessionProbe.settings === 'object' && typeof sessionProbe.remoteSettings === 'object' && typeof sessionProbe.state.localWindowSize === 'number');\n"
    "  sessionProbe.setLocalWindowSize(32768);\n"
    "  check('http2 session window', sessionProbe.state.localWindowSize === 32768);\n"
    "  sessionProbe.ping(Buffer.alloc(8, 1), (error, duration, payload) => {\n"
    "    check('http2 ping', error === null && duration === 0 && payload[0] === 1);\n"
    "  });\n"
    "  const probeStream = new http2.ClientHttp2Stream(sessionProbe, { ':method': 'GET' });\n"
    "  check('http2 stream state', probeStream.sentHeaders === null && probeStream.sentTrailers === null && probeStream.rstCode === 0 && probeStream.aborted === false);\n"
    "  probeStream.destroy();\n"
    "  sessionProbe.destroy();\n"
    "  (async () => {\n"
    "    const h2Connections = await new Promise((resolve, reject) => server.getConnections((error, count) => error ? reject(error) : resolve(count)));\n"
    "    check('http2 getConnections', h2Connections === 0 && typeof server.closeAllConnections === 'function' && typeof server.closeIdleConnections === 'function');\n"
    "  })();\n"
    "  fs.writeFileSync('port.txt', String(server.address().port));\n"
    "  setTimeout(() => { server.close(); globalThis.__h2Done = true; }, 1500);\n"
    "});\n";

static void *curl_worker(void *arg) {
  (void)arg;
  char port[16] = {0};
  for (int attempt = 0; attempt < 250; attempt++) {
    FILE *file = fopen("port.txt", "rb");
    if (file != NULL) {
      if (fgets(port, sizeof(port), file) != NULL) {
        fclose(file);
        break;
      }
      fclose(file);
    }
    usleep(20000);
  }
  if (port[0] == '\0') {
    return NULL;
  }
  char command[512];
  snprintf(command, sizeof(command),
           "curl -sS --http2-prior-knowledge --max-time 5 "
           "'http://127.0.0.1:%s/' -o out.txt 2> curl.err",
           port);
  if (system(command) != 0) {
    /* failure is reported through the missing response file */
  }
  return NULL;
}

int main(void) {
  char directory[] = "/tmp/jsrt-http2-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:http2"),
        "http2 starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "http2 test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }

  pthread_t curl_thread;
  pthread_create(&curl_thread, NULL, curl_worker, NULL);
  check(jsrt_context_run(context) == 0, "http2 test loop ran");
  pthread_join(curl_thread, NULL);

  JSValue done = jsrt_context_eval_value(context, "done.js", "__h2Done");
  check(JS_ToBool(ctx, done) == 1, "http2 server lifecycle completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__h2Results");
  check(JS_IsArray(ctx, results), "http2 results collected");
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

  char body[4096] = {0};
  FILE *response = fopen("out.txt", "rb");
  if (response != NULL) {
    size_t read = fread(body, 1, sizeof(body) - 1, response);
    body[read] = '\0';
    fclose(response);
  }
  check(strstr(body, "http2 hello /") != NULL, "HTTP/2 GET response body");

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
  printf("all http2 tests passed\n");
  return 0;
}
