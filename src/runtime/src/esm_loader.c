/*
 * Native ES module support: QuickJS' module compiler/linker is used, while the
 * runtime replaces QuickJS' default module name resolution with its own
 * resolver (relative paths + node: builtins). Builtins are exposed to native
 * modules through a hidden JS helper so that ESM named imports work.
 */
#define _GNU_SOURCE
#include "internal/esm_loader.h"

#include <limits.h>
#include <regex.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal/builtin_module.h"
#include "jsrt/loop.h"

typedef struct {
  char *name;
  JSValue exports;
  char **export_names;
  size_t export_name_count;
  uint64_t context;
} esm_builtin_entry;

typedef struct {
  char *name;
  JSValue exports;
  uint64_t context;
} esm_preload_entry;

static esm_preload_entry *preloaded;
static size_t preloaded_count;
static char **scanned_files;
static size_t scanned_count;
static bool scan_evaluating;
static char **scanning_files;
static size_t scanning_count;

typedef struct {
  uint64_t context;
  char *base;
  char *spec;
  char *resolved;
} esm_alias;

static esm_alias *aliases;
static size_t alias_count;

static esm_builtin_entry *builtin_entries;
static size_t builtin_count;

typedef struct {
  uint64_t context;
  char *filename;
  JSValue namespace_value;
} esm_cache_entry;

typedef struct {
  uint64_t context;
  char *filename;
  JSModuleDef *module;
} esm_module_entry;

static esm_module_entry *module_entries;
static size_t module_entry_count;

static esm_cache_entry *cache_entries;
static size_t cache_count;

static char *read_file_text(const char *filename, size_t *out_length) {
  FILE *file = fopen(filename, "rb");
  if (file == NULL) {
    return NULL;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return NULL;
  }
  long size = ftell(file);
  if (size < 0) {
    fclose(file);
    return NULL;
  }
  rewind(file);
  char *buffer = malloc((size_t)size + 1);
  if (buffer == NULL) {
    fclose(file);
    return NULL;
  }
  size_t read = fread(buffer, 1, (size_t)size, file);
  fclose(file);
  buffer[read] = '\0';
  if (out_length != NULL) {
    *out_length = read;
  }
  return buffer;
}

static char *normalize_path(const char *base_name, const char *name) {
  char joined[PATH_MAX * 2];
  if (name[0] == '/') {
    snprintf(joined, sizeof(joined), "%s", name);
  } else if (name[0] == '.') {
    const char *slash = strrchr(base_name, '/');
    if (slash != NULL) {
      snprintf(joined, sizeof(joined), "%.*s/%s", (int)(slash - base_name), base_name, name);
    } else {
      snprintf(joined, sizeof(joined), "%s", name);
    }
  } else {
    snprintf(joined, sizeof(joined), "%s", name);
  }
  char resolved[PATH_MAX];
  if (realpath(joined, resolved) != NULL) {
    return strdup(resolved);
  }
  return strdup(joined);
}

static char *js_strdup_ctx(JSContext *ctx, const char *text) {
  size_t length = strlen(text) + 1;
  char *copy = js_malloc(ctx, length);
  if (copy != NULL) {
    memcpy(copy, text, length);
  }
  return copy;
}

static JSValue call_hidden(JSContext *ctx, const char *function_name,
                           int argc, JSValueConst *argv);
static JSValue import_conditions(JSContext *ctx) {
  JSValue array = JS_NewArray(ctx);
  const char *names[] = {"import", "node", "default"};
  for (int i = 0; i < 3; i++) {
    JS_SetPropertyUint32(ctx, array, (uint32_t)i, JS_NewString(ctx, names[i]));
  }
  return array;
}


static const char *dynamic_base(JSContext *ctx, const char *base_name,
                                char **owned) {
  *owned = NULL;
  if (base_name != NULL && base_name[0] == '/' &&
      strncmp(base_name, "<", 1) != 0) {
    return base_name;
  }
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue filename = JS_GetPropertyStr(ctx, global, "__jsrt_module_main_filename");
  JS_FreeValue(ctx, global);
  if (JS_IsString(filename)) {
    const char *text = JS_ToCString(ctx, filename);
    if (text != NULL) {
      *owned = strdup(text);
      JS_FreeCString(ctx, text);
    }
  }
  JS_FreeValue(ctx, filename);
  return *owned != NULL ? *owned : (base_name != NULL ? base_name : "");
}


