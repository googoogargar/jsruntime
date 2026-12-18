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
#include "internal/esm_loader.h"
#include "internal/builtin_module.h"
#include "quickjs.h"

/* Precompiled js/loader.js. */
extern const uint8_t jsrt_module_loader[];
extern const uint32_t jsrt_module_loader_size;
extern const uint32_t jsrt_module_loader_size;

typedef struct {
  char *name; /* canonical, e.g. "node:events" */
  jsrt_builtin_provider_fn load;
  bool loaded;
} builtin_provider_t;

typedef struct {
  jsrt_context_t *context;
  builtin_provider_t *items;
  size_t count;
  size_t cap;
} builtin_provider_list_t;

/* Providers are per-context; the runtime is single threaded, so a plain list
 * is sufficient. Freed by the context cleanup hook. */
static builtin_provider_list_t *provider_lists;
static size_t provider_list_count;

static builtin_provider_list_t *provider_list_for(jsrt_context_t *context,
                                                  bool create);
static builtin_provider_t *find_provider(jsrt_context_t *context,
                                         const char *request);
static void providers_cleanup(void *arg);
static JSValue native_is_builtin(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv);
static JSValue native_load_builtin(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv);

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

static JSValue native_load_esm(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "loadEsm requires a filename");
  }
  const char *filename = JS_ToCString(ctx, argv[0]);
  if (filename == NULL) {
    return JS_EXCEPTION;
  }
  jsrt_context_t *context = jsrt_context_owner(ctx);
  JSValue result = jsrt_esm_load(context, filename);
  JS_FreeCString(ctx, filename);
  return result;
}

static JSValue native_read_file_buffer(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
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
  uint8_t *data = malloc(size != 0 ? size : 1);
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
  JSValue result = JS_NewArrayBufferCopy(ctx, data, done);
  free(data);
  return result;
}

static JSValue native_realpath(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) return JS_UNDEFINED;
  const char *path = JS_ToCString(ctx, argv[0]);
  if (path == NULL) return JS_EXCEPTION;
  char *resolved = realpath(path, NULL);
  JSValue result = resolved != NULL
      ? JS_NewString(ctx, resolved) : JS_UNDEFINED;
  if (resolved != NULL) free(resolved);
  JS_FreeCString(ctx, path);
  return result;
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
  define_hidden(ctx, native, "realpath",
                JS_NewCFunction(ctx, native_realpath, "realpath", 1));
  define_hidden(ctx, native, "statKind",
                JS_NewCFunction(ctx, native_stat_kind, "statKind", 1));
  define_hidden(ctx, native, "readFile",
                JS_NewCFunction(ctx, native_read_file, "readFile", 1));
  define_hidden(ctx, native, "loadEsm",
                JS_NewCFunction(ctx, native_load_esm, "loadEsm", 1));
  define_hidden(ctx, native, "readFileBuffer",
                JS_NewCFunction(ctx, native_read_file_buffer, "readFileBuffer", 1));
  define_hidden(ctx, native, "compileModule",
                JS_NewCFunction(ctx, native_compile_module, "compileModule", 2));
  define_hidden(ctx, native, "isBuiltin",
                JS_NewCFunction(ctx, native_is_builtin, "isBuiltin", 1));
  define_hidden(ctx, native, "loadBuiltin",
                JS_NewCFunction(ctx, native_load_builtin, "loadBuiltin", 1));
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
  extern const uint8_t jsrt_module_builtin[];
  extern const uint32_t jsrt_module_builtin_size;
  if (jsrt_builtin_module_register(context, "node:module", jsrt_module_builtin,
                                   jsrt_module_builtin_size) != 0) {
    return -1;
  }
  jsrt_context_add_cleanup(context, providers_cleanup, context);
  return 0;
}

int jsrt_module_register_provider(jsrt_context_t *context, const char *name,
                                  jsrt_builtin_provider_fn load) {
  if (context == NULL || name == NULL || load == NULL) {
    return -1;
  }
  builtin_provider_list_t *list = provider_list_for(context, true);
  if (list == NULL) {
    return -1;
  }
  if (list->count == list->cap) {
    size_t cap = list->cap != 0 ? list->cap * 2 : 8;
    builtin_provider_t *grown = realloc(list->items, cap * sizeof(*grown));
    if (grown == NULL) {
      return -1;
    }
    list->items = grown;
    list->cap = cap;
  }
  char *copy = strdup(name);
  if (copy == NULL) {
    return -1;
  }
  list->items[list->count].name = copy;
  list->items[list->count].load = load;
  list->items[list->count].loaded = false;
  list->count++;
  return 0;
}

