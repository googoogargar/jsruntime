/*
 * ShadowRealm tests: realm isolation, primitive crossing, error propagation,
 * nested realms, TypeError behaviour and repeated realm creation.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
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

static const char *const realm_script =
    "const out = [];\n"
    "const check = (name, cond) => out.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const r = new ShadowRealm();\n"
    "check('ShadowRealm constructs', r instanceof ShadowRealm);\n"
    "check('evaluate returns a number', r.evaluate('1 + 2') === 3);\n"
    "check('evaluate returns a string', r.evaluate(\"'hello'\") === 'hello');\n"
    "check('evaluate returns a boolean', r.evaluate('1 < 2') === true);\n"
    "globalThis.__shadowTest = 1;\n"
    "check('caller globals are invisible in the realm', r.evaluate('typeof __shadowTest') === 'undefined');\n"
    "r.evaluate('globalThis.realmState = 41;');\n"
    "check('realm state persists across evaluations', r.evaluate('realmState + 1') === 42);\n"
    "check('realm state is invisible to the caller', typeof realmState === 'undefined');\n"
    "check('realm has fresh intrinsics', r.evaluate('Object.prototype.toString.call([])') === '[object Array]');\n"
    "check('realm has its own ShadowRealm', r.evaluate('typeof ShadowRealm') === 'function');\n"
    "check('realm has no host bootstrap', r.evaluate('typeof __jsrt_version__') === 'undefined');\n"
    "check('realm has no queueMicrotask', r.evaluate('typeof queueMicrotask') === 'undefined');\n"
    "check('nested realm evaluates', r.evaluate(\"(() => { const inner = new ShadowRealm(); return inner.evaluate('6 * 7'); })()\") === 42);\n"
    "let objectRejected = false;\n"
    "try { r.evaluate('({ a: 1 })'); } catch (e) { objectRejected = e instanceof TypeError; }\n"
    "check('object completion throws TypeError', objectRejected);\n"
    "let functionRejected = false;\n"
    "try { r.evaluate('(function f() {})'); } catch (e) { functionRejected = e instanceof TypeError; }\n"
    "check('function completion throws TypeError', functionRejected);\n"
    "let realmError = null;\n"
    "try { r.evaluate(\"throw new Error('boom')\"); } catch (e) { realmError = e; }\n"
    "check('realm error propagates', realmError !== null && String(realmError.message).includes('boom'));\n"
    "check('caller works after a realm error', r.evaluate('2 + 2') === 4);\n"
    "let realmTypeError = null;\n"
    "try { r.evaluate('null.foo'); } catch (e) { realmTypeError = e; }\n"
    "check('realm TypeError propagates with a message', realmTypeError !== null && realmTypeError.message.length > 0);\n"
    "let detachedRejected = false;\n"
    "try { const ev = r.evaluate; ev('1'); } catch (e) { detachedRejected = e instanceof TypeError; }\n"
    "check('detached evaluate is rejected', detachedRejected);\n"
    "let importedValue = null;\n"
    "try { importedValue = r.importValue('node:os', 'EOL'); } catch (e) { importedValue = e.message; }\n"
    "check('importValue primitive export', typeof importedValue === 'string' && importedValue.length === 1);\n"
    "let importMissingRejected = false;\n"
    "try { r.importValue('node:os', 'MISSING_EXPORT'); } catch (e) { importMissingRejected = e instanceof TypeError; }\n"
    "check('importValue missing export rejects', importMissingRejected);\n"
    "let importObjectRejected = false;\n"
    "try { r.importValue('node:os', 'constants'); } catch (e) { importObjectRejected = e instanceof TypeError; }\n"
    "check('importValue object export rejects', importObjectRejected);\n"
    "let stress = true;\n"
    "for (let i = 0; i < 20; i++) {\n"
    "  const s = new ShadowRealm();\n"
    "  if (s.evaluate(i + ' * 2') !== i * 2) { stress = false; break; }\n"
    "}\n"
    "check('many realms can be created', stress);\n"
    "globalThis.__shadowResults = out;\n";

int main(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return 1;
  }
  check(jsrt_context_eval(context, "shadowrealm-test.js", realm_script) == 0,
        "ShadowRealm test script evaluated");

  JSContext *ctx = jsrt_context_js(context);
  JSValue results = jsrt_context_eval_value(context, "results.js", "__shadowResults");
  check(JS_IsArray(ctx, results), "results array present");
  if (JS_IsArray(ctx, results)) {
    uint32_t length = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, results, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    check(length > 0, "results array is not empty");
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

  check(jsrt_context_run(context) == 0, "loop runs cleanly after realms");
  jsrt_context_free(context);

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all ShadowRealm tests passed\n");
  return 0;
}