static char *module_normalize(JSContext *ctx, const char *base_name,
                              const char *name, void *opaque) {
  (void)opaque;
  if (name == NULL) {
    return NULL;
  }
  char *owned_base = NULL;
  base_name = dynamic_base(ctx, base_name, &owned_base);
  {
    JSValue globals = JS_GetGlobalObject(ctx);
    JSValue base_value = JS_NewString(ctx, base_name != NULL ? base_name : "");
    JS_SetPropertyStr(ctx, globals, "__jsrt_esm_current_base", base_value);
    JS_FreeValue(ctx, globals);
  }
  if (strncmp(name, "node:", 5) == 0) {
    return js_strdup_ctx(ctx, name);
  }
  if (name[0] == '.' || name[0] == '/') {
    char *resolved = normalize_path(base_name != NULL ? base_name : "", name);
    if (resolved == NULL) {
      return NULL;
    }
    char *copy = js_strdup_ctx(ctx, resolved);
    free(resolved);
    free(owned_base);
    return copy;
  }
  {
    JSValue globals = JS_GetGlobalObject(ctx);
    JSValue spec = JS_NewString(ctx, name);
    JSValue base_value = JS_NewString(ctx, base_name != NULL ? base_name : "");
    JSValue conditions = import_conditions(ctx);
    JSValue resolved = call_hidden(ctx, "__jsrt_esm_resolve", 3,
                                   (JSValueConst[]){spec, base_value, conditions});
    JS_FreeValue(ctx, conditions);
    JS_FreeValue(ctx, spec);
    JS_FreeValue(ctx, base_value);
    JS_FreeValue(ctx, globals);
    if (JS_IsString(resolved)) {
      const char *text = JS_ToCString(ctx, resolved);
      if (text != NULL && strcmp(text, name) != 0) {
        char *copy = js_strdup_ctx(ctx, text);
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, resolved);
        return copy;
      }
      if (text != NULL) {
        JS_FreeCString(ctx, text);
      }
    }
    JS_FreeValue(ctx, resolved);
  }
  {
    char base_directory[PATH_MAX];
    snprintf(base_directory, sizeof(base_directory), "%s", base_name != NULL ? base_name : "");
    char *slash = strrchr(base_directory, '/');
    if (slash != NULL) {
      if (slash == base_directory) {
        base_directory[1] = '\0';
      } else {
        *slash = '\0';
      }
    } else {
      base_directory[0] = '\0';
    }
    for (size_t i = 0; i < alias_count; i++) {
      if (aliases[i].context == (uint64_t)(uintptr_t)opaque &&
          strcmp(aliases[i].spec, name) == 0 &&
          strcmp(aliases[i].base, base_directory) == 0) {
        char *copy = js_strdup_ctx(ctx, aliases[i].resolved);
        free(owned_base);
        return copy;
      }
    }
  }
  free(owned_base);
  return js_strdup_ctx(ctx, name);
}

static JSValue call_hidden(JSContext *ctx, const char *function_name,
                           int argc, JSValueConst *argv) {
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue function = JS_GetPropertyStr(ctx, global, function_name);
  JS_FreeValue(ctx, global);
  if (!JS_IsFunction(ctx, function)) {
    JS_FreeValue(ctx, function);
    return JS_UNDEFINED;
  }
  JSValue result = JS_Call(ctx, function, JS_UNDEFINED, argc, argv);
  JS_FreeValue(ctx, function);
  return result;
}

static int builtin_module_init(JSContext *ctx, JSModuleDef *module) {
  JSAtom name_atom = JS_GetModuleName(ctx, module);
  const char *name = JS_AtomToCString(ctx, name_atom);
  if (name == NULL) {
    return -1;
  }
  esm_builtin_entry *entry = NULL;
  for (size_t i = 0; i < builtin_count; i++) {
    if (strcmp(builtin_entries[i].name, name) == 0) {
      entry = &builtin_entries[i];
      break;
    }
  }
  if (entry == NULL) {
    JS_FreeCString(ctx, name);
    JS_ThrowReferenceError(ctx, "could not load builtin module '%s'", name);
    return -1;
  }
  for (size_t i = 0; i < entry->export_name_count; i++) {
    JS_SetModuleExport(ctx, module, entry->export_names[i],
                       JS_GetPropertyStr(ctx, entry->exports, entry->export_names[i]));
  }
  JS_SetModuleExport(ctx, module, "default", JS_DupValue(ctx, entry->exports));
  JS_FreeCString(ctx, name);
  return 0;
}

static JSModuleDef *create_builtin_module(JSContext *ctx, const char *name);

static JSValue preloaded_exports(const char *name) {
  for (size_t i = 0; i < preloaded_count; i++) {
    if (strcmp(preloaded[i].name, name) == 0) {
      return preloaded[i].exports;
    }
  }
  return JS_UNDEFINED;
}

static int preload_external(JSContext *ctx, const char *name, JSValue exports) {
  preloaded = realloc(preloaded, (preloaded_count + 1) * sizeof(*preloaded));
  if (preloaded == NULL) {
    JS_FreeValue(ctx, exports);
    return -1;
  }
  preloaded[preloaded_count].name = strdup(name);
  preloaded[preloaded_count].exports = exports;
  preloaded[preloaded_count].context = (uint64_t)(uintptr_t)jsrt_context_owner(ctx);
  preloaded_count++;
  JSModuleDef *created = create_builtin_module(ctx, name);
  return created != NULL ? 0 : -1;
}

static int preload_builtin(JSContext *ctx, const char *name) {
  if (!JS_IsUndefined(preloaded_exports(name))) {
    return 0;
  }
  JSValue name_value = JS_NewString(ctx, name);
  JSValue exports = call_hidden(ctx, "__jsrt_esm_builtin", 1, &name_value);
  JS_FreeValue(ctx, name_value);
  if (JS_IsException(exports) || JS_IsUndefined(exports)) {
    if (JS_IsException(exports)) {
      JSValue error = JS_GetException(ctx);
      JS_FreeValue(ctx, error);
    }
    JS_FreeValue(ctx, exports);
    return -1;
  }
  return preload_external(ctx, name, exports);
}

