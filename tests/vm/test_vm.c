/*
 * node:vm tests: current-context evaluation, realm sandboxes, Script,
 * compileFunction, cross-realm copying and timeouts.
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
    "globalThis.__vmResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const vm = require('node:vm');\n"
    "check('exports', typeof vm.runInThisContext === 'function' && typeof vm.Script === 'function' && typeof vm.createContext === 'function' && typeof vm.compileFunction === 'function' && vm.constants.DONT_CONTEXTIFY === 1 && vm.constants.USE_MAIN_CONTEXT_DEFAULT_LOADER === 2);\n"
    "const scriptMeta = new vm.Script('1', { filename: 'x.js', sourceMapURL: 'x.js.map' });\n"
    "check('Script metadata', scriptMeta.sourceMapURL === 'x.js.map' && Buffer.isBuffer(scriptMeta.cachedData) && scriptMeta.cachedData.length === 0);\n"
    "\n"
    "check('runInThisContext primitives', vm.runInThisContext('1 + 2') === 3);\n"
    "check('runInThisContext sees the current global', vm.runInThisContext('typeof process') === 'object');\n"
    "globalThis.__vmSecret = 11;\n"
    "check('runInThisContext shares globals', vm.runInThisContext('__vmSecret + 1') === 12);\n"
    "check('runInThisContext object result', vm.runInThisContext('({ a: 1 })').a === 1);\n"
    "const script = new vm.Script('6 * 7', { filename: 'answer.js' });\n"
    "check('Script.runInThisContext', script.runInThisContext() === 42);\n"
    "check('Script.createCachedData', Buffer.isBuffer(script.createCachedData()));\n"
    "\n"
    "const sandbox = { x: 1, data: { a: 5 } };\n"
    "check('isContext false before', vm.isContext(sandbox) === false);\n"
    "vm.createContext(sandbox);\n"
    "check('isContext true after', vm.isContext(sandbox) === true);\n"
    "check('sandbox globals visible', vm.runInContext('x + 1', sandbox) === 2);\n"
    "check('realm is isolated from caller globals', vm.runInContext('typeof __vmSecret', sandbox) === 'undefined');\n"
    "check('realm has its own intrinsics', vm.runInContext('Object.prototype.toString.call([])', sandbox) === '[object Array]');\n"
    "check('realm has no process global', vm.runInContext('typeof process', sandbox) === 'undefined');\n"
    "check('sandbox object values copied in', vm.runInContext('data.a', sandbox) === 5);\n"
    "vm.runInContext('data.a = 9;', sandbox);\n"
    "check('sandbox object values copied out', sandbox.data.a === 9);\n"
    "vm.runInContext('x = 7; globalThis.y = 13;', sandbox);\n"
    "    vm.runInContext('globalThis.fn = function (x) { return x + 1; }; globalThis.Cls = class Cls { constructor(v) { this.v = v; } };', sandbox);\n"
    "    check('function globals reflected', typeof sandbox.fn === 'function' && typeof sandbox.Cls === 'function' && vm.runInContext('typeof fn', sandbox) === 'function' && vm.runInContext('typeof Cls', sandbox) === 'function');\n"
    "    check('reflected function call', sandbox.fn(41) === 42);\n"
    "    check('reflected class construct', new sandbox.Cls(7).v === 7);\n"
    "    sandbox.self = sandbox;\n"
    "    check('object sandbox value visible in realm', vm.runInContext('typeof self', sandbox) === 'object');\n"
    "    sandbox.external = function (value) { return value * 2; };\n"
    "    vm.runInContext('function callWith(fn) { return fn(41); } function echoValue(x) { return x; }', sandbox);\n"
    "    check('function argument crosses realm', sandbox.callWith(function (x) { return x + 1; }) === 42 && typeof sandbox.echoValue(function (x) { return x; }) === 'function');\n"
    "    const selfSandbox = {};\n"
    "    const selfContext = vm.createContext(selfSandbox);\n"
    "    Object.defineProperty(selfSandbox, 'self', { value: selfSandbox, enumerable: true });\n"
    "    vm.runInContext('self.__listeners = {}; self.__listeners.error = 1;', selfContext);\n"
    "    vm.runInContext('Object.defineProperty(self, \"X\", { value: 1, configurable: false, enumerable: false, writable: true });', selfContext);\n"
    "    vm.runInContext('Object.defineProperty(self, \"fnTarget\", { value: function () { return 1; }, configurable: false, enumerable: false, writable: false });', selfContext);\n"
    "    vm.runInContext('self.arrayValue = []; self.arrayValue.push(1);', selfContext);\n"
    "    vm.runInContext('self.funcValue = function () { return 7; };', selfContext);\n"
    "    vm.runInContext('globalThis.Error = new Proxy(Error, {});', selfContext);\n"
    "    vm.runInContext('globalThis.S = Symbol; globalThis.J = JSON;', selfContext);\n"
    "    vm.runInContext('globalThis.ProxyBase = new Proxy(class ProxyBase {}, {});', selfContext);\n"
    "    check('proxy class heritage', vm.runInContext('class Derived extends ProxyBase {}; typeof Derived', selfContext) === 'function');\n"
    "    check('static functions callable', String(selfSandbox.S.for('x')) === 'Symbol(x)' && selfSandbox.J.parse('{\"a\":1}').a === 1);\n"
    "    check('reflected function statics', typeof selfSandbox.S === 'function' && typeof selfSandbox.S.for === 'function' && typeof selfSandbox.S.iterator === 'symbol' && typeof selfSandbox.J.parse === 'function' && typeof selfSandbox.J.stringify === 'function');\n"
    "    const hiddenGlobal = function () { return 9; };\n"
    "    hiddenGlobal.stat = function () { return 10; };\n"
    "    Object.defineProperty(selfSandbox, 'HiddenGlobal', { value: hiddenGlobal, enumerable: false, writable: true, configurable: false });\n"
    "    Object.defineProperty(selfSandbox, 'ro', { get: function () { return 1; }, enumerable: true, configurable: false });\n"
    "    check('getter-only sandbox property', vm.runInContext('var getterOnlyX = 1;', selfContext) === undefined && vm.runInContext('getterOnlyX', selfContext) === 1 && selfSandbox.ro === 1);\n"
    "    check('non-enumerable sandbox static callable in realm', vm.runInContext('typeof HiddenGlobal.stat', selfContext) === 'function');\n"
    "    check('non-enumerable sandbox global in realm', vm.runInContext('typeof HiddenGlobal', selfContext) === 'function' && vm.runInContext('HiddenGlobal()', selfContext) === 9 && vm.runInContext('typeof HiddenGlobal.stat', selfContext) === 'function');\n"
    "    check('proxy builtin reflected', typeof selfSandbox.Error === 'function' && vm.runInContext('typeof Error', selfContext) === 'function');\n"
    "    selfSandbox.Error.prepareStackTrace = function () { return 'x'; };\n"
    "    check('reflected builtin property set', vm.runInContext('typeof Error.prepareStackTrace', selfContext) === 'function');\n"
    "    vm.runInContext('var chunkRuntime = function (push, chunk) { push(chunk); chunk[2](); };', selfContext);\n"
    "    vm.runInContext('self.webpackChunk_N_E = self.webpackChunk_N_E || []; var d = self.webpackChunk_N_E; d.push = chunkRuntime.bind(null, d.push.bind(d));', selfContext);\n"
    "    vm.runInContext('self.webpackChunk_N_E.push([[1], {}, function () { globalThis._ENTRIES = { ok: 1 }; }]);', selfContext);\n"
    "    check('webpack chunk callback runs', vm.runInContext('self.webpackChunk_N_E.length', selfContext) === 1 && vm.runInContext('typeof _ENTRIES', selfContext) === 'object');\n"
    "    check('sandbox proxy callables', vm.runInContext('self.arrayValue.length', selfContext) === 1 && vm.runInContext('self.funcValue()', selfContext) === 7);\n"
    "    check('sandbox proxy define function', vm.runInContext('typeof self.fnTarget', selfContext) === 'function' && typeof selfSandbox.fnTarget === 'function');\n"
    "    check('sandbox proxy defineProperty', vm.runInContext('typeof self.X', selfContext) === 'number' && selfSandbox.X === 1);\n"
    "    check('sandbox self alias live', vm.runInContext('typeof self.__listeners', selfContext) === 'object' && selfSandbox.__listeners.error === 1);\n"
    "    check('sandbox function visible in realm', vm.runInContext('typeof external', sandbox) === 'function' && vm.runInContext('external(21)', sandbox) === 42);\n"
    "check('primitive updates copied out', sandbox.x === 7 && sandbox.y === 13);\n"
    "check('result primitives returned', vm.runInContext('x + y', sandbox) === 20);\n"
    "check('nested context reuse', vm.createContext(sandbox) === sandbox);\n"
    "let notContext = null;\n"
    "try { vm.runInContext('1', {}); } catch (error) { notContext = error; }\n"
    "check('runInContext requires a context', notContext instanceof TypeError);\n"
    "check('Script.runInContext', script.runInContext(sandbox) === 42);\n"
    "\n"
    "const fresh = vm.runInNewContext('x * 2', { x: 21 });\n"
    "check('runInNewContext result', fresh === 42);\n"
    "const clone = vm.runInNewContext('({ value: 3, nested: { ok: true } })');\n"
    "check('runInNewContext object cloned', clone.value === 3 && clone.nested.ok === true);\n"
    "const newSandbox = {};\n"
    "vm.runInNewContext('globalThis.created = 4;', newSandbox);\n"
    "check('runInNewContext contextifies the sandbox', newSandbox.created === 4 && vm.isContext(newSandbox));\n"
    "\n"
    "const doubled = vm.compileFunction('return a * 2;', ['a']);\n"
    "check('compileFunction', doubled(21) === 42);\n"
    "\n"
    "let realmError = null;\n"
    "try { vm.runInContext('throw new Error(\\'boom\\')', sandbox); } catch (error) { realmError = error; }\n"
    "check('realm errors propagate', realmError !== null && String(realmError.message).indexOf('boom') !== -1);\n"
    "\n"
    "let timeoutError = null;\n"
    "try {\n"
    "  vm.runInThisContext('while (true) {}', { timeout: 25 });\n"
    "} catch (error) { timeoutError = error; }\n"
    "check('timeout aborts execution', timeoutError !== null && timeoutError.code === 'ERR_SCRIPT_EXECUTION_TIMEOUT');\n"
    "\n"
    "let realmTimeout = null;\n"
    "try {\n"
    "  vm.runInContext('while (true) {}', sandbox, { timeout: 25 });\n"
    "} catch (error) { realmTimeout = error; }\n"
    "check('realm timeout aborts execution', realmTimeout !== null && realmTimeout.code === 'ERR_SCRIPT_EXECUTION_TIMEOUT');\n"
    "\n"
    "for (let i = 0; i < 10; i++) { const context = { i }; vm.createContext(context); check('realm ' + i + ' evaluates', vm.runInContext('i + 1', context) === i + 1); }\n";

int main(void) {
  char directory[] = "/tmp/jsrt-vm-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:vm"), "vm starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "vm test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:vm"), "vm loaded on demand");

  check(jsrt_context_run(context) == 0, "vm test loop ran");
  JSValue results = jsrt_context_eval_value(context, "results.js", "__vmResults");
  check(JS_IsArray(ctx, results), "vm results collected");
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
  printf("all vm tests passed\n");
  return 0;
}
