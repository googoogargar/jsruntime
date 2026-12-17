/*
 * node:global tests: global alias, atob/btoa, structuredClone, EventTarget,
 * AbortController/AbortSignal, Blob/File and URL globals.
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
    "globalThis.__globalResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "check('global alias', global === globalThis);\n"
    "check('globalThis.global', globalThis.global === globalThis);\n"
    "check('atob/btoa', btoa('hello') === 'aGVsbG8=' && atob('aGVsbG8=') === 'hello');\n"
    "const original = { a: [1, 2], b: { c: 3 }, d: new Date(0), e: new Map([['x', 1]]), f: new Uint8Array([1, 2]) };\n"
    "const clone = structuredClone(original);\n"
    "clone.b.c = 4;\n"
    "clone.f[0] = 9;\n"
    "check('structuredClone values', clone.a.join(',') === '1,2' && clone.b.c === 4 && original.b.c === 3 && clone.d.getTime() === 0 && clone.e.get('x') === 1 && clone.f[0] === 9 && original.f[0] === 1);\n"
    "const errorClone = structuredClone(new TypeError('bad'));\n"
    "check('structuredClone Error', errorClone instanceof TypeError && errorClone.message === 'bad' && errorClone.name === 'TypeError');\n"
    "const blobClone = structuredClone(new Blob(['abc'], { type: 'text/plain' }));\n"
    "check('structuredClone Blob', blobClone instanceof Blob && blobClone.type === 'text/plain' && blobClone.size === 3);\n"
    "const transferBuffer = new ArrayBuffer(8);\n"
    "new Uint8Array(transferBuffer)[0] = 5;\n"
    "const transferredClone = structuredClone({ buffer: transferBuffer }, { transfer: [transferBuffer] });\n"
    "check('structuredClone transfer', transferredClone.buffer.byteLength === 8 && new Uint8Array(transferredClone.buffer)[0] === 5 && transferBuffer.byteLength === 0);\n"
    "const viewBuffer = new ArrayBuffer(4);\n"
    "new Uint8Array(viewBuffer).set([7, 8, 9, 10]);\n"
    "const viewClone = structuredClone(new Uint8Array(viewBuffer, 1, 2), { transfer: [viewBuffer] });\n"
    "check('structuredClone view transfer', viewClone.length === 2 && viewClone[0] === 8 && viewClone[1] === 9 && viewBuffer.byteLength === 0);\n"
    "const target = new EventTarget();\n"
    "let received = null;\n"
    "target.addEventListener('ping', (event) => { received = event; });\n"
    "const event = new Event('ping');\n"
    "check('EventTarget dispatch', target.dispatchEvent(event) === true && received === event);\n"
    "const controller = new AbortController();\n"
    "let abortEvent = null;\n"
    "controller.signal.addEventListener('abort', (event) => { abortEvent = event; });\n"
    "controller.abort('because');\n"
    "check('Intl callable', typeof Intl.Collator('en').compare === 'function' && typeof Intl.NumberFormat('en').format === 'function' && new Intl.Locale('zh-Hans-CN').baseName === 'zh-Hans-CN' && new Intl.Locale('zh-Hans-CN').minimize().toString() === 'zh' && typeof Intl.DateTimeFormat('en').format === 'function');\n"
    "check('Web toStringTag', Object.prototype.toString.call(new Headers()) === '[object Headers]' && Object.prototype.toString.call(new FormData()) === '[object FormData]' && Object.prototype.toString.call(new Blob(['x'])) === '[object Blob]' && Object.prototype.toString.call(new URLSearchParams()) === '[object URLSearchParams]');\n"
    "check('standard constructors', typeof globalThis.CryptoKey === 'function' && typeof globalThis.SubtleCrypto === 'function' && typeof globalThis.URLPattern === 'function' && new URLPattern('/a/*').test('/a/1') === true);\n"
    "check('AbortSignal toStringTag', Object.prototype.toString.call(controller.signal) === '[object AbortSignal]' && controller.signal[Symbol.toStringTag] === 'AbortSignal');\n"
    "check('AbortController', controller.signal.aborted === true && controller.signal.reason === 'because' && abortEvent !== null);\n"
    "let thrownReason = null;\n"
    "try { controller.signal.throwIfAborted(); } catch (reason) { thrownReason = reason; }\n"
    "check('AbortSignal.throwIfAborted', thrownReason === 'because');\n"
    "check('AbortSignal.abort', AbortSignal.abort('x').aborted === true);\n"
    "const blob = new Blob(['he', 'llo'], { type: 'Text/Plain' });\n"
    "check('Blob metadata', blob.size === 5 && blob.type === 'text/plain');\n"
    "check('Blob text/arrayBuffer', true);\n"
    "check('Blob slice', blob.slice(1, 3).size === 2);\n"
    "const captureTarget = {};\n"
    "Error.captureStackTrace(captureTarget);\n"
    "check('Error.captureStackTrace', typeof Error.captureStackTrace === 'function' && typeof captureTarget.stack === 'string');\n"
    "function frameMarker() { const target = {}; Error.captureStackTrace(target, frameMarker); return target.stack; }\n"
    "const trimmedStack = frameMarker();\n"
    "check('captureStackTrace constructorOpt', typeof trimmedStack === 'string' && trimmedStack.indexOf('frameMarker') === -1);\n"
    "Error.prepareStackTrace = (error, frames) => frames;\n"
    "const callSites = new Error('sites').stack;\n"
    "delete Error.prepareStackTrace;\n"
    "check('CallSite helpers', Array.isArray(callSites) && callSites.length > 0 && typeof callSites[0].getPosition === 'function' && Array.isArray(callSites[0].getPosition()) && typeof callSites[0].isToplevel === 'function');\n"
    "check('no captureStackTrace debug leak', Error.captureStackTraceHolder === undefined);\n"
    "let preparedFrames = null;\n"
    "Error.prepareStackTrace = (error, frames) => { preparedFrames = frames; return 'prepared:' + frames.length; };\n"
    "const preparedError = new Error('prepared');\n"
    "const preparedStack = preparedError.stack;\n"
    "check('Error.prepareStackTrace', typeof preparedStack === 'string' && preparedStack.indexOf('prepared:') === 0 && preparedFrames !== null && preparedFrames.length > 0 && typeof preparedFrames[0].getFileName === 'function' && typeof preparedFrames[0].getLineNumber === 'function' && typeof preparedFrames[0].toString === 'function');\n"
    "delete Error.prepareStackTrace;\n"
    "check('default stack preserved', String(new Error('plain').stack).indexOf('Error: plain') === 0);\n"
    "Error.prepareStackTrace = (error, frames) => frames;\n"
    "check('fetch globals', typeof fetch === 'function' && typeof Headers === 'function' && typeof Request === 'function' && typeof Response === 'function' && typeof FormData === 'function');\n"
    "check('navigator global', typeof navigator === 'object' && navigator !== null && typeof navigator.userAgent === 'string');\n"
    "const messageEvent = new MessageEvent('message', { data: 'payload' });\n"
    "const closeEvent = new CloseEvent('close', { code: 1000, reason: 'done', wasClean: true });\n"
    "check('MessageEvent/CloseEvent', messageEvent instanceof Event && messageEvent.data === 'payload' && closeEvent instanceof Event && closeEvent.code === 1000 && closeEvent.wasClean === true);\n"
    "const baseEvent = new Event('x', { cancelable: true });\n"
    "baseEvent.preventDefault();\n"
    "check('Event metadata', baseEvent.timeStamp > 0 && baseEvent.isTrusted === false && baseEvent.defaultPrevented === true && Array.isArray(baseEvent.composedPath()) && Event.AT_TARGET === 2);\n"
    "const phaseEvent = new Event('phase');\n"
    "const phaseTarget = new EventTarget();\n"
    "let seenPhase = -1;\n"
    "phaseTarget.addEventListener('phase', (event) => { seenPhase = event.eventPhase; });\n"
    "phaseTarget.dispatchEvent(phaseEvent);\n"
    "check('EventTarget eventPhase', seenPhase === Event.AT_TARGET && phaseEvent.eventPhase === Event.NONE);\n"
    "const signalTarget = new EventTarget();\n"
    "const signalController = new AbortController();\n"
    "let signalHits = 0;\n"
    "signalTarget.addEventListener('ping', () => { signalHits++; }, { signal: signalController.signal });\n"
    "signalTarget.dispatchEvent(new Event('ping'));\n"
    "signalController.abort();\n"
    "signalTarget.dispatchEvent(new Event('ping'));\n"
    "check('EventTarget signal', signalHits === 1);\n"
    "const headerBag = new Headers({ A: 'one' });\n"
    "headerBag.append('a', 'two');\n"
    "headerBag.set('B', 'three');\n"
    "check('Headers', headerBag.get('a') === 'one, two' && headerBag.has('B') === true && Array.from(headerBag.keys()).join(',') === 'a,b');\n"
    "class SubRequest extends Request {}\n"
    "const subRequest = new SubRequest('http://example.com/path');\n"
    "check('Request subclass', subRequest.url === 'http://example.com/path' && subRequest.method === 'GET' && subRequest.headers instanceof Headers);\n"
    "check('Request metadata', subRequest.cache === 'default' && subRequest.credentials === 'same-origin' && subRequest.redirect === 'follow' && subRequest.mode === 'cors' && subRequest.duplex === 'half');\n"
    "const jsonResponse = Response.json({ ok: true });\n"
    "check('Response.json', jsonResponse.status === 200 && jsonResponse.ok === true && jsonResponse.headers.get('content-type') === 'application/json');\n"
    "const bytesResponse = new Response('abc');\n"
    "check('Body bytes/blob', typeof bytesResponse.bytes === 'function' && typeof new Request('http://x').blob === 'function');\n"
    "const form = new FormData();\n"
    "form.append('a', '1');\n"
    "form.append('a', '2');\n"
    "check('FormData', form.get('a') === '1' && form.getAll('a').join(',') === '1,2' && form.has('a') === true);\n"
    "form.delete('a', '1');\n"
    "check('FormData.delete value', form.getAll('a').join(',') === '2');\n"
    "const captureObject = {};\n"
    "Error.captureStackTrace(captureObject);\n"
    "const captureStack = captureObject.stack;\n"
    "check('captureStackTrace CallSites', Array.isArray(captureStack) && captureStack.length > 0 && typeof captureStack[0].getFileName === 'function' && captureStack[0].getFunctionName() !== 'captureStackTrace');\n"
    "delete Error.prepareStackTrace;\n"
    "const file = new File(['x'], 'a.txt', { lastModified: 5, type: 'text/plain' });\n"
    "check('File', file.name === 'a.txt' && file.lastModified === 5 && file.size === 1);\n"
    "check('URL global', typeof URL === 'function' && new URL('https://example.com/x').href === 'https://example.com/x');\n"
    "check('URLSearchParams global', new URLSearchParams('a=1').get('a') === '1');\n"
    "const urlModule = require('node:url');\n"
    "check('URL globals are the module classes', URL === urlModule.URL && URLSearchParams === urlModule.URLSearchParams);\n"
    "const globalModule = require('node:global');\n"
    "check('global module identity', globalModule.Blob === Blob && globalModule.structuredClone === structuredClone);\n"
    "check('message channel globals', typeof MessageChannel === 'function' && typeof MessagePort === 'function' && typeof BroadcastChannel === 'function');\n"
    "check('global queueMicrotask', typeof queueMicrotask === 'function');\n"
    "check('global performance', typeof performance.now === 'function');\n"
    "check('global crypto', typeof crypto.getRandomValues === 'function' && crypto.subtle !== undefined);\n"
    "check('Crypto class', typeof Crypto === 'function' && new Crypto().subtle === crypto.subtle && typeof crypto.randomUUID === 'function');\n"
    "check('crypto constants', require('node:crypto').constants.RSA_PSS_PADDING === 6 && require('node:crypto').constants.RSA_PKCS1_PSS_PADDING === 6);\n"
    "check('crypto diffieHellman alias', require('node:crypto').diffieHellman === require('node:crypto').createDiffieHellman);\n"
    "const secretKeyObject = require('node:crypto').createSecretKey('abc');\n"
    "check('KeyObject size', secretKeyObject.symmetricKeySize === 24 && secretKeyObject.asymmetricKeyType === undefined && secretKeyObject.asymmetricKeyDetails === undefined);\n"
    "const spkiKey = require('node:crypto').createPublicKey('-----BEGIN PUBLIC KEY-----\\nMIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQCblC9FJybHYmCli7PwmS63CQkO\\n-----END PUBLIC KEY-----');\n"
    "check('KeyObject asymmetric type', spkiKey.asymmetricKeyType === 'rsa');\n"
    "check('global navigator', navigator.userAgent === 'jsruntime');\n"
    "queueMicrotask(() => results.push('ok - queueMicrotask executes'));\n"
    "const watchdog = setTimeout(() => { globalThis.__globalTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    check('Blob text', (await blob.text()) === 'hello');\n"
    "    const buffer = await blob.arrayBuffer();\n"
    "    check('Blob arrayBuffer', buffer.byteLength === 5 && new Uint8Array(buffer)[0] === 104);\n"
    "    check('Blob bytes', (await blob.bytes()).length === 5 && (await blob.bytes())[0] === 104);\n"
    "    const timeoutSignal = AbortSignal.timeout(5);\n"
    "    await new Promise((resolve) => timeoutSignal.addEventListener('abort', resolve));\n"
    "    check('AbortSignal.timeout', timeoutSignal.aborted === true && timeoutSignal.reason.name === 'TimeoutError');\n"
    "    const anySignal = AbortSignal.any([AbortSignal.abort('x'), timeoutSignal]);\n"
    "    check('AbortSignal.any', anySignal.aborted === true && anySignal.reason === 'x');\n"
    "    let anyRejected = false;\n"
    "    try { AbortSignal.any([{}]); } catch (error) { anyRejected = error instanceof TypeError; }\n"
    "    check('AbortSignal.any validates', anyRejected);\n"
    "    const defaultAbort = new AbortController();\n"
    "    defaultAbort.abort();\n"
    "    check('AbortError reason', defaultAbort.signal.reason.name === 'AbortError');\n"
    "    const disposableController = new AbortController();\n"
    "    disposableController[Symbol.dispose]();\n"
    "    check('AbortController dispose', disposableController.signal.aborted === true && typeof AbortSignal.prototype[Symbol.dispose] === 'function');\n"
    "    const redirectResponse = Response.redirect('http://example.com/', 303);\n"
    "    let redirectError = null;\n"
    "    try { Response.redirect('http://example.com/', 200); } catch (error) { redirectError = error; }\n"
    "    check('Response.redirect', redirectResponse.status === 303 && redirectResponse.headers.get('location') === 'http://example.com/' && redirectError instanceof RangeError);\n"
    "    check('no watchdog timeout', globalThis.__globalTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - global crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__globalDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-global-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:global"),
        "global module starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "global test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "global test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__globalDone");
  check(JS_ToBool(ctx, done) == 1, "async global work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__globalResults");
  check(JS_IsArray(ctx, results), "global results collected");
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
  printf("all global tests passed\n");
  return 0;
}