static JSModuleDef *create_builtin_module(JSContext *ctx, const char *name) {
  JSValue exports = preloaded_exports(name);
  if (JS_IsUndefined(exports)) {
    JS_ThrowReferenceError(ctx,
        "builtin module '%s' must be referenced by the initial module graph", name);
    return NULL;
  }
  JSModuleDef *module = JS_NewCModule(ctx, name, builtin_module_init);
  if (module == NULL) {
    return NULL;
  }
  JSPropertyEnum *table = NULL;
  uint32_t length = 0;
  if (JS_GetOwnPropertyNames(ctx, &table, &length, exports,
                             JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
    return NULL;
  }
  builtin_entries = realloc(builtin_entries,
                            (builtin_count + 1) * sizeof(*builtin_entries));
  if (builtin_entries == NULL) {
    JS_FreePropertyEnum(ctx, table, length);
    return NULL;
  }
  esm_builtin_entry *entry = &builtin_entries[builtin_count];
  memset(entry, 0, sizeof(*entry));
  entry->name = strdup(name);
  entry->exports = exports;
  entry->export_name_count = length;
  entry->export_names = calloc(length != 0 ? length : 1, sizeof(char *));
  entry->context = (uint64_t)(uintptr_t)jsrt_context_owner(ctx);
  for (uint32_t i = 0; i < length; i++) {
    const char *key = JS_AtomToCString(ctx, table[i].atom);
    if (key == NULL) {
      continue;
    }
    entry->export_names[i] = strdup(key);
    JS_AddModuleExport(ctx, module, key);
    JS_FreeCString(ctx, key);
  }
  JS_FreePropertyEnum(ctx, table, length);
  JS_AddModuleExport(ctx, module, "default");
  builtin_count++;
  return module;
}

static void record_alias(jsrt_context_t *context, const char *parent,
                         const char *spec, const char *resolved) {
  char base_directory[PATH_MAX];
  snprintf(base_directory, sizeof(base_directory), "%s", parent);
  char *slash = strrchr(base_directory, '/');
  if (slash != NULL) {
    if (slash == base_directory) {
      base_directory[1] = '\0';
    } else {
      *slash = '\0';
    }
  } else {
    base_directory[0] = '\0';
  }
  aliases = realloc(aliases, (alias_count + 1) * sizeof(*aliases));
  if (aliases == NULL) {
    return;
  }
  aliases[alias_count].context = (uint64_t)(uintptr_t)context;
  aliases[alias_count].base = strdup(base_directory);
  aliases[alias_count].spec = strdup(spec);
  aliases[alias_count].resolved = strdup(resolved);
  alias_count++;
}

static JSValue import_meta_resolve(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv, int magic,
                                   JSValue *func_data) {
  (void)this_val;
  (void)magic;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "import.meta.resolve requires a specifier");
  }
  JSValue specifier = JS_DupValue(ctx, argv[0]);
  JSValue parent = JS_DupValue(ctx, func_data[0]);
  JSValue conditions = import_conditions(ctx);
  JSValue result = call_hidden(ctx, "__jsrt_esm_resolve", 3,
                               (JSValueConst[]){specifier, parent, conditions});
  JS_FreeValue(ctx, conditions);
  JS_FreeValue(ctx, specifier);
  JS_FreeValue(ctx, parent);
  if (JS_IsException(result)) {
    return result;
  }
  if (!JS_IsString(result)) {
    JS_FreeValue(ctx, result);
    JS_ThrowTypeError(ctx, "unable to resolve module");
    return JS_EXCEPTION;
  }
  size_t length = 0;
  const char *resolved = JS_ToCStringLen(ctx, &length, result);
  JS_FreeValue(ctx, result);
  if (resolved == NULL) {
    return JS_EXCEPTION;
  }
  JSValue output;
  if (strncmp(resolved, "file://", 7) == 0 || strstr(resolved, "://") != NULL) {
    output = JS_NewStringLen(ctx, resolved, length);
  } else {
    char *url = malloc(length + 8);
    if (url == NULL) {
      JS_FreeCString(ctx, resolved);
      return JS_ThrowOutOfMemory(ctx);
    }
    snprintf(url, length + 8, "file://%s", resolved);
    output = JS_NewString(ctx, url);
    free(url);
  }
  JS_FreeCString(ctx, resolved);
  return output;
}

static bool already_scanned(const char *filename) {
  for (size_t i = 0; i < scanned_count; i++) {
    if (strcmp(scanned_files[i], filename) == 0) {
      return true;
    }
  }
  return false;
}

static void scan_module_graph(jsrt_context_t *context, JSContext *ctx,
                              const char *filename, int depth);

static void preload_resolved(jsrt_context_t *context, JSContext *ctx,
                             const char *resolved, int depth) {
  JSValue name_value = JS_NewString(ctx, resolved);
  JSValue is_module = call_hidden(ctx, "__jsrt_esm_is_module", 1, &name_value);
  JS_FreeValue(ctx, name_value);
  bool module_file = !JS_IsException(is_module) && JS_ToBool(ctx, is_module) != 0;
  JS_FreeValue(ctx, is_module);
  if (module_file) {
    /* Scan nested ESM imports for builtins without compiling/evaluating them
     * here; QuickJS links and evaluates the whole graph once at the top level.
     * Evaluating here creates a second module instance for cyclic graphs. */
    scan_module_graph(context, ctx, resolved, depth + 1);
  } else {
    JSValue path_value = JS_NewString(ctx, resolved);
    JSValue exports = call_hidden(ctx, "__jsrt_esm_require", 1, &path_value);
    JS_FreeValue(ctx, path_value);
    if (!JS_IsException(exports) && !JS_IsUndefined(exports)) {
      preload_external(ctx, resolved, exports);
    } else {
      JS_FreeValue(ctx, exports);
    }
  }
}

