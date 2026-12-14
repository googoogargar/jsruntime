/*
 * node:assert tests: comparison helpers, deep equality, throws/rejects and
 * AssertionError shape.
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

int main(void) {
  char directory[] = "/tmp/jsrt-assert-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char main_path[4096];
  snprintf(main_path, sizeof(main_path), "%s/main.js", directory);
  write_file(main_path,
             "const results = [];\n"
             "globalThis.__assertResults = results;\n"
             "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
             "const assert = require('node:assert');\n"
             "check('assert is callable', typeof assert === 'function');\n"
             "check('strict.partialDeepStrictEqual', typeof assert.strict.partialDeepStrictEqual === 'function');\n"
             "const tracker = new assert.CallTracker();\n"
             "let trackedCalls = 0;\n"
             "const tracked = tracker.calls(() => { trackedCalls++; }, 2);\n"
             "tracked(); tracked();\n"
             "tracker.verify();\n"
             "check('CallTracker', trackedCalls === 2 && tracker.report()[0].timesCalled === 2 && typeof assert.CallTracker === 'function');\n"
             "let failError = null;\n"
             "try { assert.fail(1, 2, undefined, '<'); } catch (error) { failError = error; }\n"
             "check('assert.fail overload', failError !== null && failError.actual === 1 && failError.expected === 2 && failError.operator === '<');\n"
             "let generatedError = null;\n"
             "try { assert.strictEqual(1, 2); } catch (error) { generatedError = error; }\n"
             "let customError = null;\n"
             "try { assert.strictEqual(1, 2, 'custom'); } catch (error) { customError = error; }\n"
             "check('generatedMessage', generatedError !== null && generatedError.generatedMessage === true && customError !== null && customError.generatedMessage === false);\n"
             "const suppliedError = new Error('supplied');\n"
             "let rethrown = null;\n"
             "try { assert.fail(suppliedError); } catch (error) { rethrown = error; }\n"
             "check('assert.fail(Error)', rethrown === suppliedError);\n"
             "const failCause = new Error('cause');\n"
             "let causedError = null;\n"
             "try { assert.fail('failed', { cause: failCause }); } catch (error) { causedError = error; }\n"
             "check('assert.fail cause', causedError !== null && causedError.cause === failCause);\n"
             "let threw = null;\n"
             "try { assert(true); } catch (error) { threw = error; }\n"
             "check('assert(true) passes', threw === null);\n"
             "threw = null;\n"
             "try { assert(false, 'custom'); } catch (error) { threw = error; }\n"
             "check('assert(false) throws AssertionError', threw !== null && threw.code === 'ERR_ASSERTION' && threw.operator === '==' && threw.actual === false);\n"
             "check('custom message used', threw !== null && threw.message === 'custom');\n"
             "threw = null;\n"
             "try { assert.strictEqual(0, -0); } catch (error) { threw = error; }\n"
             "check('strictEqual distinguishes -0', threw !== null && threw.operator === 'strictEqual');\n"
             "assert.strictEqual(1, 1);\n"
             "assert.notStrictEqual(1, '1');\n"
             "assert.equal('1', 1);\n"
             "assert.notEqual(1, 2);\n"
             "assert.equal(NaN, NaN);\n"
             "assert.deepEqual([1, { a: 2 }], [1, { a: 2 }]);\n"
             "assert.deepStrictEqual({ a: [1, 2] }, { a: [1, 2] });\n"
             "assert.notDeepStrictEqual({ a: 1 }, { a: 2 });\n"
             "threw = null;\n"
             "try { assert.deepStrictEqual({ a: 1 }, { a: 2 }); } catch (error) { threw = error; }\n"
             "check('deepStrictEqual throws for different values', threw !== null && threw.operator === 'deepStrictEqual');\n"
             "assert.partialDeepStrictEqual({ a: 1, b: { c: 2, d: 3 } }, { b: { c: 2 } });\n"
             "assert.partialDeepStrictEqual([1, 2, 3], [1, 2]);\n"
             "let partialThrew = null;\n"
             "try { assert.partialDeepStrictEqual({ a: 1 }, { a: 2 }); } catch (error) { partialThrew = error; }\n"
             "check('partialDeepStrictEqual', partialThrew !== null && partialThrew.operator === 'partialDeepStrictEqual');\n"
             "threw = null;\n"
             "try { assert.deepEqual([1], { 0: 1, length: 1 }); } catch (error) { threw = error; }\n"
             "check('deepEqual distinguishes arrays from objects', threw !== null);\n"
             "threw = null;\n"
             "function Point(x) { this.x = x; }\n"
             "try { assert.deepStrictEqual(new Point(1), { x: 1 }); } catch (error) { threw = error; }\n"
             "check('deepStrictEqual checks prototypes', threw !== null);\n"
             "const caught = assert.throws(() => { throw new TypeError('boom'); }, TypeError);\n"
             "check('throws with constructor returns the error', caught instanceof TypeError && caught.message === 'boom');\n"
             "assert.throws(() => { throw new RangeError('range'); }, /range/);\n"
             "threw = null;\n"
             "try { assert.throws(() => {}); } catch (error) { threw = error; }\n"
             "check('throws fails when nothing is thrown', threw !== null && threw.operator === 'throws');\n"
             "assert.doesNotThrow(() => {});\n"
             "threw = null;\n"
             "try { assert.doesNotThrow(() => { throw new Error('x'); }); } catch (error) { threw = error; }\n"
             "check('doesNotThrow fails on throw', threw !== null && threw.operator === 'doesNotThrow');\n"
             "assert.match('hello world', /world/);\n"
             "assert.doesNotMatch('hello', /xyz/);\n"
             "threw = null;\n"
             "try { assert.fail('nope'); } catch (error) { threw = error; }\n"
             "check('fail throws AssertionError', threw !== null && threw.code === 'ERR_ASSERTION' && threw.message === 'nope');\n"
             "check('AssertionError.diff', new assert.AssertionError({ message: 'x', diff: 'actual expected' }).diff === 'actual expected');\n"
             "const original = new Error('original');\n"
             "threw = null;\n"
             "try { assert.ifError(original); } catch (error) { threw = error; }\n"
             "check('ifError rethrows errors', threw === original);\n"
             "assert.ifError(null);\n"
             "check('strict mode exposes strict equality', assert.strict.equal === assert.strict.strictEqual);\n"
             "check('strict object self-reference', assert.strict.strict === assert.strict);\n"
             "assert.rejects(Promise.reject(new TypeError('rejected')), TypeError).then(\n"
             "  () => check('rejects resolves for matching rejection', true),\n"
             "  () => check('rejects resolves for matching rejection', false)\n"
             ");\n"
             "assert.doesNotReject(Promise.resolve(1)).then(\n"
             "  () => check('doesNotReject resolves', true),\n"
             "  () => check('doesNotReject resolves', false)\n"
             ");\n"
             "assert.rejects(Promise.resolve(1)).then(\n"
             "  () => check('rejects fails for a resolution', false),\n"
             "  (error) => check('rejects fails for a resolution', error.code === 'ERR_ASSERTION')\n"
             ");\n");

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
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "assert test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_context_run(context) == 0, "assert promises settled");

  JSValue results = jsrt_context_eval_value(context, "results.js", "__assertResults");
  check(JS_IsArray(ctx, results), "assert results collected");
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
  printf("all assert tests passed\n");
  return 0;
}
