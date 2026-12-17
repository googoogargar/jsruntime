/*
 * Text utility modules: string_decoder, querystring, punycode and util.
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
    "globalThis.__textResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const { StringDecoder } = require('node:string_decoder');\n"
    "const qs = require('node:querystring');\n"
    "const url = require('node:url');\n"
    "const punycode = require('node:punycode');\n"
    "const util = require('node:util');\n"
    "\n"
    "/* string_decoder */\n"
    "const callableDecoder = {};\n"
    "StringDecoder.call(callableDecoder, 'utf8');\n"
    "check('StringDecoder state', callableDecoder.encoding === 'utf8' && callableDecoder.lastNeed === 0 && callableDecoder.lastTotal === 0 && Buffer.isBuffer(callableDecoder.lastChar));\n"
    "let decoder = new StringDecoder('utf8');\n"
    "const utf8 = Buffer.from('é😀');\n"
    "check('sd utf8 multibyte split', decoder.write(utf8.subarray(0, 1)) === '' && decoder.write(utf8.subarray(1, 3)) === 'é' && decoder.write(utf8.subarray(3)) === '😀');\n"
    "let decoder16 = new StringDecoder('utf16le');\n"
    "const utf16 = Buffer.from('hé😀', 'utf16le');\n"
    "check('sd utf16le surrogate split', decoder16.write(utf16.subarray(0, 3)) === 'h' && decoder16.write(utf16.subarray(3, 6)) === 'é' && decoder16.end(utf16.subarray(6)) === '😀');\n"
    "const base64Decoder = new StringDecoder('base64');\n"
    "const raw = Buffer.from('abcdef');\n"
    "check('sd base64 buffering', base64Decoder.write(raw.subarray(0, 4)) === 'YWJj' && base64Decoder.end(raw.subarray(4)) === 'ZGVm');\n"
    "check('sd text()', base64Decoder.text(Buffer.from('hi')) === 'aGk=');\n"
    "\n"
    "/* querystring */\n"
    "check('qs parse empty input', Object.keys(qs.parse(null)).length === 0 && Object.keys(qs.parse(undefined)).length === 0 && Object.getPrototypeOf(qs.parse(null)) === null);\n"
    "const parsedNoQuery = url.parse('/workspace', true);\n"
    "check('url parse empty query', parsedNoQuery.query !== null && Object.keys(parsedNoQuery.query).length === 0 && url.parse('/?a=1', true).query.a === '1');\n"
    "check('qs parse basic', JSON.stringify(qs.parse('a=1&b=2')) === '{\"a\":\"1\",\"b\":\"2\"}');\n"
    "check('qs duplicate keys', JSON.stringify(qs.parse('a=1&a=2')) === '{\"a\":[\"1\",\"2\"]}');\n"
    "check('qs plus decoding', qs.parse('a=hello+world').a === 'hello world');\n"
    "check('qs malformed fallback', qs.parse('a=%E0%A4%A').a === '\\ufffd%A');\n"
    "check('qs null prototype', Object.getPrototypeOf(qs.parse('a=1')) === null);\n"
    "check('qs maxKeys', Object.keys(qs.parse('a=1&b=2&c=3', '&', '=', { maxKeys: 2 })).join(',') === 'a,b');\n"
    "check('qs custom separator', qs.parse('a=1;b=2', ';').b === '2');\n"
    "check('qs stringify', qs.stringify({ a: 1, b: 'x y', c: [1, 2], d: undefined }) === 'a=1&b=x%20y&c=1&c=2&d=');\n"
    "check('qs escape/unescape', qs.escape('a b&c') === 'a%20b%26c' && qs.unescape('a%20b%26c') === 'a b&c');\n"
    "check('qs unescapeBuffer', qs.unescapeBuffer('%E4%B8%AD').toString() === '中' && qs.unescapeBuffer('a+b', true).toString() === 'a b');\n"
    "check('util.stripVTControlCharacters', util.stripVTControlCharacters('a\\u001b[31mb\\u001b[0mc') === 'abc' && util.stripVTControlCharacters('x\\u0007y') === 'xy');\n"
    "const utilTypes = util.types;\n"
    "check('util.types typed arrays', utilTypes.isInt32Array(new Int32Array(1)) === true && utilTypes.isFloat64Array(new Float64Array(1)) === true && utilTypes.isDataView(new DataView(new ArrayBuffer(1))) === true && utilTypes.isInt32Array([]) === false);\n"
    "check('util.types unsigned arrays', utilTypes.isUint8ClampedArray(new Uint8ClampedArray(1)) === true && utilTypes.isUint8Array(new Uint8ClampedArray(1)) === false && utilTypes.isUint16Array(new Uint16Array(1)) === true && utilTypes.isUint32Array(new Uint32Array(1)) === true);\n"
    "check('util.types weak/iterators', utilTypes.isWeakRef(new WeakRef({})) === true && utilTypes.isFinalizationRegistry(new FinalizationRegistry(() => {})) === true && utilTypes.isMapIterator(new Map().keys()) === true && utilTypes.isSetIterator(new Set().values()) === true);\n"
    "check('util mixin/toUSVString', typeof util.mixin === 'function' && typeof util.toUSVString === 'function' && util.toUSVString(String.fromCharCode(0xD800)) === '\uFFFD');\n"
    "check('util.types isError', utilTypes.isError(new Error('x')) === true && utilTypes.isError({}) === false);\n"
    "check('util.types buffer views', utilTypes.isArrayBufferView(new Uint8Array(1)) === true && utilTypes.isUint8ClampedArray(new Uint8ClampedArray(1)) === true && utilTypes.isArrayBufferView(new ArrayBuffer(1)) === false);\n"
    "const mimeParams = new util.MIMEParams('charset=utf-8; foo=bar');\n"
    "mimeParams.set('foo', 'baz');\n"
    "check('util.MIMEParams', mimeParams.get('charset') === 'utf-8' && mimeParams.get('foo') === 'baz' && mimeParams.toString().indexOf('foo=baz') !== -1);\n"
    "check('inspect depth null', util.inspect({ a: { b: { c: 1 } } }, { depth: null }).indexOf('c: 1') !== -1);\n"
    "check('inspect colors', util.inspect('x', { colors: true }).indexOf('\\u001b[32m') !== -1 && util.inspect('x').indexOf('\\u001b') === -1);\n"
    "const symbolKey = Symbol('hidden');\n"
    "const hiddenObject = { visible: 1 };\n"
    "hiddenObject[symbolKey] = 2;\n"
    "check('inspect showHidden', util.inspect(hiddenObject).indexOf('Symbol(hidden)') === -1 && util.inspect(hiddenObject, { showHidden: true }).indexOf('Symbol(hidden)') !== -1);\n"
    "Object.defineProperty(hiddenObject, 'secret', { value: 9, enumerable: false });\n"
    "check('inspect hidden keys', util.inspect(hiddenObject).indexOf('secret') === -1 && util.inspect(hiddenObject, { showHidden: true }).indexOf('[secret]') !== -1);\n"
    "const getterObject = { get dynamic() { return 42; } };\n"
    "check('inspect getters', util.inspect(getterObject, { getters: true }).indexOf('42') !== -1);\n"
    "check('inspect compact false', util.inspect([1, 2], { compact: false }).indexOf('\\n') !== -1 && util.inspect([1, 2]).indexOf('\\n') === -1);\n"
    "check('inspect numericSeparator', util.inspect(1234567, { numericSeparator: true }) === '1_234_567' && util.inspect(1234567) === '1234567');\n"
    "check('util.types boxed/weak', utilTypes.isNumberObject(new Number(1)) === true && utilTypes.isBoxedPrimitive('x') === false && utilTypes.isWeakMap(new WeakMap()) === true && utilTypes.isWeakSet(new WeakSet()) === true);\n"
    "\n"
    "/* punycode */\n"
    "check('puny encode', punycode.encode('münchen') === 'mnchen-3ya');\n"
    "check('puny decode', punycode.decode('mnchen-3ya') === 'münchen');\n"
    "check('puny toASCII', punycode.toASCII('münchen.de') === 'xn--mnchen-3ya.de');\n"
    "check('puny toUnicode', punycode.toUnicode('xn--mnchen-3ya.de') === 'münchen.de');\n"
    "check('puny ASCII labels preserved', punycode.toASCII('EXAMPLE.COM') === 'EXAMPLE.COM');\n"
    "check('puny ucs2', punycode.ucs2.encode([0x1f600]) === '😀' && punycode.ucs2.decode('😀')[0] === 0x1f600);\n"
    "check('puny long string', punycode.encode('他们为什么不说中文') === 'ihqwcrb4cv8a8dqg056pqjye');\n"
    "\n"
    "/* util */\n"
    "check('util inspect object', util.inspect({ a: 1, b: [1, 2, 'x'], c: null }) === \"{ a: 1, b: [ 1, 2, 'x' ], c: null }\");\n"
    "check('util inspect map', util.inspect(new Map([['a', 1]])) === \"Map(1) { 'a' => 1 }\");\n"
    "check('util inspect nested depth', util.inspect([1, [2, 3]]) === '[ 1, [ 2, 3 ] ]');\n"
    "check('util format placeholders', util.format('%s %d %j', 'x', '42', { a: 1 }) === 'x 42 {\"a\":1}');\n"
    "check('util format extra args', util.format('%s', 'x', 1) === 'x 1');\n"
    "check('util format percent', util.format('100%%') === '100%');\n"
    "check('util types', util.types.isDate(new Date()) && util.types.isPromise(Promise.resolve()) && !util.types.isMap({}));\n"
    "check('util deep equal', util.isDeepStrictEqual({ a: [1, 2] }, { a: [1, 2] }) && !util.isDeepStrictEqual({ a: 1 }, { a: '1' }));\n"
    "function Base() {}\n"
    "Base.prototype.hello = function hello() { return 'hi'; };\n"
    "function Child() { Base.call(this); }\n"
    "util.inherits(Child, Base);\n"
    "check('util inherits', new Child().hello() === 'hi' && Child.super_ === Base);\n"
    "const wait = (value, callback) => setTimeout(() => callback(null, value), 1);\n"
    "const promised = util.promisify(wait);\n"
    "promised(5).then((value) => check('util promisify', value === 5), () => check('util promisify', false));\n"
    "const callbackified = util.callbackify(async (value) => value * 2);\n"
    "callbackified(21, (error, value) => check('util callbackify', error === null && value === 42));\n";

int main(void) {
  char directory[] = "/tmp/jsrt-text-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:string_decoder"),
        "text modules start unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "text module test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:string_decoder"),
        "string_decoder loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:querystring"),
        "querystring loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:punycode"),
        "punycode loaded on demand");
  check(jsrt_module_is_builtin_loaded(context, "node:util"),
        "util loaded on demand");

  check(jsrt_context_run(context) == 0, "promises settled");
  JSValue results = jsrt_context_eval_value(context, "results.js", "__textResults");
  check(JS_IsArray(ctx, results), "text results collected");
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
  printf("all text module tests passed\n");
  return 0;
}