/* Pre-scan the module graph before evaluation: QuickJS resolves imports
 * synchronously, and evaluating CJS builtins from inside that resolution is not
 * safe, so builtin exports are loaded up-front here. */
static void scan_module_graph(jsrt_context_t *context, JSContext *ctx,
                              const char *filename, int depth) {
  if (depth > 32) {
    return;
  }
  for (size_t i = 0; i < scanning_count; i++) {
    if (strcmp(scanning_files[i], filename) == 0) {
      /* Cyclic imports are valid ESM: stop scanning this branch and let
       * QuickJS link/evaluate the graph with live bindings. */
      return;
    }
  }
  if (already_scanned(filename)) {
    return;
  }
  scanning_files = realloc(scanning_files, (scanning_count + 1) * sizeof(char *));
  if (scanning_files == NULL) {
    return;
  }
  scanning_files[scanning_count++] = strdup(filename);
  scanned_files = realloc(scanned_files, (scanned_count + 1) * sizeof(char *));
  if (scanned_files != NULL) {
    scanned_files[scanned_count++] = strdup(filename);
  }
  size_t length = 0;
  char *source = read_file_text(filename, &length);
  if (source == NULL) {
    free(scanning_files[--scanning_count]);
    return;
  }
  regex_t spec_regex;
  int rc_dummy = regcomp(&spec_regex,
              "(from|import)[^'\"]*['\"]([^'\"]+)['\"]",
              REG_EXTENDED);
  if (rc_dummy == 0) {
    regmatch_t matches[3];
    const char *cursor = source;
    while (regexec(&spec_regex, cursor, 3, matches, 0) == 0) {
      char spec[PATH_MAX];
      size_t spec_len = (size_t)(matches[2].rm_eo - matches[2].rm_so);
      if (spec_len < sizeof(spec)) {
        memcpy(spec, cursor + matches[2].rm_so, spec_len);
        spec[spec_len] = '\0';
        if (strncmp(spec, "node:", 5) == 0) {
          preload_builtin(ctx, spec);
        } else if (spec[0] == '.' || spec[0] == '/') {
          char *resolved = normalize_path(filename, spec);
          if (resolved != NULL) {
            JSValue name_value = JS_NewString(ctx, resolved);
            JSValue is_module = call_hidden(ctx, "__jsrt_esm_is_module", 1, &name_value);
            JS_FreeValue(ctx, name_value);
            bool module_file = !JS_IsException(is_module) && JS_ToBool(ctx, is_module) != 0;
            JS_FreeValue(ctx, is_module);
            preload_resolved(context, ctx, resolved, depth);
            free(resolved);
          }
        } else {
          JSValue spec_value = JS_NewString(ctx, spec);
          JSValue base_value = JS_NewString(ctx, filename);
          JSValue conditions = import_conditions(ctx);
          JSValue resolved_value = call_hidden(ctx, "__jsrt_esm_resolve", 3,
                                               (JSValueConst[]){spec_value, base_value, conditions});
          JS_FreeValue(ctx, conditions);
          JS_FreeValue(ctx, spec_value);
          JS_FreeValue(ctx, base_value);
          if (JS_IsString(resolved_value)) {
            const char *resolved = JS_ToCString(ctx, resolved_value);
            if (resolved != NULL) {
              record_alias(context, filename, spec, resolved);
              preload_resolved(context, ctx, resolved, depth);
              JS_FreeCString(ctx, resolved);
            }
          }
          JS_FreeValue(ctx, resolved_value);
        }
      }
      cursor += matches[0].rm_eo;
      if (*cursor == '\0') {
        break;
      }
    }
    regfree(&spec_regex);
  } else {
    /* Very small fallback: look for "node:" occurrences. */
    const char *cursor = source;
    while ((cursor = strstr(cursor, "node:")) != NULL) {
      char name[128];
      size_t index = 0;
      while (cursor[index] != '\0' && index + 1 < sizeof(name) &&
             (cursor[index] == ':' || cursor[index] == '/' ||
              (cursor[index] >= 'a' && cursor[index] <= 'z') ||
              (cursor[index] >= '0' && cursor[index] <= '9') ||
              cursor[index] == '_' || cursor[index] == '-' || cursor[index] == '.')) {
        name[index] = cursor[index];
        index++;
      }
      name[index] = '\0';
      preload_builtin(ctx, name);
      cursor += index;
    }
  }
  free(source);
  free(scanning_files[--scanning_count]);
}

static JSValue get_namespace_for(JSContext *ctx, const char *name,
                                 JSValue compiled, bool *is_async) {
  (void)name;
  if (JS_IsException(compiled)) {
    return compiled;
  }
  JSModuleDef *module = JS_VALUE_GET_PTR(compiled);
  JSValue evaluation = JS_EvalFunction(ctx, JS_DupValue(ctx, compiled));
  if (JS_IsException(evaluation)) {
    return evaluation;
  }
  if (is_async != NULL) {
    *is_async = JS_IsObject(evaluation) &&
                JS_PromiseState(ctx, evaluation) == JS_PROMISE_PENDING;
  }
  JS_FreeValue(ctx, evaluation);
  return JS_GetModuleNamespace(ctx, module);
}

