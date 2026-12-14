/*
 * node:url tests: WHATWG URL parsing/components, setters, URLSearchParams
 * linkage, helpers and ada-backed behaviour.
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
    "globalThis.__urlResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const { URL, URLSearchParams, urlToHttpOptions, pathToFileURL, fileURLToPath, domainToASCII } = require('node:url');\n"
    "const url = new URL('https://user:pass@example.com:8443/a/b?x=1&y=2#frag');\n"
    "check('href', url.href === 'https://user:pass@example.com:8443/a/b?x=1&y=2#frag');\n"
    "check('origin', url.origin === 'https://example.com:8443');\n"
    "check('protocol', url.protocol === 'https:');\n"
    "check('username', url.username === 'user');\n"
    "check('password', url.password === 'pass');\n"
    "check('host', url.host === 'example.com:8443');\n"
    "check('hostname', url.hostname === 'example.com');\n"
    "check('port', url.port === '8443');\n"
    "check('pathname', url.pathname === '/a/b');\n"
    "check('search', url.search === '?x=1&y=2');\n"
    "check('hash', url.hash === '#frag');\n"
    "check('toString and toJSON', url.toString() === url.href && JSON.stringify(url) === JSON.stringify(url.href));\n"
    "check('relative resolution', new URL('../c', 'https://example.com/a/b').href === 'https://example.com/c');\n"
    "let invalid = null;\n"
    "try { new URL('not a url'); } catch (error) { invalid = error; }\n"
    "check('invalid URL throws TypeError', invalid instanceof TypeError && invalid.code === 'ERR_INVALID_URL');\n"
    "check('URL.canParse', URL.canParse('https://x') === true && URL.canParse('nope') === false);\n"
    "const objectUrl = URL.createObjectURL(new Blob(['x']));\n"
    "check('URL.createObjectURL', objectUrl.indexOf('blob:jsruntime/') === 0 && typeof URL.revokeObjectURL === 'function');\n"
    "URL.revokeObjectURL(objectUrl);\n"
    "check('URL.parse', URL.parse('https://x').href === 'https://x/' && URL.parse('nope') === null);\n"
    "const legacyUrl = require('node:url');\n"
    "const legacyParsed = legacyUrl.parse('http://user:pass@example.com:8080/p?x=1#f');\n"
    "check('url.parse fields', legacyParsed.protocol === 'http:' && legacyParsed.auth === 'user:pass' && legacyParsed.host === 'example.com:8080' && legacyParsed.hostname === 'example.com' && legacyParsed.port === '8080' && legacyParsed.pathname === '/p' && legacyParsed.search === '?x=1' && legacyParsed.hash === '#f' && legacyParsed.query === 'x=1');\n"
    "check('url.parse query object', legacyUrl.parse('/p?a=1&b=2', true).query.a === '1');\n"
    "check('url.format', legacyUrl.format(legacyParsed) === 'http://user:pass@example.com:8080/p?x=1#f');\n"
    "check('url.resolve', legacyUrl.resolve('/a/b', '../c') === '/c' && legacyUrl.resolve('http://x/a/b', '../c') === 'http://x/c');\n"
    "check('url.resolveObject', legacyUrl.resolveObject('/a/b', '../c').pathname === '/c');\n"
    "url.protocol = 'http:';\n"
    "check('protocol setter', url.href === 'http://user:pass@example.com:8443/a/b?x=1&y=2#frag');\n"
    "url.pathname = '/x';\n"
    "check('pathname setter', url.href === 'http://user:pass@example.com:8443/x?x=1&y=2#frag');\n"
    "url.search = '?a=b';\n"
    "check('search setter', url.href === 'http://user:pass@example.com:8443/x?a=b#frag');\n"
    "url.hash = '#z';\n"
    "check('hash setter', url.href === 'http://user:pass@example.com:8443/x?a=b#z');\n"
    "url.hostname = 'other.org';\n"
    "check('hostname setter', url.href === 'http://user:pass@other.org:8443/x?a=b#z');\n"
    "url.port = '9000';\n"
    "check('port setter', url.href === 'http://user:pass@other.org:9000/x?a=b#z');\n"
    "url.port = '';\n"
    "check('empty port setter', url.href === 'http://user:pass@other.org/x?a=b#z');\n"
    "url.href = 'https://example.com/next?k=v';\n"
    "check('href setter reparses', url.origin === 'https://example.com' && url.pathname === '/next');\n"
    "const linked = new URL('https://example.com/?a=1&b=2');\n"
    "check('searchParams get', linked.searchParams.get('a') === '1' && linked.searchParams.get('missing') === null);\n"
    "linked.searchParams.set('a', '9');\n"
    "check('searchParams mutation updates href', linked.href === 'https://example.com/?a=9&b=2');\n"
    "linked.search = '?q=z';\n"
    "check('search setter resets searchParams', linked.searchParams.get('q') === 'z' && linked.searchParams.get('a') === null);\n"
    "linked.searchParams.append('r', 'x y');\n"
    "check('searchParams append encoding', linked.search === '?q=z&r=x+y');\n"
    "const params = new URLSearchParams('a=1&b=hello+world&a=3');\n"
    "check('params parse', params.get('a') === '1' && params.getAll('a').join(',') === '1,3' && params.size === 3);\n"
    "check('params toString', params.toString() === 'a=1&b=hello+world&a=3');\n"
    "params.append('c', 'x y');\n"
    "params.sort();\n"
    "check('params sort', params.toString() === 'a=1&a=3&b=hello+world&c=x+y');\n"
    "const dupes = new URLSearchParams('k=1&k=2&k=3');\n"
    "dupes.delete('k', '2');\n"
    "check('params delete with value', dupes.getAll('k').join(',') === '1,3');\n"
    "dupes.set('k', '9');\n"
    "check('params set replaces all', dupes.getAll('k').join(',') === '9');\n"
    "check('params has', dupes.has('k') === true && dupes.has('k', '9') === true && dupes.has('k', '1') === false);\n"
    "const iterated = [];\n"
    "new URLSearchParams('x=1&y=2').forEach((value, name) => iterated.push(name + '=' + value));\n"
    "check('params forEach', iterated.join(',') === 'x=1,y=2');\n"
    "check('params iterable', Array.from(new URLSearchParams('x=1&y=2')).map((pair) => pair.join(':')).join(',') === 'x:1,y:2');\n"
    "check('params keys/values', Array.from(new URLSearchParams('x=1&y=2').keys()).join(',') === 'x,y' && Array.from(new URLSearchParams('x=1&y=2').values()).join(',') === '1,2');\n"
    "check('params object init', new URLSearchParams({ a: '1', b: '2' }).toString() === 'a=1&b=2');\n"
    "check('params array init', new URLSearchParams([['a', '1'], ['b', '2']]).toString() === 'a=1&b=2');\n"
    "check('params malformed decoding', new URLSearchParams('a=%E0%A4%A').get('a') === '\\ufffd%A');\n"
    "const httpOptions = urlToHttpOptions(new URL('https://u:p@example.com:8080/a?b=1#c'));\n"
    "check('urlToHttpOptions', httpOptions.protocol === 'https:' && httpOptions.hostname === 'example.com' && httpOptions.port === 8080 && httpOptions.path === '/a?b=1' && httpOptions.auth === 'u:p' && httpOptions.hash === '#c' && httpOptions.host === 'example.com:8080' && httpOptions.method === 'GET' && typeof httpOptions.headers === 'object');\n"
    "const fileUrl = pathToFileURL('/a/b c');\n"
    "check('pathToFileURL', fileUrl.href === 'file:///a/b%20c');\n"
    "check('fileURLToPath', fileURLToPath('file:///a/b%20c') === '/a/b c' && fileURLToPath(fileUrl) === '/a/b c');\n"
    "let schemeError = null;\n"
    "try { fileURLToPath('https://x'); } catch (error) { schemeError = error; }\n"
    "check('fileURLToPath scheme error', schemeError !== null && schemeError.code === 'ERR_INVALID_URL_SCHEME');\n"
    "check('domainToASCII', domainToASCII('münchen.de') === 'xn--mnchen-3ya.de');\n";

int main(void) {
  char directory[] = "/tmp/jsrt-url-XXXXXX";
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
  check(!jsrt_module_is_builtin_loaded(context, "node:url"), "url starts unloaded");
  JSContext *ctx = jsrt_context_js(context);
  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "url test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }
  check(jsrt_module_is_builtin_loaded(context, "node:url"), "url loaded on demand");
  check(jsrt_context_run(context) == 0, "url test loop ran");

  JSValue results = jsrt_context_eval_value(context, "results.js", "__urlResults");
  check(JS_IsArray(ctx, results), "url results collected");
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
  printf("all url tests passed\n");
  return 0;
}