bool jsrt_module_is_builtin_loaded(jsrt_context_t *context, const char *name) {
  if (context == NULL || name == NULL) {
    return false;
  }
  builtin_provider_t *provider = find_provider(context, name);
  return provider != NULL && provider->loaded;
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

static JSValue call_hidden(JSContext *ctx, JSValueConst global,
                           const char *name) {
  JSValue function = get_hidden(ctx, global, name);
  if (!JS_IsFunction(ctx, function)) {
    JS_FreeValue(ctx, function);
    return JS_ThrowInternalError(ctx, "module system helper is not installed");
  }
  JSValue result = JS_Call(ctx, function, JS_UNDEFINED, 0, NULL);
  JS_FreeValue(ctx, function);
  return result;
}

JSValue jsrt_module_load_transform_main(jsrt_context_t *context,
                                       const char *filename) {
  if (context == NULL || filename == NULL) {
    return JS_EXCEPTION;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue begun = call_hidden(ctx, global, "__jsrt_module_begin_transform");
  if (JS_IsException(begun)) {
    JS_FreeValue(ctx, global);
    return begun;
  }
  JS_FreeValue(ctx, begun);
  JSValue result = jsrt_module_load_main(context, filename);
  JSValue ended = call_hidden(ctx, global, "__jsrt_module_end_transform");
  JS_FreeValue(ctx, global);
  if (JS_IsException(ended)) {
    if (!JS_IsException(result)) {
      JS_FreeValue(ctx, result);
      return ended;
    }
    JS_FreeValue(ctx, ended);
  } else {
    JS_FreeValue(ctx, ended);
  }
  return result;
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


static builtin_provider_list_t *provider_list_for(jsrt_context_t *context,
                                                  bool create) {
  for (size_t i = 0; i < provider_list_count; i++) {
    if (provider_lists[i].context == context) {
      return &provider_lists[i];
    }
  }
  if (!create) {
    return NULL;
  }
  builtin_provider_list_t *grown =
      realloc(provider_lists, (provider_list_count + 1) * sizeof(*grown));
  if (grown == NULL) {
    return NULL;
  }
  provider_lists = grown;
  builtin_provider_list_t *list = &provider_lists[provider_list_count++];
  memset(list, 0, sizeof(*list));
  list->context = context;
  return list;
}

static void providers_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = 0; i < provider_list_count; i++) {
    if (provider_lists[i].context != context) {
      continue;
    }
    for (size_t j = 0; j < provider_lists[i].count; j++) {
      free(provider_lists[i].items[j].name);
    }
    free(provider_lists[i].items);
    provider_lists[i] = provider_lists[--provider_list_count];
    if (provider_list_count == 0) {
      free(provider_lists);
      provider_lists = NULL;
    }
    return;
  }
}

/* Resolve a request to a canonical provider name ("node:x" form). */
static const char *canonical_builtin_name(const char *request) {
  if (strcmp(request, "node:diagnostics_channel") == 0 ||
      strcmp(request, "diagnostics_channel") == 0) {
    return "node:diagnostic_channel";
  }
  if (strncmp(request, "node:", 5) == 0) {
    return request;
  }
  return NULL; /* resolved by the caller with a temporary buffer */
}

static builtin_provider_t *find_provider(jsrt_context_t *context,
                                         const char *request) {
  builtin_provider_list_t *list = provider_list_for(context, false);
  if (list == NULL) {
    return NULL;
  }
  char prefixed[512];
  const char *canonical = canonical_builtin_name(request);
  if (canonical == NULL) {
    size_t length = strlen(request) + 6;
    if (length > sizeof(prefixed)) {
      return NULL;
    }
    snprintf(prefixed, sizeof(prefixed), "node:%s", request);
    canonical = prefixed;
  }
  for (size_t i = 0; i < list->count; i++) {
    if (strcmp(list->items[i].name, canonical) == 0) {
      return &list->items[i];
    }
  }
  return NULL;
}

/* Fetch a builtin's exports from the JS registry object. */
static JSValue builtin_exports(JSContext *ctx, const char *canonical) {
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue builtins = JS_GetPropertyStr(ctx, global, "__jsrt_builtins");
  JS_FreeValue(ctx, global);
  if (!JS_IsObject(builtins)) {
    JS_FreeValue(ctx, builtins);
    return JS_UNDEFINED;
  }
  JSValue exports = JS_GetPropertyStr(ctx, builtins, canonical);
  JS_FreeValue(ctx, builtins);
  return exports;
}

/* Exports of a builtin that was registered directly through
 * jsrt_module_register_builtin() (without a lazy provider). */
static JSValue registered_builtin_exports(JSContext *ctx, const char *request) {
  const char *candidates[4];
  size_t candidate_count = 0;
  candidates[candidate_count++] = request;
  if (strncmp(request, "node:", 5) == 0) {
    candidates[candidate_count++] = request + 5;
  } else {
    static char prefixed[512];
    size_t length = strlen(request) + 6;
    if (length <= sizeof(prefixed)) {
      snprintf(prefixed, sizeof(prefixed), "node:%s", request);
      candidates[candidate_count++] = prefixed;
    }
  }
  if (strcmp(request, "node:diagnostic_channel") == 0 ||
      strcmp(request, "diagnostic_channel") == 0) {
    candidates[candidate_count++] = "node:diagnostics_channel";
  } else if (strcmp(request, "node:diagnostics_channel") == 0 ||
             strcmp(request, "diagnostics_channel") == 0) {
    candidates[candidate_count++] = "node:diagnostic_channel";
  }
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue builtins = JS_GetPropertyStr(ctx, global, "__jsrt_builtins");
  JS_FreeValue(ctx, global);
  if (!JS_IsObject(builtins)) {
    JS_FreeValue(ctx, builtins);
    return JS_UNDEFINED;
  }
  JSValue result = JS_UNDEFINED;
  for (size_t i = 0; i < candidate_count; i++) {
    result = JS_GetPropertyStr(ctx, builtins, candidates[i]);
    if (!JS_IsUndefined(result)) {
      break;
    }
    JS_FreeValue(ctx, result);
  }
  JS_FreeValue(ctx, builtins);
  return result;
}

/* Resolve (loading on first use) a builtin module's exports. Returns
 * JS_UNDEFINED for unknown builtins and JS_EXCEPTION on load failure. */
static JSValue load_builtin(jsrt_context_t *context, const char *request) {
  JSContext *ctx = jsrt_context_js(context);
  builtin_provider_t *provider = find_provider(context, request);
  if (provider == NULL) {
    return registered_builtin_exports(ctx, request);
  }
  if (!provider->loaded) {
    provider->loaded = true;
    if (provider->load(context) != 0) {
      provider->loaded = false;
      return JS_EXCEPTION;
    }
  }
  return builtin_exports(ctx, provider->name);
}

static JSValue native_is_builtin(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context == NULL || argc < 1) {
    return JS_FALSE;
  }
  const char *request = JS_ToCString(ctx, argv[0]);
  if (request == NULL) {
    return JS_EXCEPTION;
  }
  bool found = find_provider(context, request) != NULL;
  if (!found) {
    JSValue exports = registered_builtin_exports(ctx, request);
    found = !JS_IsUndefined(exports) && !JS_IsException(exports);
    JS_FreeValue(ctx, exports);
  }
  JS_FreeCString(ctx, request);
  return JS_NewBool(ctx, found);
}

static JSValue native_load_builtin(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context == NULL || argc < 1) {
    return JS_UNDEFINED;
  }
  const char *request = JS_ToCString(ctx, argv[0]);
  if (request == NULL) {
    return JS_EXCEPTION;
  }
  JSValue exports = load_builtin(context, request);
  JS_FreeCString(ctx, request);
  return exports;
}

static JSValue builtin_require(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "require() requires a module name");
  }
  jsrt_context_t *context = jsrt_context_owner(ctx);
  const char *request = JS_ToCString(ctx, argv[0]);
  if (request == NULL) {
    return JS_EXCEPTION;
  }
  JSValue exports = load_builtin(context, request);
  if (JS_IsException(exports) || !JS_IsUndefined(exports)) {
    JS_FreeCString(ctx, request);
    return exports;
  }
  JS_FreeValue(ctx, exports);
  JSValue error = JS_ThrowTypeError(ctx, "Cannot find module '%s'", request);
  JS_FreeCString(ctx, request);
  return error;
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