static int base64_value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

static char *decode_data_url(const char *url, size_t *out_len) {
  const char *comma = strchr(url, ',');
  if (comma == NULL) {
    return NULL;
  }
  bool is_base64 = false;
  for (const char *cursor = url + 5; cursor < comma; cursor++) {
    if (strncmp(cursor, ";base64", 7) == 0) {
      is_base64 = true;
      break;
    }
  }
  const char *payload = comma + 1;
  size_t payload_len = strlen(payload);
  if (is_base64) {
    unsigned char *output = malloc(payload_len + 1);
    if (output == NULL) {
      return NULL;
    }
    size_t out = 0;
    int accumulator = 0;
    int bits = 0;
    for (size_t i = 0; i < payload_len; i++) {
      char c = payload[i];
      if (c == '=' || c == '\n' || c == '\r') {
        continue;
      }
      int value = base64_value(c);
      if (value < 0) {
        continue;
      }
      accumulator = (accumulator << 6) | value;
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        output[out++] = (unsigned char)((accumulator >> bits) & 0xff);
      }
    }
    output[out] = '\0';
    *out_len = out;
    return (char *)output;
  }
  char *output = malloc(payload_len + 1);
  if (output == NULL) {
    return NULL;
  }
  size_t out = 0;
  for (size_t i = 0; i < payload_len; i++) {
    if (payload[i] == '%' && i + 2 < payload_len) {
      int high = payload[i + 1];
      int low = payload[i + 2];
      int h = (high >= '0' && high <= '9') ? high - '0'
              : (high >= 'a' && high <= 'f') ? high - 'a' + 10
              : (high >= 'A' && high <= 'F') ? high - 'A' + 10 : -1;
      int l = (low >= '0' && low <= '9') ? low - '0'
              : (low >= 'a' && low <= 'f') ? low - 'a' + 10
              : (low >= 'A' && low <= 'F') ? low - 'A' + 10 : -1;
      if (h >= 0 && l >= 0) {
        output[out++] = (char)((h << 4) | l);
        i += 2;
        continue;
      }
    }
    output[out++] = payload[i];
  }
  output[out] = '\0';
  *out_len = out;
  return output;
}

/* The QuickJS module resolver is deliberately empty for non-file modules:
 * all file modules are pre-evaluated/pre-registered by the runtime before
 * evaluation. data: URLs are compiled directly from their payload. */

/* Convert a file: URL (or plain absolute path) into a filesystem path. */
static char *canonical_module_path(const char *path) {
  if (strncmp(path, "/data/user/", 11) == 0) {
    const char *slash = strchr(path + 11, '/');
    if (slash != NULL) {
      size_t tail_length = strlen(slash);
      char *out = malloc(11 + strlen("/data/data/") + tail_length);
      if (out != NULL) {
        snprintf(out, 11 + strlen("/data/data/") + tail_length,
                 "/data/data%s", slash);
        char resolved[PATH_MAX];
        if (realpath(out, resolved) != NULL) {
          free(out);
          return strdup(resolved);
        }
        return out;
      }
    }
  }
  char resolved[PATH_MAX];
  if (realpath(path, resolved) != NULL) {
    return strdup(resolved);
  }
  return strdup(path);
}

static char *module_path_from_specifier(const char *specifier) {
  if (strncmp(specifier, "file://", 7) == 0) {
    const char *path = specifier + 7;
    while (*path == '/' && path[1] == '/') {
      path++;
    }
    return canonical_module_path(path);
  }
  if (strncmp(specifier, "http://", 7) != 0 &&
      strncmp(specifier, "https://", 8) != 0) {
    return canonical_module_path(specifier);
  }
  return NULL;
}

static void register_module(JSContext *ctx, const char *filename,
                            JSModuleDef *module) {
  uint64_t context = (uint64_t)(uintptr_t)jsrt_context_owner(ctx);
  for (size_t i = 0; i < module_entry_count; i++) {
    if (module_entries[i].context == context &&
        strcmp(module_entries[i].filename, filename) == 0) {
      module_entries[i].module = module;
      return;
    }
  }
  esm_module_entry *grown = realloc(module_entries,
      (module_entry_count + 1) * sizeof(*grown));
  if (grown == NULL) {
    return;
  }
  module_entries = grown;
  module_entries[module_entry_count].context = context;
  module_entries[module_entry_count].filename = strdup(filename);
  module_entries[module_entry_count].module = module;
  module_entry_count++;
}

static JSModuleDef *cached_module(JSContext *ctx, const char *filename) {
  uint64_t context = (uint64_t)(uintptr_t)jsrt_context_owner(ctx);
  for (size_t i = 0; i < module_entry_count; i++) {
    if (module_entries[i].context == context &&
        strcmp(module_entries[i].filename, filename) == 0) {
      return module_entries[i].module;
    }
  }
  return NULL;
}

/* Load a file (ESM or CJS) for a dynamic import. ESM files are compiled by
 * QuickJS; CJS exports are wrapped as a module namespace like builtins. */
