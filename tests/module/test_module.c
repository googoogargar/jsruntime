/*
 * Module system tests: CommonJS resolution, cache, circular dependencies,
 * package.json main, node_modules lookup, JSON modules, builtin registry and
 * error codes.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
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

static void write_file(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    fprintf(stderr, "cannot create %s: %s\n", path, strerror(errno));
    exit(2);
  }
  fputs(content, file);
  fclose(file);
}

static void make_dir(const char *path) {
  if (mkdir(path, 0777) != 0 && errno != EEXIST) {
    fprintf(stderr, "cannot create directory %s: %s\n", path, strerror(errno));
    exit(2);
  }
}

static void make_dirs(char *path) {
  for (char *p = path + 1; *p != '\0'; p++) {
    if (*p == '/') {
      *p = '\0';
      make_dir(path);
      *p = '/';
    }
  }
  make_dir(path);
}

static const char *const main_module_source =
    "const results = [];\n"
    "globalThis.__moduleResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const a = require('./a');\n"
    "check('relative require', a.answer === 42);\n"
    "check('this === module.exports', a.sawThis === true);\n"
    "const b = require('./b');\n"
    "check('require from a nested module', b.sum === 43);\n"
    "check('__filename is absolute', b.filename.charCodeAt(0) === 47 && b.filename.slice(-3) === '.js');\n"
    "check('__dirname is a directory', typeof b.dirname === 'string' && b.dirname.length > 1);\n"
    "check('module cache returns the same instance', require('./a') === a);\n"
    "check('json module', require('./data.json').value === 7);\n"
    "check('directory index.js', require('./sub') === 'sub-index');\n"
    "check('package.json main', require('./pkg') === 'pkg-main');\n"
    "check('node_modules lookup', require('dep') === 'dep');\n"
    "check('extension probing prefers .js', require('./ext/probe') === 'probe-js');\n"
    "const c1 = require('./circular/c1');\n"
    "check('circular dependency partial exports', c1.first === 1 && c1.second === 2);\n"
    "const builtin = require('node:test-builtin');\n"
    "check('node: builtin resolves', builtin !== null && builtin.value === 9);\n"
    "check('bare builtin resolves to the same exports', require('test-builtin') === builtin);\n"
    "const resolvedA = require.resolve('./a');\n"
    "check('require.resolve returns an absolute path', resolvedA.charCodeAt(0) === 47 && resolvedA.slice(-3) === '.js');\n"
    "check('require.resolve builtin', require.resolve('node:test-builtin') === 'node:test-builtin');\n"
    "check('require.cache is populated', require.cache[require.resolve('./a')] !== undefined);\n"
    "check('require.main is the main module', require.main === module);\n"
    "const moduleBuiltin = require('node:module');\n"
    "check('require.extensions', typeof require.extensions === 'object' && typeof require.extensions['.js'] === 'function' && moduleBuiltin._extensions === require.extensions);\n"
    "const hookPath = __dirname + '/hooked-test.hook';\n"
    "require('node:fs').writeFileSync(hookPath, 'ignored');\n"
    "require.extensions['.hook'] = function (mod, filename) { mod.exports = { hooked: filename }; };\n"
    "const hookedModule = require(hookPath);\n"
    "check('custom require.extensions handler', hookedModule.hooked === hookPath);\n"
    "const fixtureDir = __dirname + '/pkg/node_modules/fixture';\n"
    "require('node:fs').mkdirSync(fixtureDir, { recursive: true });\n"
    "require('node:fs').writeFileSync(fixtureDir + '/package.json', JSON.stringify({ name: 'fixture' }));\n"
    "const foundPackage = moduleBuiltin.findPackageJSON('fixture', __dirname + '/pkg/index.js');\n"
    "check('module.findPackageJSON', typeof foundPackage === 'string' && foundPackage.endsWith('/fixture/package.json'));\n"
    "moduleBuiltin.registerHooks({\n"
    "  resolve(specifier, context, next) { return specifier === '@registered-path' ? { url: 'node:path' } : next(specifier); },\n"
    "  load(url, context, next) { return url === '@loaded-source' ? { format: 'commonjs', source: 'module.exports = { loaded: true };' } : next(); },\n"
    "});\n"
    "check('registerHooks resolve', require('@registered-path').basename('/a/b') === 'b');\n"
    "check('registerHooks load', require('@loaded-source').loaded === true);\n"
    "const hookCalls = [];\n"
    "moduleBuiltin.registerHooks({\n"
    "  resolve(specifier, context, next) { hookCalls.push(specifier); return next(specifier, context); },\n"
    "  resolveHook(specifier, context, next) { hookCalls.push('rh:' + specifier); return next(specifier, context); },\n"
    "});\n"
    "require('./a.js');\n"
    "check('registerHooks called on require', hookCalls.indexOf('./a.js') !== -1);\n"
    "check('Module.register', typeof moduleBuiltin.register === 'function');\n"
    "check('source map API', typeof moduleBuiltin.findSourceMap === 'function' && moduleBuiltin.findSourceMap(__filename) === undefined && typeof moduleBuiltin.setSourceMapsEnabled === 'function');\n"
    "check('Module.globalPaths', Array.isArray(moduleBuiltin.globalPaths));\n"
    "process.env.NODE_PATH = __dirname + '/globalmods';\n"
    "check('NODE_PATH lookup', require('gmod') === 'gmod');\n"
    "const canonicalRequire = moduleBuiltin.createRequire(__filename);\n"
    "check('createRequire path forms', typeof canonicalRequire === 'function' && typeof canonicalRequire.resolve === 'function' && typeof canonicalRequire('./a.js') === 'object' && typeof canonicalRequire(require('node:path').join(__dirname, 'a.js')) === 'object');\n"
    "const lookupPaths = moduleBuiltin._nodeModulePaths('/a/b/c');\n"
    "check('Module._nodeModulePaths', lookupPaths[0] === '/a/b/c/node_modules' && lookupPaths.indexOf('/a/node_modules') !== -1 && lookupPaths[lookupPaths.length - 1] === '/node_modules');\n"
    "check('require.resolve.paths', Array.isArray(require.resolve.paths('some-package')) && require.resolve.paths('node:fs') === null);\n"
    "check('builtin subpaths', require('node:timers/promises') === require('timers/promises') && typeof require('util/types').isDate === 'function' && require('path/posix') === require('path') && typeof require('assert/strict').strict === 'function' && require('dns/promises') === require('dns').promises);\n"
    "check('module.isBuiltin subpaths', moduleBuiltin.isBuiltin('timers/promises') === true && moduleBuiltin.builtinModules.indexOf('timers/promises') !== -1);\n"
    "check('module.id equals filename', module.id === __filename);\n"
    "check('module.loaded is false while executing', module.loaded === false);\n"
    "check('module.children recorded', module.children.length > 0);\n"
    "check('child module parent is the main module', require.cache[require.resolve('./a')].parent === module);\n"
    "let missing = null;\n"
    "try { require('./does-not-exist'); } catch (error) { missing = error; }\n"
    "check('missing module error code', missing !== null && missing.code === 'MODULE_NOT_FOUND');\n"
    "globalThis.__moduleMainInfo = { filename: __filename, dirname: __dirname, mainIsModule: require.main === module };\n"
    "module.exports = 'main';\n";

int main(void) {
  char directory[] = "/tmp/jsrt-module-XXXXXX";
  if (mkdtemp(directory) == NULL) {
    fprintf(stderr, "mkdtemp failed: %s\n", strerror(errno));
    return 2;
  }
  char path[4096];
  char original_cwd[4096];
  if (getcwd(original_cwd, sizeof(original_cwd)) == NULL) {
    return 2;
  }

  struct {
    const char *name;
    const char *content;
  } files[] = {
      {"a.js",
       "exports.answer = 42;\nexports.sawThis = this === module.exports;\n"},
      {"b.js",
       "const a = require('./a');\n"
       "module.exports = { sum: a.answer + 1, filename: __filename, dirname: __dirname };\n"},
      {"data.json", "{\"name\":\"data\",\"value\":7}\n"},
      {"sub/index.js", "module.exports = 'sub-index';\n"},
      {"pkg/package.json", "{\"name\":\"pkg\",\"main\":\"lib/entry.js\"}\n"},
      {"pkg/lib/entry.js", "module.exports = 'pkg-main';\n"},
      {"node_modules/dep/package.json", "{\"name\":\"dep\",\"main\":\"main.js\"}\n"},
      {"node_modules/dep/main.js", "module.exports = require('./inner');\n"},
      {"node_modules/dep/inner.js", "module.exports = 'dep';\n"},
      {"circular/c1.js",
       "exports.first = 1;\nconst c2 = require('./c2');\nexports.second = c2.value;\n"},
      {"circular/c2.js",
       "const c1 = require('./c1');\nexports.value = c1.first + 1;\n"},
      {"ext/probe.js", "module.exports = 'probe-js';\n"},
      {"ext/probe.json", "{\"probe\":\"json\"}\n"},
      {"bad.js", "function (\n"},
      {"globalmods/gmod.js", "module.exports = 'gmod';\n"},
      {"main.js", main_module_source},
      {"shebang.js", "#!/usr/bin/env node\nmodule.exports = 'shebang';\n"},
  };
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
    snprintf(path, sizeof(path), "%s/%s", directory, files[i].name);
    char parent[4096];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    if (slash != NULL) {
      *slash = '\0';
      make_dirs(parent);
    }
    write_file(path, files[i].content);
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

  JSValue builtin = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, builtin, "value", JS_NewInt32(ctx, 9));
  check(jsrt_module_register_builtin(context, "node:test-builtin", builtin) == 0,
        "builtin module registered");
  JS_FreeValue(ctx, builtin);

  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "main module loaded");
  if (!JS_IsException(exports)) {
    check(JS_IsString(exports), "main module exports a string");
    const char *text = JS_ToCString(ctx, exports);
    check(text != NULL && strcmp(text, "main") == 0, "main module exports its value");
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, exports);
  } else {
    jsrt_context_dump_exception(context);
  }

  JSValue results = jsrt_context_eval_value(context, "results.js", "__moduleResults");
  check(JS_IsArray(ctx, results), "module results collected");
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

  /* Entry metadata exposed to the main module. */
  JSValue info = jsrt_context_eval_value(context, "info.js", "__moduleMainInfo");
  if (JS_IsObject(info)) {
    JSValue filename = JS_GetPropertyStr(ctx, info, "filename");
    const char *filename_text = JS_ToCString(ctx, filename);
    check(filename_text != NULL && strstr(filename_text, "main.js") != NULL,
          "main module __filename");
    if (filename_text != NULL) {
      JS_FreeCString(ctx, filename_text);
    }
    JS_FreeValue(ctx, filename);
    JSValue main_is_module = JS_GetPropertyStr(ctx, info, "mainIsModule");
    check(JS_ToBool(ctx, main_is_module) == 1, "require.main === module inside main");
    JS_FreeValue(ctx, main_is_module);
  } else {
    check(false, "main module metadata present");
  }
  JS_FreeValue(ctx, info);

  /* A shebang line is ignored, as in Node.js. */
  JSValue shebang = jsrt_module_load_main(context, "shebang.js");
  if (!JS_IsException(shebang)) {
    const char *text = JS_ToCString(ctx, shebang);
    check(text != NULL && strcmp(text, "shebang") == 0, "shebang line stripped");
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, shebang);
  } else {
    check(false, "shebang module loads");
    jsrt_context_dump_exception(context);
  }

  /* Missing entry module. */
  JSValue missing = jsrt_module_load_main(context, "missing-entry.js");
  check(JS_IsException(missing), "missing entry raises an exception");
  if (JS_IsException(missing)) {
    JSValue exception = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exception);
    check(message != NULL && strstr(message, "Cannot find module") != NULL,
          "missing entry error message");
    if (message != NULL) {
      JS_FreeCString(ctx, message);
    }
    JS_FreeValue(ctx, exception);
  }

  /* Syntax error in a module. */
  JSValue bad = jsrt_module_load_main(context, "bad.js");
  check(JS_IsException(bad), "syntax error raises an exception");
  if (JS_IsException(bad)) {
    JSValue exception = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exception);
    check(message != NULL && strstr(message, "SyntaxError") != NULL,
          "syntax error message mentions SyntaxError");
    if (message != NULL) {
      JS_FreeCString(ctx, message);
    }
    JS_FreeValue(ctx, exception);
  }

  check(jsrt_context_run(context) == 0, "loop runs cleanly");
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
  printf("all module system tests passed\n");
  return 0;
}
