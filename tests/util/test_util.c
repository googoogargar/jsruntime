/*
 * node:util tests — parseArgs option parsing.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static const char *const main_source =
    "const util = require('node:util');\n"
    "const results = [];\n"
    "globalThis.__utilResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const parsed = util.parseArgs({\n"
    "  args: ['--foo', 'bar', '--baz', '-n', '3', 'pos'],\n"
    "  options: {\n"
    "    foo: { type: 'string' },\n"
    "    baz: { type: 'boolean' },\n"
    "    num: { type: 'string', short: 'n' },\n"
    "  },\n"
    "  allowPositionals: true,\n"
    "});\n"
    "check('parseArgs values', parsed.values.foo === 'bar' && parsed.values.baz === true && parsed.values.num === '3');\n"
    "check('parseArgs positionals', parsed.positionals.join(',') === 'pos');\n"
    "const multi = util.parseArgs({ args: ['--tag', 'a', '--tag=b'], options: { tag: { type: 'string', multiple: true } }, allowPositionals: true });\n"
    "check('parseArgs multiple', multi.values.tag.join(',') === 'a,b');\n"
    "const negated = util.parseArgs({ args: ['--no-flag'], options: { flag: { type: 'boolean' } } });\n"
    "check('parseArgs --no-', negated.values.flag === false);\n"
    "let unknown = null;\n"
    "try { util.parseArgs({ args: ['--nope'], options: {} }); } catch (error) { unknown = error; }\n"
    "check('parseArgs unknown option', unknown !== null && unknown.code === 'ERR_PARSE_ARGS_UNKNOWN_OPTION');\n"
    "let missing = null;\n"
    "try { util.parseArgs({ args: ['--foo'], options: { foo: { type: 'string' } } }); } catch (error) { missing = error; }\n"
    "check('parseArgs missing value', missing !== null && missing.code === 'ERR_PARSE_ARGS_INVALID_OPTION_VALUE');\n"
    "const tokenized = util.parseArgs({ args: ['--x', '1', 'pos'], options: { x: { type: 'string' } }, allowPositionals: true, tokens: true });\n"
    "check('parseArgs tokens', tokenized.tokens.length === 2 && tokenized.tokens[0].kind === 'option' && tokenized.tokens[1].kind === 'positional');\n"
    "const envLines = ['# comment', 'FOO=bar', 'export PLAIN=simple', 'INLINE=value # comment'];\n"
    "const parsedEnv = util.parseEnv(envLines.join(String.fromCharCode(10)));\n"
    "check('parseEnv', parsedEnv.FOO === 'bar' && parsedEnv.PLAIN === 'simple' && parsedEnv.INLINE === 'value');\n"
    "check('getSystemErrorName', util.getSystemErrorName(2) === 'ENOENT');\n"
    "check('getSystemErrorMessage', util.getSystemErrorMessage(2).indexOf('no such file') !== -1);\n"
    "const systemErrorMap = util.getSystemErrorMap();\n"
    "check('getSystemErrorMap', systemErrorMap.get(2)[0] === 'ENOENT');\n"
    "check('styleText', util.styleText('red', 'x') === '\\u001b[31mx\\u001b[39m' && util.styleText(['bold', 'green'], 'y') === '\\u001b[1;32my\\u001b[39;22m');\n"
    "let styleError = null;\n"
    "try { util.styleText('nope', 'x'); } catch (error) { styleError = error; }\n"
    "check('styleText rejects unknown', styleError !== null && styleError.code === 'ERR_INVALID_ARG_VALUE');\n"
    "check('transferableAbortSignal', util.transferableAbortSignal(new AbortController().signal) instanceof AbortSignal && util.transferableAbortController() instanceof AbortController);\n"
    "function callSiteProbe() { return util.getCallSites(2); }\n"
    "const callSites = callSiteProbe();\n"
    "check('getCallSites', Array.isArray(callSites) && callSites.length >= 1 && typeof callSites[0].scriptName === 'string' && typeof callSites[0].lineNumber === 'number');\n"
    "check('types typed arrays', util.types.isInt32Array(new Int32Array(1)) && util.types.isFloat64Array(new Float64Array(1)) && util.types.isDataView(new DataView(new ArrayBuffer(1))));\n"
    "check('types boxed primitives', util.types.isNumberObject(new Number(1)) && util.types.isBoxedPrimitive(new String('x')) && util.types.isWeakSet(new WeakSet()));\n"
    "(async () => {\n"
    "  const controller = new AbortController();\n"
    "  const pending = util.aborted(controller.signal);\n"
    "  controller.abort();\n"
    "  let abortedError = null;\n"
    "  try { await pending; } catch (error) { abortedError = error; }\n"
    "  check('util.aborted', abortedError !== null && abortedError.name === 'AbortError');\n"
    "})();\n";

int main(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  char directory[] = "/tmp/jsrt-util-XXXXXX";
  check(mkdtemp(directory) != NULL, "temp directory created");
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  FILE *main_file = fopen(main_path, "wb");
  if (main_file != NULL) {
    fputs(main_source, main_file);
    fclose(main_file);
  }
  JSValue exports = jsrt_module_load_main(context, main_path);
  bool loaded = !JS_IsException(exports);
  if (!loaded) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(jsrt_context_js(context), exports);
  }
  check(loaded, "util script evaluated");
  check(jsrt_context_run(context) == 0, "util loop ran");
  JSContext *ctx = jsrt_context_js(context);
  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__utilResults");
  check(JS_IsArray(ctx, results), "util results collected");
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
  rmdir(directory);
  if (failures == 0) {
    printf("all util tests passed\n");
  }
  return failures == 0 ? 0 : 1;
}