static JSModuleDef *load_dynamic_file(JSContext *ctx, const char *specifier) {
  char *path = module_path_from_specifier(specifier);
  if (path == NULL) {
    JS_ThrowReferenceError(ctx, "ESM module '%s' cannot be resolved", specifier);
    return NULL;
  }
  JSValue path_value = JS_NewString(ctx, path);
  JSValue is_module = call_hidden(ctx, "__jsrt_esm_is_module", 1, &path_value);
  bool module_file = !JS_IsException(is_module) && JS_ToBool(ctx, is_module) != 0;
  JS_FreeValue(ctx, is_module);
  if (module_file) {
    JSModuleDef *cached = cached_module(ctx, path);
    if (cached != NULL) {
      free(path);
      JS_FreeValue(ctx, path_value);
      return cached;
    }
    size_t length = 0;
    char *source = read_file_text(path, &length);
    free(path);
    JS_FreeValue(ctx, path_value);
    if (source == NULL) {
      JS_ThrowReferenceError(ctx, "ESM module cannot be read: %s", specifier);
      return NULL;
    }
    JSValue compiled = JS_Eval(ctx, source, length, specifier,
                               JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(source);
    if (JS_IsException(compiled)) {
      return NULL;
    }
    JSModuleDef *module = JS_VALUE_GET_PTR(compiled);
    JS_FreeValue(ctx, compiled);
    register_module(ctx, path, module);
    return module;
  }
  JSValue exports = call_hidden(ctx, "__jsrt_esm_require", 1, &path_value);
  JS_FreeValue(ctx, path_value);
  free(path);
  if (JS_IsException(exports) || JS_IsUndefined(exports)) {
    if (JS_IsException(exports)) {
      JS_FreeValue(ctx, exports);
    }
    /* The running entry may be cached under a different path spelling
     * (symlinks or file: URLs). Fall back to its live exports when the
     * requested path is the entry module. */
    JSValue globals = JS_GetGlobalObject(ctx);
    JSValue main_path = JS_GetPropertyStr(ctx, globals,
                                         "__jsrt_module_main_filename");
    JS_FreeValue(ctx, globals);
    const char *main_text = JS_ToCString(ctx, main_path);
    JS_FreeValue(ctx, main_path);
    char *main_canonical = main_text != NULL ? canonical_module_path(main_text) : NULL;
    char *path_canonical = canonical_module_path(path);
    bool is_main = main_canonical != NULL &&
      (strcmp(main_canonical, path_canonical) == 0 ||
       (strrchr(main_canonical, '/') != NULL && strrchr(path_canonical, '/') != NULL &&
        strcmp(strrchr(main_canonical, '/'), strrchr(path_canonical, '/')) == 0));
    free(main_canonical);
    free(path_canonical);
    if (main_text != NULL) JS_FreeCString(ctx, main_text);
    if (is_main) {
      JSValue live_globals = JS_GetGlobalObject(ctx);
      JSValue live = JS_GetPropertyStr(ctx, live_globals,
                                       "__jsrt_module_main_exports");
      JS_FreeValue(ctx, live_globals);
      if (!JS_IsException(live) && !JS_IsUndefined(live) &&
          preload_external(ctx, specifier, live) == 0) {
        JS_FreeValue(ctx, live);
        return create_builtin_module(ctx, specifier);
      }
      if (!JS_IsUndefined(live)) JS_FreeValue(ctx, live);
    }
    JS_ThrowReferenceError(ctx, "ESM module '%s' cannot be resolved", specifier);
    return NULL;
  }
  if (preload_external(ctx, specifier, exports) != 0) {
    return NULL;
  }
  return create_builtin_module(ctx, specifier);
}

static JSModuleDef *module_loader(JSContext *ctx, const char *module_name,
                                  void *opaque) {
  (void)opaque;
  const char *name = module_name;
  char *owned_name = NULL;

  /* Synchronous loader hooks may rewrite the specifier or supply source. */
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue transform = JS_GetPropertyStr(ctx, global,
                                        "__jsrt_module_transform_specifier");
  JS_FreeValue(ctx, global);
  JSValue transformed = JS_UNDEFINED;
  if (JS_IsFunction(ctx, transform)) {
    JSValue specifier = JS_NewString(ctx, module_name);
    char *parent_owned = NULL;
    const char *parent = dynamic_base(ctx, NULL, &parent_owned);
    JSValue parent_value = JS_NewString(ctx, parent);
    free(parent_owned);
    transformed = JS_Call(ctx, transform, JS_UNDEFINED, 2,
                          (JSValueConst[]){specifier, parent_value});
    JS_FreeValue(ctx, specifier);
    JS_FreeValue(ctx, parent_value);
  }
  JS_FreeValue(ctx, transform);
  if (JS_IsException(transformed)) {
    return NULL;
  }
  if (JS_IsString(transformed)) {
    const char *text = JS_ToCString(ctx, transformed);
    if (text != NULL && strcmp(text, module_name) != 0) {
      owned_name = strdup(text);
      if (owned_name != NULL) {
        name = owned_name;
      }
    }
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
  } else if (JS_IsObject(transformed)) {
    JSValue source_value = JS_GetPropertyStr(ctx, transformed, "source");
    if (!JS_IsException(source_value)) {
      size_t length = 0;
      const char *text = JS_ToCStringLen(ctx, &length, source_value);
      if (text != NULL) {
        JSValue filename_value = JS_GetPropertyStr(ctx, transformed, "filename");
        const char *filename = JS_ToCString(
            ctx, JS_IsString(filename_value) ? filename_value
                                             : JS_UNDEFINED);
        JSValue compiled = JS_Eval(ctx, text, length,
                                   filename != NULL ? filename : module_name,
                                   JS_EVAL_TYPE_MODULE |
                                       JS_EVAL_FLAG_COMPILE_ONLY);
        if (filename != NULL) {
          JS_FreeCString(ctx, filename);
        }
        JS_FreeValue(ctx, filename_value);
        JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, source_value);
        JS_FreeValue(ctx, transformed);
        free(owned_name);
        if (JS_IsException(compiled)) {
          return NULL;
        }
        JSModuleDef *module = JS_VALUE_GET_PTR(compiled);
        JS_FreeValue(ctx, compiled);
        return module;
      }
      JS_FreeValue(ctx, source_value);
    } else {
      JS_FreeValue(ctx, source_value);
    }
  }
  JS_FreeValue(ctx, transformed);

  if (name[0] != '/' && name[0] != '.' && strncmp(name, "node:", 5) != 0 &&
      strncmp(name, "data:", 5) != 0 && strncmp(name, "file://", 7) != 0) {
    size_t length = strlen(name);
    char *node_name = malloc(length + 6);
    if (node_name != NULL) {
      snprintf(node_name, length + 6, "node:%s", name);
      if (preload_builtin(ctx, node_name) == 0) {
        JSModuleDef *module = create_builtin_module(ctx, node_name);
        free(node_name);
        free(owned_name);
        return module;
      }
      free(node_name);
    }
  }
  if (strncmp(name, "node:", 5) == 0) {
    if (preload_builtin(ctx, name) == 0) {
      JSModuleDef *module = create_builtin_module(ctx, name);
      free(owned_name);
      return module;
    }
    JS_ThrowReferenceError(ctx, "ESM module '%s' cannot be resolved", name);
    free(owned_name);
    return NULL;
  }
  JSModuleDef *result = NULL;
  if (strncmp(name, "data:", 5) == 0) {
    size_t source_len = 0;
    char *source = decode_data_url(name, &source_len);
    if (source == NULL) {
      JS_ThrowSyntaxError(ctx, "invalid data: module URL");
      free(owned_name);
      return NULL;
    }
    JSValue compiled = JS_Eval(ctx, source, source_len, name,
                               JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(source);
    if (!JS_IsException(compiled)) {
      result = JS_VALUE_GET_PTR(compiled);
      JS_FreeValue(ctx, compiled);
    }
  } else {
    result = load_dynamic_file(ctx, name);
    if (result == NULL && name[0] != '/' && name[0] != '.' &&
        strncmp(name, "file://", 7) != 0) {
      JSValue spec = JS_NewString(ctx, name);
      char *fallback_base = NULL;
      JSValue globals = JS_GetGlobalObject(ctx);
      JSValue base_value = JS_GetPropertyStr(ctx, globals,
                                             "__jsrt_esm_current_base");
      const char *base_path = JS_IsString(base_value)
        ? JS_ToCString(ctx, base_value) : NULL;
      JS_FreeValue(ctx, base_value);
      JS_FreeValue(ctx, globals);
      const char *borrowed_base = base_path;
      JSValue base = JS_NewString(ctx, base_path != NULL ? base_path : "");
      JSValue resolved = call_hidden(ctx, "__jsrt_esm_resolve", 2,
                                     (JSValueConst[]){spec, base});
      JS_FreeValue(ctx, spec);
      JS_FreeValue(ctx, base);
      free(fallback_base);
      if (base_path != NULL) {
        JS_FreeCString(ctx, borrowed_base);
      }
      if (JS_IsString(resolved)) {
        const char *text = JS_ToCString(ctx, resolved);
        if (text != NULL && strcmp(text, name) != 0) {
          result = load_dynamic_file(ctx, text);
        }
        if (text != NULL) {
          JS_FreeCString(ctx, text);
        }
      }
      JS_FreeValue(ctx, resolved);
    }
  }
  free(owned_name);
  if (result != NULL) {
    return result;
  }
  JS_ThrowReferenceError(ctx, "ESM module '%s' cannot be resolved", module_name);
  return NULL;
}

static void esm_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = alias_count; i > 0; i--) {
    if (aliases[i - 1].context != (uint64_t)(uintptr_t)context) {
      continue;
    }
    free(aliases[i - 1].base);
    free(aliases[i - 1].spec);
    free(aliases[i - 1].resolved);
    aliases[i - 1] = aliases[--alias_count];
  }
  JSContext *ctx = jsrt_context_js(context);
  uint64_t marker = (uint64_t)(uintptr_t)context;
  size_t write = 0;
  for (size_t i = 0; i < preloaded_count; i++) {
    if (preloaded[i].context == marker) {
      JS_FreeValue(ctx, preloaded[i].exports);
      free(preloaded[i].name);
      continue;
    }
    preloaded[write++] = preloaded[i];
  }
  preloaded_count = write;
  write = 0;
  for (size_t i = 0; i < builtin_count; i++) {
    if (builtin_entries[i].context == marker) {
      for (size_t j = 0; j < builtin_entries[i].export_name_count; j++) {
        free(builtin_entries[i].export_names[j]);
      }
      free(builtin_entries[i].export_names);
      free(builtin_entries[i].name);
      continue;
    }
    builtin_entries[write++] = builtin_entries[i];
  }
  builtin_count = write;
  write = 0;
  for (size_t i = 0; i < cache_count; i++) {
    if (cache_entries[i].context == marker) {
      JS_FreeValue(ctx, cache_entries[i].namespace_value);
      free(cache_entries[i].filename);
      continue;
    }
    cache_entries[write++] = cache_entries[i];
  }
  cache_count = write;
  for (size_t i = 0; i < scanned_count; i++) {
    free(scanned_files[i]);
  }
  free(scanned_files);
  scanned_files = NULL;
  scanned_count = 0;
}

