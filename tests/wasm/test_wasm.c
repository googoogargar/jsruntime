/*
 * node:wasm tests: validate/compile/instantiate, exported functions, memory
 * access and WebAssembly error classes on the wasm3 interpreter.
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
    "globalThis.__wasmResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const wasmBytes = new Uint8Array([0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00,0x01,0x07,0x01,0x60,0x02,0x7f,0x7f,0x01,0x7f,0x03,0x02,0x01,0x00,0x05,0x03,0x01,0x00,0x01,0x07,0x10,0x02,0x03,0x61,0x64,0x64,0x00,0x00,0x06,0x6d,0x65,0x6d,0x6f,0x72,0x79,0x02,0x00,0x0a,0x09,0x01,0x07,0x00,0x20,0x00,0x20,0x01,0x6a,0x0b]);\n"
    "check('WebAssembly global', typeof WebAssembly === 'object' && typeof WebAssembly.instantiate === 'function' && typeof WebAssembly.validate === 'function');\n"
    "check('validate valid module', WebAssembly.validate(wasmBytes) === true);\n"
    "check('validate invalid bytes', WebAssembly.validate(new Uint8Array([0, 1, 2, 3])) === false);\n"
    "let compileError = null;\n"
    "try { new WebAssembly.Module(new Uint8Array([1, 2, 3])); } catch (error) { compileError = error; }\n"
    "check('CompileError', compileError !== null && compileError instanceof WebAssembly.CompileError && compileError.name === 'CompileError');\n"
    "const watchdog = setTimeout(() => { globalThis.__wasmTimedOut = true; }, 5000);\n"
    "(async () => {\n"
    "  try {\n"
    "    const result = await WebAssembly.instantiate(wasmBytes);\n"
    "    check('instantiate returns module/instance', result.module instanceof WebAssembly.Module && result.instance instanceof WebAssembly.Instance);\n"
    "    check('add export', result.instance.exports.add(2, 3) === 5);\n"
    "    check('function export type', typeof result.instance.exports.add === 'function');\n"
    "    const memory = result.instance.exports.memory;\n"
    "    check('memory export', memory instanceof WebAssembly.Memory && memory.byteLength === 65536 && memory.buffer.byteLength === 65536);\n"
    "    const view = new Uint8Array(memory.buffer);\n"
    "    view[0] = 42;\n"
    "    check('memory write visible', new Uint8Array(memory.buffer)[0] === 42);\n"
    "    const beforeBuffer = memory.buffer;\n"
    "    new Uint8Array(beforeBuffer)[1] = 17;\n"
    "    check('memory grow', memory.grow(1) === 1 && memory.byteLength === 131072 && beforeBuffer.detached === true && beforeBuffer.byteLength === 0 && new Uint8Array(memory.buffer)[1] === 17);\n"
    "    const compiled = await WebAssembly.compile(wasmBytes);\n"
    "    const instance = new WebAssembly.Instance(compiled, {});\n"
    "    check('compiled instance add', instance.exports.add(10, 20) === 30);\n"
    "    const importBytes = new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0,1,7,1,0x60,2,0x7f,0x7f,1,0x7f,2,0x0a,1,3,0x65,0x6e,0x76,2,0x66,0x6e,0,0,3,2,1,0,7,8,1,4,0x63,0x61,0x6c,0x6c,0,1,0x0a,0x0a,1,8,0,0x20,0,0x20,1,0x10,0,0x0b]);\n"
    "    const imported = await WebAssembly.instantiate(importBytes, { env: { fn: (a, b) => a * b } });\n"
    "    check('wasm host import', imported.instance.exports.call(6, 7) === 42);\n"
    "    let linkError = null;\n"
    "    try { await WebAssembly.instantiate(importBytes, {}); } catch (error) { linkError = error; }\n"
    "    check('missing import reports LinkError', linkError !== null && linkError instanceof WebAssembly.LinkError);\n"
    "    const importDescriptors = WebAssembly.Module.imports(new WebAssembly.Module(importBytes));\n"
    "    check('Module.imports', importDescriptors.length === 1 && importDescriptors[0].module === 'env' && importDescriptors[0].name === 'fn' && importDescriptors[0].kind === 'function');\n"
    "    const exportDescriptors = WebAssembly.Module.exports(new WebAssembly.Module(wasmBytes));\n"
    "    const exportKinds = {};\n"
    "    for (const descriptor of exportDescriptors) { exportKinds[descriptor.name] = descriptor.kind; }\n"
    "    check('Module.exports', exportKinds.add === 'function' && exportKinds.memory === 'memory');\n"
    "    check('streaming compile', typeof WebAssembly.compileStreaming === 'function' && typeof WebAssembly.instantiateStreaming === 'function');\n"
    "    const standaloneTable = new WebAssembly.Table({ element: 'externref', initial: 1 });\n"
    "    check('standalone table', standaloneTable.length === 1 && standaloneTable.grow(2) === 1 && standaloneTable.length === 3);\n"
    "    const refBytes = Uint8Array.from(atob('AGFzbQEAAAABCgJgAW8Bf2AAAX8CCQEDZW52AWYAAAMCAQEHBQEBZwABCgYBBABBKgs='), (c) => c.charCodeAt(0));\n"
    "    const refInstance = new WebAssembly.Instance(new WebAssembly.Module(refBytes), { env: { f: (x) => (x === null ? 0 : 1) } });\n"
    "    check('externref import', refInstance.exports.g() === 42);\n"
    "    const globalBytes = new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0,1,5,1,0x60,0,1,0x7f,2,0x0a,1,3,0x65,0x6e,0x76,1,0x67,3,0x7f,0,3,2,1,0,7,7,1,3,0x67,0x65,0x74,0,0,0x0a,6,1,4,0,0x23,0,0x0b]);\n"
    "    const importedGlobal = await WebAssembly.instantiate(globalBytes, { env: { g: new WebAssembly.Global({ value: 'i32', mutable: false }, 7) } });\n"
    "    check('imported global', importedGlobal.instance.exports.get() === 7);\n"
    "    const mutableImportBytes = new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0,1,5,1,0x60,0,1,0x7f,2,0x0a,1,3,0x65,0x6e,0x76,1,0x67,3,0x7f,1,3,2,1,0,7,7,1,3,0x67,0x65,0x74,0,0,0x0a,6,1,4,0,0x23,0,0x0b]);\n"
    "    const mutableImport = new WebAssembly.Global({ value: 'i32', mutable: true }, 7);\n"
    "    const mutableImported = await WebAssembly.instantiate(mutableImportBytes, { env: { g: mutableImport } });\n"
    "    mutableImport.value = 42;\n"
    "    check('mutable imported global', mutableImported.instance.exports.get() === 42);\n"
    "    const tableBytes = new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0,1,5,1,0x60,0,1,0x7f,3,2,1,0,4,4,1,0x70,0,1,7,0x0f,2,3,0x67,0x65,0x74,0,0,5,0x74,0x61,0x62,0x6c,0x65,1,0,9,7,1,0,0x41,0,0x0b,1,0,0x0a,6,1,4,0,0x41,0x2a,0x0b]);\n"
    "    const mutableGlobalBytes = new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0,1,5,1,0x60,0,1,0x7f,3,2,1,0,6,6,1,0x7f,1,0x41,7,0x0b,7,11,2,1,0x67,3,0,3,0x67,0x65,0x74,0,0,10,6,1,4,0,0x23,0,0x0b]);\n"
    "    const globalInstance = new WebAssembly.Instance(new WebAssembly.Module(mutableGlobalBytes));\n"
    "    check('wasm global export', globalInstance.exports.g.value === 7 && globalInstance.exports.get() === 7);\n"
    "    globalInstance.exports.g.value = 42;\n"
    "    check('wasm mutable global', globalInstance.exports.g.value === 42 && globalInstance.exports.get() === 42);\n"
    "    const customModule = new WebAssembly.Module(new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0,0,11,6,99,117,115,116,111,109,1,2,3,4]));\n"
    "    const customSections = WebAssembly.Module.customSections(customModule, 'custom');\n"
    "    check('wasm custom sections', customSections.length === 1 && Array.from(new Uint8Array(customSections[0])).join(',') === '1,2,3,4');\n"
    "    const tableInstance = await WebAssembly.instantiate(tableBytes);\n"
    "    const exportedTable = tableInstance.instance.exports.table;\n"
    "    check('wasm table export', exportedTable.length === 1 && typeof exportedTable.get(0) === 'function' && exportedTable.get(0)() === 42);\n"
    "    check('module identity', WebAssembly === require('node:wasm').WebAssembly);\n"
    "    check('no watchdog timeout', globalThis.__wasmTimedOut !== true);\n"
    "  } catch (error) {\n"
    "    results.push('not ok - wasm crashed: ' + error.message);\n"
    "  } finally {\n"
    "    clearTimeout(watchdog);\n"
    "    globalThis.__wasmDone = true;\n"
    "  }\n"
    "})();\n";

int main(void) {
  char directory[] = "/tmp/jsrt-wasm-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:wasm"),
        "wasm starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "wasm test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:wasm"),
        "wasm loaded on demand");
  check(jsrt_context_run(context) == 0, "wasm test loop ran");
  JSValue done = jsrt_context_eval_value(context, "done.js", "__wasmDone");
  check(JS_ToBool(ctx, done) == 1, "async wasm work completed");
  JS_FreeValue(ctx, done);

  JSValue results = jsrt_context_eval_value(context, "results.js", "__wasmResults");
  check(JS_IsArray(ctx, results), "wasm results collected");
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
  printf("all wasm tests passed\n");
  return 0;
}
