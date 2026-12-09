/*
 * Module system C side: native primitives for the JavaScript loader, the
 * builtin module registry and the main-module entry point.
 */
#define _GNU_SOURCE
#include "internal/module_system.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "quickjs.h"

/* Precompiled js/loader.js. */
extern const uint8_t jsrt_module_loader[];
extern const uint32_t jsrt_module_loader_size;

/* ------------------------------------------------------------------------- */
/* Hidden helpers                                                             */
/* ------------------------------------------------------------------------- */

static int define_hidden(JSContext *ctx, JSValueConst object, const char *name,
                         JSValue value) {
  return JS_DefinePropertyValueStr(
      ctx, object, name, value, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

static JSValue get_hidden(JSContext *ctx, JSValueConst object,
                          const char *name) {
  return JS_GetPropertyStr(ctx, object, name);
}

/* ------------------------------------------------------------------------- */
/* Native primitives exposed to the loader as __jsrt_native                   */
/* ------------------------------------------------------------------------- */

static JSValue native_cwd(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  char buffer[4096];
  if (getcwd(buffer, sizeof(buffer)) == NULL) {
    return JS_ThrowInternalError(ctx, "getcwd failed: %s", strerror(errno));
  }
  return JS_NewString(ctx, buffer);
}

static JSValue native_stat_kind(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_NewInt32(ctx, 0);
  }
  const char *path = JS_ToCString(ctx, argv[0]);
  if (path == NULL) {
    return JS_EXCEPTION;
  }
  struct stat info;
  int kind = 0;
  if (stat(path, &info) == 0) {
    if (S_ISREG(info.st_mode)) {
      kind = 1;
    } else if (S_ISDIR(info.st_mode)) {
      kind = 2;
    }
  }
  JS_FreeCString(ctx, path);
  return JS_NewInt32(ctx, kind);
}

static JSValue native_read_file(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_NULL;
  }
  const char *path = JS_ToCString(ctx, argv[0]);
  if (path == NULL) {
    return JS_EXCEPTION;
  }
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  JS_FreeCString(ctx, path);
  if (fd < 0) {
    return JS_NULL;
  }
  struct stat info;
  if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0) {
    close(fd);
    return JS_NULL;
  }
  size_t size = (size_t)info.st_size;
  char *data = malloc(size + 1);
  if (data == NULL) {
    close(fd);
    return JS_ThrowOutOfMemory(ctx);
  }
  size_t done = 0;
  while (done < size) {
    ssize_t n = read(fd, data + done, size - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      free(data);
      close(fd);
      return JS_NULL;
    }
    if (n == 0) {
      break;
    }
    done += (size_t)n;
  }
  close(fd);
  data[done] = '\0';
  JSValue result = JS_NewStringLen(ctx, data, done);
  free(data);
  return result;
}

/* Wrap module source in a CommonJS function and compile it. */
static JSValue native_compile_module(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "compileModule requires (filename, source)");
  }
  const char *filename = JS_ToCString(ctx, argv[0]);
  size_t source_length = 0;
  const char *source = JS_ToCStringLen(ctx, &source_length, argv[1]);
  if (filename == NULL || source == NULL) {
    if (filename != NULL) {
      JS_FreeCString(ctx, filename);
    }
    return JS_EXCEPTION;
  }

  static const char prefix[] =
      "(function (exports, require, module, __filename, __dirname) {";
  static const char suffix[] = "\n})";
  const size_t prefix_length = sizeof(prefix) - 1;
  const size_t suffix_length = sizeof(suffix) - 1;
  char *wrapped = malloc(prefix_length + source_length + suffix_length + 1);
  if (wrapped == NULL) {
    JS_FreeCString(ctx, filename);
    JS_FreeCString(ctx, source);
    return JS_ThrowOutOfMemory(ctx);
  }
  memcpy(wrapped, prefix, prefix_length);
  memcpy(wrapped + prefix_length, source, source_length);
  memcpy(wrapped + prefix_length + source_length, suffix, suffix_length + 1);

  /* Strip a leading shebang (Node.js does the same). */
  if (source_length >= 2 && wrapped[prefix_length] == '#' &&
      wrapped[prefix_length + 1] == '!') {
    wrapped[prefix_length] = '/';
    wrapped[prefix_length + 1] = '/';
  }

  JSValue wrapper =
      JS_Eval(ctx, wrapped, prefix_length + source_length + suffix_length,
              filename, JS_EVAL_TYPE_GLOBAL);
  free(wrapped);
  JS_FreeCString(ctx, filename);
  JS_FreeCString(ctx, source);
  if (JS_IsException(wrapper)) {
    return wrapper;
  }
  if (!JS_IsFunction(ctx, wrapper)) {
    JS_FreeValue(ctx, wrapper);
    return JS_ThrowInternalError(ctx, "module wrapper did not evaluate to a function");
  }
  return wrapper;
}