void jsrt_esm_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, esm_cleanup, context);
  /* Use QuickJS' own name normalization (js_malloc-allocated), and our
   * loader for file/builtin modules. */
  JS_SetModuleLoaderFunc(jsrt_context_runtime(context), module_normalize,
                         module_loader, context);
}

JSValue jsrt_esm_load(jsrt_context_t *context, const char *filename) {
  JSContext *ctx = jsrt_context_js(context);
  for (size_t i = 0; i < cache_count; i++) {
    if (cache_entries[i].context == (uint64_t)(uintptr_t)context &&
        strcmp(cache_entries[i].filename, filename) == 0) {
      return JS_DupValue(ctx, cache_entries[i].namespace_value);
    }
  }
  size_t length = 0;
  char *source = read_file_text(filename, &length);
  if (source == NULL) {
    JS_ThrowReferenceError(ctx, "could not load module '%s'", filename);
    return JS_EXCEPTION;
  }
  const char *suffix = strrchr(filename, '.');
  if (suffix != NULL && strcmp(suffix, ".ts") == 0) {
    JSValue source_value = JS_NewStringLen(ctx, source, length);
    JSValue name_value = JS_NewString(ctx, filename);
    JSValue transformed = call_hidden(ctx, "__jsrt_esm_transform", 2,
                                      (JSValueConst[]){ source_value, name_value });
    JS_FreeValue(ctx, source_value);
    JS_FreeValue(ctx, name_value);
    free(source);
    if (JS_IsException(transformed) || !JS_IsString(transformed)) {
      JS_FreeValue(ctx, transformed);
      return JS_EXCEPTION;
    }
    const char *text = JS_ToCStringLen(ctx, &length, transformed);
    source = text != NULL ? strdup(text) : NULL;
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
    JS_FreeValue(ctx, transformed);
    if (source == NULL) {
      return JS_EXCEPTION;
    }
  }
  scan_module_graph(context, ctx, filename, 0);
  JSValue compiled = JS_Eval(ctx, source, length, filename,
                             JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  free(source);
  if (JS_IsException(compiled)) {
    return compiled;
  }
  JSModuleDef *entry_module = JS_VALUE_GET_PTR(compiled);
  register_module(ctx, filename, entry_module);
  JSValue meta = JS_GetImportMeta(ctx, entry_module);
  if (!JS_IsException(meta) && JS_IsObject(meta)) {
    char url[PATH_MAX + 8];
    snprintf(url, sizeof(url), "file://%s", filename);
    JS_SetPropertyStr(ctx, meta, "url", JS_NewString(ctx, url));
    JS_SetPropertyStr(ctx, meta, "filename", JS_NewString(ctx, filename));
    {
      char directory_copy[PATH_MAX];
      snprintf(directory_copy, sizeof(directory_copy), "%s", filename);
      char *slash = strrchr(directory_copy, '/');
      if (slash != NULL) {
        if (slash == directory_copy) {
          directory_copy[1] = '\0';
        } else {
          *slash = '\0';
        }
      }
      JS_SetPropertyStr(ctx, meta, "dirname", JS_NewString(ctx, directory_copy));
    }
    {
      JSValue data[1];
      data[0] = JS_NewString(ctx, filename);
      JSValue resolve_function = JS_NewCFunctionData(ctx, import_meta_resolve, 1,
                                                     0, 1, data);
      JS_FreeValue(ctx, data[0]);
      JS_SetPropertyStr(ctx, meta, "resolve", resolve_function);
    }
    JS_FreeValue(ctx, meta);
  } else {
    JS_FreeValue(ctx, meta);
  }
  bool is_async = false;
  JSValue namespace_value = get_namespace_for(ctx, filename, compiled, &is_async);

  JS_FreeValue(ctx, compiled);
  if (JS_IsException(namespace_value)) {
    return namespace_value;
  }
  if (is_async && !scan_evaluating) {
    JS_FreeValue(ctx, namespace_value);
    JSValue error = JS_NewError(ctx);
    JS_SetPropertyStr(ctx, error, "message",
                      JS_NewString(ctx,
                          "require() cannot load an ES module with top-level await; "
                          "use import() instead"));
    JS_SetPropertyStr(ctx, error, "code",
                      JS_NewString(ctx, "ERR_REQUIRE_ASYNC_MODULE"));
    return JS_Throw(ctx, error);
  }
  cache_entries = realloc(cache_entries, (cache_count + 1) * sizeof(*cache_entries));
  if (cache_entries != NULL) {
    cache_entries[cache_count].context = (uint64_t)(uintptr_t)context;
    cache_entries[cache_count].filename = strdup(filename);
    cache_entries[cache_count].namespace_value = JS_DupValue(ctx, namespace_value);
    cache_count++;
  }
  return namespace_value;
}
