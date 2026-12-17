/*
 * node:http server tests: raw HTTP/1.1 requests over net sockets, request
 * parsing, bodies, chunked responses, keep-alive and malformed input.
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
    "globalThis.__httpResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const http = require('node:http');\n"
    "const net = require('node:net');\n"
    "check('exports', typeof http.createServer === 'function' && http.STATUS_CODES[200] === 'OK' && http.METHODS.indexOf('GET') !== -1);\n"
    "check('http helper methods', typeof http.ClientRequest.prototype.flushHeaders === 'function' && typeof http.ServerResponse.prototype.setHeaders === 'function');\n"
    "const chainProbe = http.createServer();\n"
    "check('interim methods chainable', chainProbe.setTimeout(1234) === chainProbe && typeof http.ServerResponse.prototype.writeContinue === 'function' && typeof http.ServerResponse.prototype.writeProcessing === 'function' && typeof http.ServerResponse.prototype.flushHeaders === 'function');\n"
    "const guardedResponse = new http.ServerResponse({ headers: {}, keepAlive: false });\n"
    "guardedResponse.socket = { write() { return true; } };\n"
    "const originalSetHeader = guardedResponse.setHeader.bind(guardedResponse);\n"
    "guardedResponse.setHeader = (name, value) => { if (guardedResponse.headersSent) return guardedResponse; return originalSetHeader(name, value); };\n"
    "guardedResponse.setHeader('content-type', 'text/plain');\n"
    "guardedResponse.writeHead(200);\n"
    "guardedResponse.flushHeaders();\n"
    "const wrappedResponse = new http.ServerResponse({ headers: {}, keepAlive: false });\n"
    "wrappedResponse.socket = { write() { return true; } };\n"
    "const originalWriteHead = wrappedResponse.writeHead.bind(wrappedResponse);\n"
    "wrappedResponse.writeHead = function(...args) { this.setHeader('x-wrapped', 'yes'); return originalWriteHead(...args); };\n"
    "wrappedResponse.flushHeaders();\n"
    "check('flushHeaders routes through writeHead', wrappedResponse.getHeader('x-wrapped') === 'yes');\n"
    "check('implicit headers before headersSent', guardedResponse.headersSent === true && guardedResponse.getHeader('transfer-encoding') === 'chunked' && guardedResponse.getHeader('connection') === 'close');\n"
    "check('response highWaterMark', guardedResponse.writableHighWaterMark >= 65536);\n"
    "let invalidName = null;\n"
    "try { new http.ServerResponse({ headers: {}, keepAlive: false }).setHeader('bad name', 'x'); } catch (error) { invalidName = error; }\n"
    "check('setHeader validation', invalidName !== null && invalidName.code === 'ERR_INVALID_HTTP_TOKEN');\n"
    "const implicitResponse = new http.ServerResponse({ headers: {}, keepAlive: false });\n"
    "implicitResponse.statusCode = 201;\n"
    "check('_implicitHeader', typeof implicitResponse._implicitHeader === 'function' && implicitResponse._implicitHeader() === implicitResponse && implicitResponse.statusCode === 201);\n"
    "check('socket assign/detach', typeof http.ServerResponse.prototype.assignSocket === 'function' && typeof http.ServerResponse.prototype.detachSocket === 'function');\n"
    "const socketRequest = http.request({ host: '127.0.0.1', port: 1, path: '/' });\n"
    "check('ClientRequest header helpers', socketRequest.hasHeader('host') === true && typeof socketRequest.getHeaders() === 'object' && socketRequest.getHeaderNames().indexOf('host') !== -1 && socketRequest.removeHeader('x-test') === socketRequest);\n"
    "check('ClientRequest socket helpers', socketRequest.setNoDelay(true) === socketRequest && socketRequest.setSocketKeepAlive(true, 1000) === socketRequest && socketRequest._noDelay === true && socketRequest._keepAlive === true);\n"
    "socketRequest.on('error', () => {});\n"
    "check('http globalAgent', http.globalAgent instanceof http.Agent && http.globalAgent.maxSockets === Infinity);\n"
    "const timeoutProbe = http.createServer();\n"
    "check('http server timeouts', timeoutProbe.requestTimeout === 300000 && timeoutProbe.headersTimeout === 60000 && timeoutProbe.keepAliveTimeout === 5000 && timeoutProbe.setTimeout(1234) === timeoutProbe && timeoutProbe.timeout === 1234);\n"
    "function parseResponses(buffer) {\n"
    "  const responses = [];\n"
    "  let offset = 0;\n"
    "  for (;;) {\n"
    "    const headerEnd = buffer.indexOf('\\r\\n\\r\\n', offset);\n"
    "    if (headerEnd === -1) { break; }\n"
    "    const headerText = buffer.subarray(offset, headerEnd).toString('latin1');\n"
    "    const lines = headerText.split('\\r\\n');\n"
    "    const statusMatch = /^HTTP\\/1\\.1 (\\d{3}) ?(.*)$/.exec(lines.shift());\n"
    "    if (statusMatch === null) { break; }\n"
    "    const headers = {};\n"
    "    for (const line of lines) {\n"
    "      const index = line.indexOf(':');\n"
    "      if (index <= 0) { continue; }\n"
    "      const name = line.slice(0, index).toLowerCase();\n"
    "      const value = line.slice(index + 1).trim();\n"
    "      if (headers[name] === undefined) { headers[name] = value; } else { headers[name] += ', ' + value; }\n"
    "    }\n"
    "    let position = headerEnd + 4;\n"
    "    let body = Buffer.alloc(0);\n"
    "    let complete = false;\n"
    "    if (headers['transfer-encoding'] === 'chunked') {\n"
    "      const chunks = [];\n"
    "      for (;;) {\n"
    "        const lineEnd = buffer.indexOf('\\r\\n', position);\n"
    "        if (lineEnd === -1) { break; }\n"
    "        const size = parseInt(buffer.subarray(position, lineEnd).toString(), 16);\n"
    "        position = lineEnd + 2;\n"
    "        if (size === 0) {\n"
    "          if (buffer.length < position + 2) { break; }\n"
    "          position += 2;\n"
    "          complete = true;\n"
    "          break;\n"
    "        }\n"
    "        if (buffer.length < position + size + 2) { break; }\n"
    "        chunks.push(buffer.subarray(position, position + size));\n"
    "        position += size + 2;\n"
    "      }\n"
    "      if (!complete) { break; }\n"
    "      body = Buffer.concat(chunks);\n"
    "    } else if (headers['content-length'] !== undefined) {\n"
    "      const length = Number(headers['content-length']);\n"
    "      if (buffer.length < position + length) { break; }\n"
    "      body = buffer.subarray(position, position + length);\n"
    "      position += length;\n"
    "    }\n"
    "    responses.push({ statusCode: Number(statusMatch[1]), statusMessage: statusMatch[2], headers, body });\n"
    "    offset = position;\n"
    "  }\n"
    "  return { responses, offset };\n"
    "}\n"
    "function rawRequest(port, payload, expected, options) {\n"
    "  options = options || {};\n"
    "  return new Promise((resolve, reject) => {\n"
    "    const socket = net.connect(port, '127.0.0.1');\n"
    "    let buffer = Buffer.alloc(0);\n"
    "    socket.on('connect', () => socket.write(payload));\n"
    "    socket.on('data', (chunk) => {\n"
    "      buffer = Buffer.concat([buffer, chunk]);\n"
    "      const parsed = parseResponses(buffer);\n"
    "      if (parsed.responses.length >= expected) {\n"
    "        if (options.keepOpen) { resolve({ socket, buffer, responses: parsed.responses }); }\n"
    "        else { socket.end(); resolve({ responses: parsed.responses }); }\n"
    "      }\n"
    "    });\n"
    "    socket.on('error', reject);\n"
    "    socket.setTimeout(3000, () => { socket.destroy(); reject(new Error('timeout')); });\n"
    "  });\n"
    "}\n"
    "const watchdog = setTimeout(() => { globalThis.__httpTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  const limitedServer = http.createServer((request, response) => response.end('pong'));\n"
    "  limitedServer.maxRequestsPerSocket = 1;\n"
    "  await new Promise((resolve, reject) => { limitedServer.once('error', reject); limitedServer.listen(0, '127.0.0.1', resolve); });\n"
    "  const limitedResult = await rawRequest(limitedServer.address().port, 'GET / HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: keep-alive\\r\\n\\r\\n', 1);\n"
    "  check('maxRequestsPerSocket', limitedResult.responses[0].headers['connection'] === 'close');\n"
    "  limitedServer.close();\n"
    "  const headerTimeoutServer = http.createServer((request, response) => response.end('ok'));\n"
    "  headerTimeoutServer.headersTimeout = 20;\n"
    "  await new Promise((resolve) => headerTimeoutServer.listen(0, '127.0.0.1', resolve));\n"
    "  const idleSocket = net.connect(headerTimeoutServer.address().port, '127.0.0.1');\n"
    "  const idleResponse = await new Promise((resolve, reject) => {\n"
    "    let text = '';\n"
    "    idleSocket.on('data', (chunk) => { text += chunk.toString(); if (text.indexOf('408') !== -1) resolve(text); });\n"
    "    idleSocket.on('error', reject);\n"
    "    setTimeout(() => reject(new Error('no 408')), 500);\n"
    "  });\n"
    "  check('headersTimeout', idleResponse.indexOf('408 Request Timeout') !== -1);\n"
    "  idleSocket.destroy();\n"
    "  headerTimeoutServer.close();\n"
    "  try {\n"
    "    const server = http.createServer((request, response) => {\n"
    "      if (request.url === '/echo') {\n"
    "        const chunks = [];\n"
    "        request.on('data', (chunk) => chunks.push(chunk));\n"
    "        request.on('end', () => {\n"
    "          response.setHeader('X-Method', request.method);\n"
    "          response.end(Buffer.concat(chunks));\n"
    "        });\n"
    "        return;\n"
    "      }\n"

    "      if (request.url === '/distinct') {\n"
    "        response.end(String(request.headersDistinct['x-dup'].length));\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/headers') {\n"
    "        response.appendHeader('X-Multi', 'a');\n"
    "        response.appendHeader('X-Multi', 'b');\n"
    "        response.setHeader('X-Single', 'one');\n"
    "        response.end(response.getHeader('X-Multi').join(',') + '|' + response.getRawHeaderNames().length);\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/rawheaders') {\n"
    "        response.writeHead(201, ['X-Raw', 'yes', 'X-Second', 'two']);\n"
    "        response.end('raw');\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/processing') {\n"
    "        response.writeProcessing();\n"
    "        response.end('processed');\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/continue') {\n"
    "        response.writeContinue();\n"
    "        response.end('continued');\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/early') {\n"
    "        response.writeEarlyHints({ link: '</style.css>; rel=preload; as=style' });\n"
    "        response.end('early done');\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/trailers') {\n"
    "        response.writeHead(200, { 'Trailer': 'X-Checksum' });\n"
    "        response.write('part');\n"
    "        response.addTrailers({ 'X-Checksum': 'abc' });\n"
    "        response.end();\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/conditional') {\n"
    "        response.setHeader('ETag', '\"abc\"');\n"
    "        response.statusCode = 304;\n"
    "        response.end();\n"
    "        response.statusCode = 200;\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/endnull') {\n"
    "        response.writeHead(200, { 'X-End-Null': 'yes' });\n"
    "        response.end(null);\n"
    "        return;\n"
    "      }\n"
    "      if (request.url === '/chunked') {\n"
    "        response.writeHead(200, { 'Content-Type': 'text/plain' });\n"
    "        response.write('a');\n"
    "        response.end('b');\n"
    "        return;\n"
    "      }\n"
    "      response.setHeader('Content-Type', 'text/plain');\n"
    "      response.end('hello');\n"
    "    });\n"
    "    await new Promise((resolve, reject) => { server.once('error', reject); server.listen(0, '127.0.0.1', resolve); });\n"
    "    const address = server.address();\n"
    "    check('server listening', address !== null && address.port > 0);\n"
    "    const initialHttpConnections = await new Promise((resolve, reject) => server.getConnections((error, count) => error ? reject(error) : resolve(count)));\n"
    "    check('http getConnections', initialHttpConnections === 0 && typeof server.closeAllConnections === 'function' && typeof server.closeIdleConnections === 'function');\n"
    "    const abortedRequestController = new AbortController();\n"
    "    abortedRequestController.abort();\n"
    "    const abortedRequestError = await new Promise((resolve) => {\n"
    "      const request = http.get({ hostname: '127.0.0.1', port: address.port, path: '/', signal: abortedRequestController.signal });\n"
    "      request.on('error', resolve);\n"
    "    });\n"
    "    check('http request signal', abortedRequestError.name === 'AbortError');\n"
    "\n"
    "    const nullEnd = await rawRequest(address.port, 'HEAD /endnull HTTP/1.1\\r\\nHost: test\\r\\nConnection: close\\r\\n\\r\\n', 1);\n"
    "    check('HEAD end(null)', nullEnd.responses[0].statusCode === 200 && nullEnd.responses[0].headers['x-end-null'] === 'yes' && nullEnd.responses[0].body.length === 0);\n"
    "    const conditional = await rawRequest(address.port, 'GET /conditional HTTP/1.1\\r\\nHost: test\\r\\nConnection: close\\r\\n\\r\\n', 1);\n"
    "    check('conditional GET status after end', conditional.responses[0].statusCode === 304 && conditional.responses[0].headers.etag === '\"abc\"' && conditional.responses[0].body.length === 0);\n"
    "    const getResponse = await rawRequest(address.port, 'GET / HTTP/1.1\\r\\nHost: test\\r\\nConnection: keep-alive\\r\\n\\r\\n', 1);\n"
    "    const first = getResponse.responses[0];\n"
    "    check('GET status line', first.statusCode === 200 && first.statusMessage === 'OK');\n"
    "    check('GET headers', first.headers['content-type'] === 'text/plain' && first.headers.date !== undefined && first.headers.connection === 'keep-alive');\n"
    "    check('GET body', first.body.toString() === 'hello');\n"
    "\n"
    "    const postResponse = await rawRequest(address.port, 'POST /echo HTTP/1.1\\r\\nHost: test\\r\\nContent-Length: 7\\r\\nConnection: close\\r\\n\\r\\npayload', 1);\n"
    "    const posted = postResponse.responses[0];\n"
    "    check('POST body echoed', posted.body.toString() === 'payload' && posted.headers['x-method'] === 'POST');\n"
    "\n"
    "    const chunkedResponse = await rawRequest(address.port, 'GET /chunked HTTP/1.1\\r\\nHost: test\\r\\nConnection: close\\r\\n\\r\\n', 1);\n"
    "    const chunked = chunkedResponse.responses[0];\n"
    "    check('chunked response', chunked.headers['transfer-encoding'] === 'chunked' && chunked.body.toString() === 'ab');\n"
    "    const trailerRaw = await new Promise((resolve, reject) => {\n"
    "      const socket = net.connect(address.port, '127.0.0.1');\n"
    "      let data = '';\n"
    "      socket.on('connect', () => socket.write('GET /trailers HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n'));\n"
    "      socket.on('data', (chunk) => { data += chunk; });\n"
    "      socket.on('end', () => resolve(data));\n"
    "      socket.on('close', () => resolve(data));\n"
    "      socket.on('error', reject);\n"
    "    });\n"
    "    check('server response trailers', trailerRaw.indexOf('X-Checksum: abc') !== -1 && trailerRaw.indexOf('part') !== -1);\n"

    "\n"
    "    const firstKeepAlive = await rawRequest(address.port, 'GET / HTTP/1.1\\r\\nHost: test\\r\\nConnection: keep-alive\\r\\n\\r\\n', 1, { keepOpen: true });\n"
    "    const second = await new Promise((resolve, reject) => {\n"
    "      let buffer = firstKeepAlive.buffer;\n"
    "      const socket = firstKeepAlive.socket;\n"
    "      socket.on('data', (chunk) => {\n"
    "        buffer = Buffer.concat([buffer, chunk]);\n"
    "        const parsed = parseResponses(buffer);\n"
    "        if (parsed.responses.length >= 2) { resolve(parsed.responses[1]); }\n"
    "      });\n"
    "      socket.on('error', reject);\n"
    "      socket.write('GET /chunked HTTP/1.1\\r\\nHost: test\\r\\nConnection: close\\r\\n\\r\\n');\n"
    "    });\n"
    "    check('keep-alive pipelined request', second.body.toString() === 'ab' && second.headers['transfer-encoding'] === 'chunked');\n"
    "    firstKeepAlive.socket.end();\n"
    "\n"
    "    const badResponse = await rawRequest(address.port, 'BOGUS / HTTP/1.1\\r\\n\\r\\n', 1);\n"
    "    check('malformed request gets 400', badResponse.responses[0].statusCode === 400);\n"
    "\n"
    "    const earlyRaw = await new Promise((resolve, reject) => {\n"
    "      const socket = net.connect(address.port, '127.0.0.1');\n"
    "      let data = '';\n"
    "      socket.on('connect', () => socket.write('GET /early HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n'));\n"
    "      socket.on('data', (chunk) => { data += chunk; });\n"
    "      socket.on('end', () => resolve(data));\n"
    "      socket.on('close', () => resolve(data));\n"
    "      socket.on('error', reject);\n"
    "    });\n"
    "    check('writeEarlyHints', earlyRaw.indexOf('103 Early Hints') !== -1 && earlyRaw.indexOf('link: </style.css>; rel=preload; as=style') !== -1 && earlyRaw.indexOf('early done') !== -1);\n"
    "    const continueRaw = await new Promise((resolve, reject) => {\n"
    "      const socket = net.connect(address.port, '127.0.0.1');\n"
    "      let data = '';\n"
    "      socket.on('connect', () => socket.write('GET /continue HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n'));\n"
    "      socket.on('data', (chunk) => { data += chunk; });\n"
    "      socket.on('end', () => resolve(data));\n"
    "      socket.on('close', () => resolve(data));\n"
    "      socket.on('error', reject);\n"
    "    });\n"
    "    check('writeContinue', continueRaw.indexOf('100 Continue') !== -1 && continueRaw.indexOf('continued') !== -1);\n"
    "    const processingResult = await rawRequest(address.port, 'GET /processing HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n', 2);\n"
    "    check('writeProcessing', processingResult.responses[0].statusCode === 102 && String(processingResult.responses[1].body).indexOf('processed') !== -1);\n"
    "    const rawHeadersResult = await rawRequest(address.port, 'GET /rawheaders HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n', 1);\n"
    "    check('writeHead array headers', rawHeadersResult.responses[0].statusCode === 201 && rawHeadersResult.responses[0].headers['x-raw'] === 'yes' && String(rawHeadersResult.responses[0].body) === 'raw');\n"
    "    const headersResult = await rawRequest(address.port, 'GET /headers HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: close\\r\\n\\r\\n', 1);\n"

    "    check('appendHeader', String(headersResult.responses[0].body) === 'a,b|2');\n"
    "    const distinctResult = await rawRequest(address.port, 'GET /distinct HTTP/1.1\\r\\nHost: localhost\\r\\nX-Dup: one\\r\\nX-Dup: two\\r\\nConnection: close\\r\\n\\r\\n', 1);\n"
    "    check('headersDistinct', String(distinctResult.responses[0].body) === '2');\n"
    "    await new Promise((resolve) => server.close(resolve));\n"
    "    check('server closed', server.listening === false);\n"
    "    const upgradeServer = http.createServer((request, response) => response.end('no'));\n"
    "    upgradeServer.on('upgrade', (request, socket, head) => {\n"
    "      socket.write('HTTP/1.1 101 Switching Protocols\\r\\nUpgrade: websocket\\r\\nConnection: Upgrade\\r\\n\\r\\n');\n"
    "      socket.on('data', (chunk) => socket.write('echo:' + chunk));\n"
    "    });\n"
    "    await new Promise((resolve, reject) => { upgradeServer.once('error', reject); upgradeServer.listen(0, '127.0.0.1', resolve); });\n"
    "    const upgradePort = upgradeServer.address().port;\n"
    "    const upgradeResult = await new Promise((resolve, reject) => {\n"
    "      const socket = net.connect(upgradePort, '127.0.0.1');\n"
    "      let data = '';\n"
    "      let sent = false;\n"
    "      const timer = setTimeout(() => { socket.destroy(); reject(new Error('upgrade timeout')); }, 3000);\n"
    "      socket.on('connect', () => socket.write('GET /ws HTTP/1.1\\r\\nHost: localhost\\r\\nConnection: Upgrade\\r\\nUpgrade: websocket\\r\\n\\r\\n'));\n"
    "      socket.on('data', (chunk) => {\n"
    "        data += chunk;\n"
    "        if (!sent && data.indexOf('101 Switching Protocols') !== -1) { sent = true; socket.write('ping'); }\n"
    "        if (data.indexOf('echo:ping') !== -1) { clearTimeout(timer); socket.destroy(); resolve(data); }\n"
    "      });\n"
    "      socket.on('error', reject);\n"
    "    });\n"
    "    check('http upgrade event', upgradeResult.indexOf('101 Switching Protocols') !== -1 && upgradeResult.indexOf('echo:ping') !== -1);\n"
    "    await new Promise((resolve) => upgradeServer.close(resolve));\n"
    "    check('no watchdog timeout', globalThis.__httpTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - http crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__httpDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-http-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:http"),
        "http starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "http test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:http"),
        "http loaded on demand");

  check(jsrt_context_run(context) == 0, "http test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__httpDone");
  check(JS_ToBool(ctx, done) == 1, "async http work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__httpResults");
  check(JS_IsArray(ctx, results), "http results collected");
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
  printf("all http tests passed\n");
  return 0;
}
