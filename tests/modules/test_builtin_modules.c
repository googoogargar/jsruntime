/*
 * Builtin module tests: node:path and node:events installed through the
 * generated builtin registry and loaded with require().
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

static const char *const main_source =
    "const results = [];\n"
    "globalThis.__builtinResults = results;\n"
    "const check = (name, cond) => results.push((cond ? 'ok - ' : 'not ok - ') + name);\n"
    "const path = require('node:path');\n"
    "check('path.sep', path.sep === '/');\n"
    "check('path.delimiter', path.delimiter === ':');\n"
    "check('path.posix is self', path.posix === path);\n"
    "check('fs/zlib stream ctors', typeof require('node:fs').ReadStream === 'function' && typeof require('node:fs').WriteStream === 'function' && typeof require('node:zlib').Unzip === 'function' && require('node:zlib').Unzip === require('node:zlib').Inflate);\n"
    "check('constants/cluster builtins', typeof require('node:constants').O_RDONLY === 'number' && typeof require('node:cluster').fork === 'function');\n"
    "const diagnosticChannel = require('node:diagnostics_channel');\n"
    "check('diagnostics_channel', typeof diagnosticChannel.channel === 'function' && typeof diagnosticChannel.subscribe === 'function' && typeof diagnosticChannel.hasSubscribers === 'function');\n"
    "check('path.win32', path.win32 !== undefined && path.win32.sep === '\\\\' && path.win32.delimiter === ';' && path.win32.join('C:\\\\a', 'b') === 'C:\\\\a\\\\b' && path.win32.basename('C:\\\\a\\\\b.txt', '.txt') === 'b');\n"
    "check('path.normalize', path.normalize('/a/b/../c') === '/a/c');\n"
    "check('path.normalize trailing', path.normalize('//a//b//') === '/a/b/');\n"
    "check('path.join', path.join('/a', 'b', '../c') === '/a/c');\n"
    "check('path.join empty', path.join() === '.');\n"
    "check('path.dirname', path.dirname('/a/b/c.txt') === '/a/b');\n"
    "check('path.dirname root', path.dirname('/a') === '/');\n"
    "check('path.basename', path.basename('/a/b/c.txt') === 'c.txt');\n"
    "check('path.basename ext', path.basename('/a/b/c.txt', '.txt') === 'c');\n"
    "check('path.matchesGlob', path.matchesGlob('/a/b.txt', '**/*.txt') === true && path.matchesGlob('/a/b.js', '**/*.txt') === false);\n"
    "check('path.extname', path.extname('/a/b/c.txt') === '.txt');\n"
    "check('path.extname dotfile', path.extname('.bashrc') === '');\n"
    "check('path.extname trailing dot', path.extname('a.') === '.');\n"
    "check('path.isAbsolute', path.isAbsolute('/x') === true && path.isAbsolute('x') === false);\n"
    "check('path.resolve absolute', path.resolve('/a', 'b') === '/a/b');\n"
    "check('path.relative', path.relative('/a/b', '/a/c/d') === '../c/d');\n"
    "const parsed = path.parse('/a/b/c.txt');\n"
    "check('path.parse', parsed.root === '/' && parsed.dir === '/a/b' && parsed.base === 'c.txt' && parsed.ext === '.txt' && parsed.name === 'c');\n"
    "check('path.format', path.format({ dir: '/a', base: 'b.txt' }) === '/a/b.txt');\n"
    "check('path.format root', path.format({ root: '/', name: 'b', ext: '.txt' }) === '/b.txt');\n"
    "const EventEmitter = require('node:events');\n"
    "check('events export is a function', typeof EventEmitter === 'function');\n"
    "check('EventEmitter.EventEmitter', EventEmitter.EventEmitter === EventEmitter);\n"
    "check('events module cached', require('events') === EventEmitter);\n"
    "const emitter = new EventEmitter();\n"
    "let received = null; let thisOk = false;\n"
    "emitter.on('data', function (value) { received = value; thisOk = this === emitter; });\n"
    "check('emit returns true', emitter.emit('data', 42) === true);\n"
    "check('listener receives the argument', received === 42);\n"
    "check('listener this is the emitter', thisOk === true);\n"
    "check('emit unknown event returns false', emitter.emit('nope') === false);\n"
    "let onceCount = 0;\n"
    "emitter.once('once', () => onceCount++);\n"
    "emitter.emit('once'); emitter.emit('once');\n"
    "check('once listener fires once', onceCount === 1);\n"
    "const fn = () => {};\n"
    "emitter.once('raw', fn);\n"
    "check('listeners unwraps once wrappers', emitter.listeners('raw')[0] === fn);\n"
    "check('rawListeners keeps wrappers', emitter.rawListeners('raw')[0] !== fn);\n"
    "check('listenerCount filters by listener', emitter.listenerCount('raw', fn) === 1);\n"
    "emitter.removeListener('raw', fn);\n"
    "check('removeListener by original listener', emitter.listenerCount('raw') === 0);\n"
    "const order = [];\n"
    "emitter.on('p', () => order.push('a'));\n"
    "emitter.prependListener('p', () => order.push('b'));\n"
    "emitter.emit('p');\n"
    "check('prependListener ordering', order.join('') === 'ba');\n"
    "let unhandled = null;\n"
    "try { emitter.emit('error', new Error('boom')); } catch (error) { unhandled = error; }\n"
    "check('unhandled error event throws', unhandled instanceof Error && unhandled.message === 'boom');\n"
    "const handled = [];\n"
    "emitter.on('error', (error) => handled.push(error.message));\n"
    "emitter.emit('error', new Error('handled'));\n"
    "check('error listener handles the error', handled.length === 1 && handled[0] === 'handled');\n"
    "const meta = [];\n"
    "const emitter2 = new EventEmitter();\n"
    "emitter2.on('newListener', (type) => meta.push('new:' + type));\n"
    "emitter2.on('removeListener', (type) => meta.push('remove:' + type));\n"
    "const temp = () => {};\n"
    "emitter2.on('q', temp);\n"
    "emitter2.removeListener('q', temp);\n"
    "check('newListener/removeListener meta events', meta.join(',') === 'new:removeListener,new:q,remove:q');\n"
    "check('eventNames', emitter.eventNames().indexOf('p') !== -1);\n"
    "check('removeAllListeners', emitter.removeAllListeners('p') === emitter && emitter.listenerCount('p') === 0);\n"
    "check('removeAllListeners()', emitter.removeAllListeners() === emitter && emitter.eventNames().length === 0);\n";

int main(void) {
  char directory[] = "/tmp/jsrt-builtins-XXXXXX";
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
  check(context != NULL, "context created with builtin modules installed");
  if (context == NULL) {
    return 1;
  }
  JSContext *ctx = jsrt_context_js(context);

  JSValue exports = jsrt_module_load_main(context, "main.js");
  check(!JS_IsException(exports), "builtin module test main loaded");
  if (JS_IsException(exports)) {
    jsrt_context_dump_exception(context);
  } else {
    JS_FreeValue(ctx, exports);
  }

  JSValue results =
      jsrt_context_eval_value(context, "results.js", "__builtinResults");
  check(JS_IsArray(ctx, results), "builtin module results collected");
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
  printf("all builtin module tests passed\n");
  return 0;
}