static JSValue make_native_object(JSContext *ctx) {
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    return native;
  }
  define_hidden(ctx, native, "cwd",
                JS_NewCFunction(ctx, native_cwd, "cwd", 0));
  define_hidden(ctx, native, "statKind",
                JS_NewCFunction(ctx, native_stat_kind, "statKind", 1));
  define_hidden(ctx, native, "readFile",
                JS_NewCFunction(ctx, native_read_file, "readFile", 1));
  define_hidden(ctx, native, "compileModule",
                JS_NewCFunction(ctx, native_compile_module, "compileModule", 2));
  return native;
}

/* ------------------------------------------------------------------------- */
/* Installation                                                               */
/* ------------------------------------------------------------------------- */

int jsrt_module_install(jsrt_context_t *context) {
  if (context == NULL) {
    return -1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);

  /* Idempotent: the native object is the marker. */
  JSValue existing = get_hidden(ctx, global, "__jsrt_native");
  if (JS_IsObject(existing)) {
    JS_FreeValue(ctx, existing);
    JS_FreeValue(ctx, global);
    return 0;
  }
  JS_FreeValue(ctx, existing);

  JSValue native = make_native_object(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  define_hidden(ctx, global, "__jsrt_native", native);

  JSValue builtins = JS_NewObject(ctx);
  if (JS_IsException(builtins)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  define_hidden(ctx, global, "__jsrt_builtins", builtins);

  JSValue loader = JS_ReadObject(ctx, jsrt_module_loader, jsrt_module_loader_size,
                                 JS_READ_OBJ_BYTECODE);
  if (JS_IsException(loader)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  JSValue result = JS_EvalFunction(ctx, loader);
  JS_FreeValue(ctx, global);
  if (JS_IsException(result)) {
    return -1;
  }
  JS_FreeValue(ctx, result);
  return 0;
}

int jsrt_module_register_builtin(jsrt_context_t *context, const char *name,
                                 JSValue exports) {
  if (context == NULL || name == NULL) {
    return -1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue builtins = get_hidden(ctx, global, "__jsrt_builtins");
  JS_FreeValue(ctx, global);
  if (!JS_IsObject(builtins)) {
    JS_FreeValue(ctx, builtins);
    return -1;
  }
  int rc = JS_SetPropertyStr(ctx, builtins, name, JS_DupValue(ctx, exports));
  JS_FreeValue(ctx, builtins);
  return rc < 0 ? -1 : 0;
}

JSValue jsrt_module_load_main(jsrt_context_t *context, const char *filename) {
  if (context == NULL || filename == NULL) {
    return JS_EXCEPTION;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue load_main = get_hidden(ctx, global, "__jsrt_module_load_main");
  JS_FreeValue(ctx, global);
  if (!JS_IsFunction(ctx, load_main)) {
    JS_FreeValue(ctx, load_main);
    return JS_ThrowInternalError(ctx, "module system is not installed");
  }
  JSValue argument = JS_NewString(ctx, filename);
  if (JS_IsException(argument)) {
    JS_FreeValue(ctx, load_main);
    return argument;
  }
  JSValue result = JS_Call(ctx, load_main, JS_UNDEFINED, 1, &argument);
  JS_FreeValue(ctx, argument);
  JS_FreeValue(ctx, load_main);
  return result;
}

/* ------------------------------------------------------------------------- */
/* Builtin modules                                                            */
/* ------------------------------------------------------------------------- */

/* Resolve a builtin name from a request, accepting "node:x", "x" and "x"
 * when the registry stores "node:x". */
static JSValue lookup_builtin(JSContext *ctx, JSValueConst builtins,
                              const char *request) {
  JSValue result = JS_GetPropertyStr(ctx, builtins, request);
  if (!JS_IsUndefined(result)) {
    return result;
  }
  JS_FreeValue(ctx, result);
  if (strncmp(request, "node:", 5) == 0) {
    return JS_GetPropertyStr(ctx, builtins, request + 5);
  }
  size_t length = strlen(request) + 6;
  char *prefixed = malloc(length);
  if (prefixed == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  snprintf(prefixed, length, "node:%s", request);
  result = JS_GetPropertyStr(ctx, builtins, prefixed);
  free(prefixed);
  return result;
}

static JSValue builtin_require(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "require() requires a module name");
  }
  const char *request = JS_ToCString(ctx, argv[0]);
  if (request == NULL) {
    return JS_EXCEPTION;
  }
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue builtins = JS_GetPropertyStr(ctx, global, "__jsrt_builtins");
  JS_FreeValue(ctx, global);
  if (!JS_IsObject(builtins)) {
    JS_FreeValue(ctx, builtins);
    JS_FreeCString(ctx, request);
    return JS_ThrowInternalError(ctx, "builtin module registry is missing");
  }
  JSValue exports = lookup_builtin(ctx, builtins, request);
  JS_FreeValue(ctx, builtins);
  if (JS_IsException(exports)) {
    JS_FreeCString(ctx, request);
    return exports;
  }
  if (JS_IsUndefined(exports)) {
    JS_FreeValue(ctx, exports);
    JSValue error = JS_ThrowTypeError(ctx, "Cannot find module '%s'", request);
    JS_FreeCString(ctx, request);
    return error;
  }
  JS_FreeCString(ctx, request);
  return exports;
}

int jsrt_builtin_module_register(jsrt_context_t *context, const char *name,
                                 const uint8_t *bytecode,
                                 uint32_t bytecode_size) {
  if (context == NULL || name == NULL || bytecode == NULL) {
    return -1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue object = JS_ReadObject(ctx, bytecode, bytecode_size,
                                 JS_READ_OBJ_BYTECODE);
  if (JS_IsException(object)) {
    return -1;
  }
  JSValue wrapper = JS_EvalFunction(ctx, object);
  if (JS_IsException(wrapper)) {
    return -1;
  }
  if (!JS_IsFunction(ctx, wrapper)) {
    JS_FreeValue(ctx, wrapper);
    return -1;
  }

  JSValue exports = JS_NewObject(ctx);
  JSValue module = JS_NewObject(ctx);
  JSValue module_id = JS_NewString(ctx, name);
  JSValue module_filename = JS_NewString(ctx, name);
  JSValue module_children = JS_NewArray(ctx);
  JS_SetPropertyStr(ctx, module, "id", module_id);
  JS_SetPropertyStr(ctx, module, "filename", module_filename);
  JS_SetPropertyStr(ctx, module, "exports", JS_DupValue(ctx, exports));
  JS_SetPropertyStr(ctx, module, "loaded", JS_FALSE);
  JS_SetPropertyStr(ctx, module, "children", module_children);

  JSValue args[5];
  args[0] = exports;
  args[1] = JS_NewCFunction(ctx, builtin_require, "require", 1);
  args[2] = module;
  args[3] = JS_NewString(ctx, name);
  args[4] = JS_NewString(ctx, ".");
  JSValue result = JS_Call(ctx, wrapper, exports, 5, args);
  /* args[2] (module) is used below to read the final exports. */
  JS_FreeValue(ctx, args[0]);
  JS_FreeValue(ctx, args[1]);
  JS_FreeValue(ctx, args[3]);
  JS_FreeValue(ctx, args[4]);
  JS_FreeValue(ctx, wrapper);
  if (JS_IsException(result)) {
    JS_FreeValue(ctx, module);
    return -1;
  }
  JS_FreeValue(ctx, result);

  JSValue final_exports = JS_GetPropertyStr(ctx, module, "exports");
  JS_FreeValue(ctx, module);
  if (JS_IsException(final_exports)) {
    return -1;
  }
  int rc = jsrt_module_register_builtin(context, name, final_exports);
  JS_FreeValue(ctx, final_exports);
  return rc;
}
