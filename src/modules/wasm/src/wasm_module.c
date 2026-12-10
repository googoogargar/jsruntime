/*
 * node:wasm C side — WebAssembly through the wasm3 interpreter (no JIT).
 *
 * Modules are validated/instantiated by parsing with wasm3. Function exports
 * are exposed as JavaScript functions with scalar arguments/results, and the
 * module's linear memory is exposed through an external ArrayBuffer view.
 */
#define _GNU_SOURCE
#include "wasm/module.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "quickjs.h"
#include "wasm3.h"

extern const uint8_t jsrt_wasm_qbc[];
extern const uint32_t jsrt_wasm_qbc_size;

typedef struct {
  uint64_t id;
  IM3Environment env;
  IM3Runtime runtime;
  IM3Module module;
  uint8_t *wasm_bytes; /* wasm3 keeps pointers into the source bytes */
  size_t wasm_len;
  jsrt_context_t *context;
} wasm_instance_t;

static wasm_instance_t **instances;
static size_t instance_count;
static size_t instance_cap;
static uint64_t next_id;

static wasm_instance_t *find_instance(uint64_t id) {
  for (size_t i = 0; i < instance_count; i++) {
    if (instances[i]->id == id) {
      return instances[i];
    }
  }
  return NULL;
}

static void remove_instance(wasm_instance_t *instance) {
  for (size_t i = 0; i < instance_count; i++) {
    if (instances[i] != instance) {
      continue;
    }
    instances[i] = instances[--instance_count];
    return;
  }
}

static JSValue wasm_error(JSContext *ctx, const char *code, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "wasm error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static int bytes_from_value(JSContext *ctx, JSValueConst value, uint8_t **out,
                            size_t *out_len) {
  size_t offset = 0;
  size_t length = 0;
  size_t element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, value, &offset, &length, &element);
  if (!JS_IsException(view)) {
    size_t total = 0;
    uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
    JS_FreeValue(ctx, view);
    if (base == NULL) {
      return -1;
    }
    uint8_t *copy = malloc(length != 0 ? length : 1);
    if (copy == NULL) {
      return -1;
    }
    memcpy(copy, base + offset, length);
    *out = copy;
    *out_len = length;
    return 0;
  }
  JS_FreeValue(ctx, view);
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, value);
  if (base == NULL) {
    return -1;
  }
  uint8_t *copy = malloc(total != 0 ? total : 1);
  if (copy == NULL) {
    return -1;
  }
  memcpy(copy, base, total);
  *out = copy;
  *out_len = total;
  return 0;
}

/* ------------------------------------------------------------------------- */
/* Validation / instantiation                                                */
/* ------------------------------------------------------------------------- */

static JSValue native_validate(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_FALSE;
  }
  uint8_t *bytes = NULL;
  size_t length = 0;
  if (bytes_from_value(ctx, argv[0], &bytes, &length) != 0) {
    return JS_ThrowTypeError(ctx, "WebAssembly bytes must be a Buffer or typed array");
  }
  IM3Environment env = m3_NewEnvironment();
  if (env == NULL) {
    free(bytes);
    return JS_ThrowOutOfMemory(ctx);
  }
  IM3Module module = NULL;
  M3Result result = m3_ParseModule(env, &module, bytes, (uint32_t)length);
  bool valid = result == m3Err_none;
  if (module != NULL) {
    m3_FreeModule(module);
  }
  m3_FreeEnvironment(env);
  free(bytes);
  return JS_NewBool(ctx, valid);
}

static JSValue native_instantiate(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "instantiate requires module bytes");
  }
  uint8_t *bytes = NULL;
  size_t length = 0;
  if (bytes_from_value(ctx, argv[0], &bytes, &length) != 0) {
    return JS_ThrowTypeError(ctx, "WebAssembly bytes must be a Buffer or typed array");
  }
  IM3Environment env = m3_NewEnvironment();
  if (env == NULL) {
    free(bytes);
    return JS_ThrowOutOfMemory(ctx);
  }
  IM3Runtime runtime = m3_NewRuntime(env, 64 * 1024, NULL);
  if (runtime == NULL) {
    m3_FreeEnvironment(env);
    free(bytes);
    return JS_ThrowOutOfMemory(ctx);
  }
  IM3Module module = NULL;
  M3Result result = m3_ParseModule(env, &module, bytes, (uint32_t)length);
  if (result != m3Err_none) {
    free(bytes);
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
    return wasm_error(ctx, "CompileError", result);
  }
  result = m3_LoadModule(runtime, module);
  if (result != m3Err_none) {
    m3_FreeModule(module);
    free(bytes);
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
    return wasm_error(ctx, "LinkError", result);
  }
  if (instance_count == instance_cap) {
    size_t cap = instance_cap != 0 ? instance_cap * 2 : 8;
    wasm_instance_t **grown = realloc(instances, cap * sizeof(*grown));
    if (grown == NULL) {
      m3_FreeRuntime(runtime);
      m3_FreeEnvironment(env);
      return JS_ThrowOutOfMemory(ctx);
    }
    instances = grown;
    instance_cap = cap;
  }
  wasm_instance_t *instance = calloc(1, sizeof(*instance));
  if (instance == NULL) {
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
    return JS_ThrowOutOfMemory(ctx);
  }
  instance->id = ++next_id;
  instance->env = env;
  instance->runtime = runtime;
  instance->module = module;
  instance->wasm_bytes = bytes;
  instance->wasm_len = length;
  instance->context = jsrt_context_owner(ctx);
  instances[instance_count++] = instance;
  return JS_NewInt64(ctx, (int64_t)instance->id);
}

static wasm_instance_t *instance_from(JSContext *ctx, JSValueConst value) {
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, value) < 0) {
    return NULL;
  }
  return find_instance((uint64_t)id);
}

static JSValue native_get_global(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  wasm_instance_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  IM3Global global = m3_FindGlobal(instance->module, name);
  JS_FreeCString(ctx, name);
  if (global == NULL) {
    return JS_ThrowTypeError(ctx, "unknown WebAssembly global");
  }
  M3TaggedValue value;
  memset(&value, 0, sizeof(value));
  if (m3_GetGlobal(global, &value) != m3Err_none) {
    return JS_ThrowTypeError(ctx, "unable to read the WebAssembly global");
  }
  M3TaggedValue probe = value;
  bool mutable = m3_SetGlobal(global, &probe) == m3Err_none;
  JSValue object = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, object, "type", JS_NewInt32(ctx, (int32_t)value.type));
  JS_SetPropertyStr(ctx, object, "mutable", JS_NewBool(ctx, mutable));
  JSValue js_value = JS_UNDEFINED;
  switch (value.type) {
    case c_m3Type_i32:
      js_value = JS_NewInt32(ctx, (int32_t)value.value.i32);
      break;
    case c_m3Type_i64:
      js_value = JS_NewBigInt64(ctx, (int64_t)value.value.i64);
      break;
    case c_m3Type_f32:
      js_value = JS_NewFloat64(ctx, (double)value.value.f32);
      break;
    case c_m3Type_f64:
      js_value = JS_NewFloat64(ctx, value.value.f64);
      break;
    default:
      js_value = JS_UNDEFINED;
      break;
  }
  JS_SetPropertyStr(ctx, object, "value", js_value);
  return object;
}

static JSValue native_set_global(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  wasm_instance_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  int32_t type = argc >= 3 ? 0 : 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &type, argv[2]);
  }
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  IM3Global global = m3_FindGlobal(instance->module, name);
  JS_FreeCString(ctx, name);
  if (global == NULL) {
    return JS_ThrowTypeError(ctx, "unknown WebAssembly global");
  }
  M3TaggedValue value;
  memset(&value, 0, sizeof(value));
  value.type = (M3ValueType)type;
  switch (value.type) {
    case c_m3Type_i32: {
      int32_t number = 0;
      JS_ToInt32(ctx, &number, argv[3]);
      value.value.i32 = (uint32_t)number;
      break;
    }
    case c_m3Type_i64: {
      int64_t number = 0;
      JS_ToBigInt64(ctx, &number, argv[3]);
      value.value.i64 = (uint64_t)number;
      break;
    }
    case c_m3Type_f32: {
      double number = 0;
      JS_ToFloat64(ctx, &number, argv[3]);
      value.value.f32 = (float)number;
      break;
    }
    case c_m3Type_f64: {
      double number = 0;
      JS_ToFloat64(ctx, &number, argv[3]);
      value.value.f64 = number;
      break;
    }
    default:
      return JS_ThrowTypeError(ctx, "unsupported WebAssembly global type");
  }
  if (m3_SetGlobal(global, &value) != m3Err_none) {
    return JS_ThrowTypeError(ctx, "unable to set the WebAssembly global");
  }
  return JS_UNDEFINED;
}

static JSValue native_export_kind(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  wasm_instance_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *name = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  IM3Function function = NULL;
  const char *kind = NULL;
  if (m3_FindFunctionIn(&function, instance->module, name) == m3Err_none) {
    kind = "function";
  } else {
    uint32_t memory_index = 0;
    if (m3_FindExportedMemory(instance->module, name, &memory_index) == m3Err_none) {
      kind = "memory";
    } else if (m3_FindGlobal(instance->module, name) != NULL) {
      kind = "global";
    }
  }
  JS_FreeCString(ctx, name);
  return kind != NULL ? JS_NewString(ctx, kind) : JS_NewString(ctx, "");
}

static JSValue native_memory_buffer(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_instance_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  size_t size = 0;
  uint8_t *memory = m3_GetMemory(instance->module, &size, 0);
  if (memory == NULL) {
    return JS_NULL;
  }
  return JS_NewArrayBuffer(ctx, memory, size, NULL, NULL, false);
}

static JSValue native_memory_size(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  wasm_instance_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  return JS_NewInt64(ctx, (int64_t)m3_GetMemorySize(instance->module, 0));
}

/* ------------------------------------------------------------------------- */
/* Host function imports                                                     */
/* ------------------------------------------------------------------------- */

typedef struct wasm_import_binding {
  jsrt_context_t *context;
  JSValue callback;
  char *signature;
  struct wasm_import_binding *next;
} wasm_import_binding;

static wasm_import_binding *import_bindings;

static const void *wasm_import_call(IM3Runtime runtime, IM3ImportContext ctx,
                                    uint64_t *sp, void *mem) {
  (void)runtime;
  (void)mem;
  wasm_import_binding *binding = (wasm_import_binding *)ctx->userdata;
  if (binding == NULL) {
    return "host import is gone";
  }
  JSContext *js = jsrt_context_js(binding->context);
  uint64_t *return_slot = sp;
  uint64_t *arguments = sp + 1;
  const char *signature = binding->signature;
  char return_type = signature[0];
  const char *cursor = strchr(signature, '(');
  if (cursor == NULL) {
    cursor = "";
  } else {
    cursor++;
  }
  JSValue argv[16];
  int argc = 0;
  while (*cursor != '\0' && *cursor != ')' && argc < 16) {
    switch (*cursor) {
      case 'i':
        argv[argc] = JS_NewInt32(js, *(int32_t *)&arguments[argc]);
        break;
      case 'I':
        argv[argc] = JS_NewBigInt64(js, *(int64_t *)&arguments[argc]);
        break;
      case 'f':
        argv[argc] = JS_NewFloat64(js, *(float *)&arguments[argc]);
        break;
      case 'F':
        argv[argc] = JS_NewFloat64(js, *(double *)&arguments[argc]);
        break;
      default:
        argv[argc] = JS_UNDEFINED;
        break;
    }
    argc++;
    cursor++;
  }
  JSValue result = JS_Call(js, binding->callback, JS_UNDEFINED, argc, argv);
  for (int i = 0; i < argc; i++) {
    JS_FreeValue(js, argv[i]);
  }
  if (JS_IsException(result)) {
    JS_FreeValue(js, JS_GetException(js));
    return "host function threw";
  }
  if (return_type != 'v') {
    switch (return_type) {
      case 'i': {
        int32_t value = 0;
        JS_ToInt32(js, &value, result);
        *(int32_t *)return_slot = value;
        break;
      }
      case 'I': {
        int64_t value = 0;
        JS_ToBigInt64(js, &value, result);
        *(int64_t *)return_slot = value;
        break;
      }
      case 'f': {
        double value = 0;
        JS_ToFloat64(js, &value, result);
        *(float *)return_slot = (float)value;
        break;
      }
      case 'F': {
        double value = 0;
        JS_ToFloat64(js, &value, result);
        *(double *)return_slot = value;
        break;
      }
      default:
        break;
    }
  }
  JS_FreeValue(js, result);
  return NULL;
}

static JSValue native_link_global(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 5) {
    return JS_ThrowTypeError(
        ctx, "linkGlobal requires (instance, module, name, type, value)");
  }
  wasm_instance_t *instance = instance_from(ctx, argv[0]);
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *module_name = JS_ToCString(ctx, argv[1]);
  const char *field_name = JS_ToCString(ctx, argv[2]);
  const char *type_name = JS_ToCString(ctx, argv[3]);
  if (module_name == NULL || field_name == NULL || type_name == NULL) {
    if (module_name != NULL) JS_FreeCString(ctx, module_name);
    if (field_name != NULL) JS_FreeCString(ctx, field_name);
    if (type_name != NULL) JS_FreeCString(ctx, type_name);
    return JS_ThrowTypeError(ctx, "invalid global import");
  }
  M3TaggedValue tagged;
  memset(&tagged, 0, sizeof(tagged));
  switch (type_name[0]) {
    case 'i':
      tagged.type = c_m3Type_i32;
      JS_ToInt32(ctx, (int32_t *)&tagged.value.i32, argv[4]);
      break;
    case 'I':
      tagged.type = c_m3Type_i64;
      JS_ToBigInt64(ctx, (int64_t *)&tagged.value.i64, argv[4]);
      break;
    case 'f': {
      double value = 0;
      JS_ToFloat64(ctx, &value, argv[4]);
      tagged.type = c_m3Type_f32;
      tagged.value.f32 = (float)value;
      break;
    }
    case 'F':
      tagged.type = c_m3Type_f64;
      JS_ToFloat64(ctx, &tagged.value.f64, argv[4]);
      break;
    default:
      JS_FreeCString(ctx, module_name);
      JS_FreeCString(ctx, field_name);
      JS_FreeCString(ctx, type_name);
      return JS_ThrowTypeError(ctx, "unsupported global type");
  }
  M3Result result = m3_LinkGlobal(instance->module, module_name, field_name,
                                  &tagged);
  JS_FreeCString(ctx, module_name);
  JS_FreeCString(ctx, field_name);
  JS_FreeCString(ctx, type_name);
  if (result != m3Err_none) {
    return wasm_error(ctx, "LinkError", result);
  }
  return JS_UNDEFINED;
}

static JSValue native_link_import(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 5) {
    return JS_ThrowTypeError(
        ctx, "linkImport requires (instance, module, name, signature, callback)");
  }
  wasm_instance_t *instance = instance_from(ctx, argv[0]);
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  const char *module_name = JS_ToCString(ctx, argv[1]);
  const char *field_name = JS_ToCString(ctx, argv[2]);
  const char *signature = JS_ToCString(ctx, argv[3]);
  if (module_name == NULL || field_name == NULL || signature == NULL ||
      !JS_IsFunction(ctx, argv[4])) {
    if (module_name != NULL) JS_FreeCString(ctx, module_name);
    if (field_name != NULL) JS_FreeCString(ctx, field_name);
    if (signature != NULL) JS_FreeCString(ctx, signature);
    return JS_ThrowTypeError(ctx, "invalid import binding");
  }
  wasm_import_binding *binding = calloc(1, sizeof(*binding));
  if (binding == NULL) {
    JS_FreeCString(ctx, module_name);
    JS_FreeCString(ctx, field_name);
    JS_FreeCString(ctx, signature);
    return JS_ThrowOutOfMemory(ctx);
  }
  binding->context = jsrt_context_owner(ctx);
  binding->callback = JS_DupValue(ctx, argv[4]);
  binding->signature = strdup(signature);
  binding->next = import_bindings;
  import_bindings = binding;
  M3Result result = m3_LinkRawFunctionEx(instance->module, module_name, field_name,
                                         signature, wasm_import_call, binding);
  JS_FreeCString(ctx, module_name);
  JS_FreeCString(ctx, field_name);
  JS_FreeCString(ctx, signature);
  if (result != m3Err_none) {
    return wasm_error(ctx, "LinkError", result);
  }
  return JS_UNDEFINED;
}

/* ------------------------------------------------------------------------- */
/* Function calls                                                            */
/* ------------------------------------------------------------------------- */

static JSValue invoke_export(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  int64_t instance_id = 0;
  JS_ToInt64(ctx, &instance_id, func_data[0]);
  wasm_instance_t *instance = find_instance((uint64_t)instance_id);
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "WebAssembly instance has been destroyed");
  }
  const char *name = JS_ToCString(ctx, func_data[1]);
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  IM3Function function = NULL;
  M3Result result = m3_FindFunctionIn(&function, instance->module, name);
  JS_FreeCString(ctx, name);
  if (result != m3Err_none) {
    return wasm_error(ctx, "LinkError", result);
  }
  uint32_t arg_count = m3_GetArgCount(function);
  if ((uint32_t)argc != arg_count) {
    return wasm_error(ctx, "LinkError", "argument count mismatch");
  }
  uint64_t *storage = calloc(arg_count != 0 ? arg_count : 1, sizeof(uint64_t));
  const void **arg_ptrs = calloc(arg_count != 0 ? arg_count : 1, sizeof(void *));
  if (storage == NULL || arg_ptrs == NULL) {
    free(storage);
    free(arg_ptrs);
    return JS_ThrowOutOfMemory(ctx);
  }
  for (uint32_t i = 0; i < arg_count; i++) {
    M3ValueType type = m3_GetArgType(function, i);
    switch (type) {
      case c_m3Type_i32: {
        int32_t value = 0;
        JS_ToInt32(ctx, &value, argv[i]);
        *(int32_t *)&storage[i] = value;
        break;
      }
      case c_m3Type_i64: {
        int64_t value = 0;
        JS_ToBigInt64(ctx, &value, argv[i]);
        *(int64_t *)&storage[i] = value;
        break;
      }
      case c_m3Type_f32: {
        double value = 0;
        JS_ToFloat64(ctx, &value, argv[i]);
        *(float *)&storage[i] = (float)value;
        break;
      }
      case c_m3Type_f64: {
        double value = 0;
        JS_ToFloat64(ctx, &value, argv[i]);
        *(double *)&storage[i] = value;
        break;
      }
      default:
        free(storage);
        free(arg_ptrs);
        return wasm_error(ctx, "LinkError", "unsupported argument type");
    }
    arg_ptrs[i] = &storage[i];
  }
  result = m3_Call(function, arg_count, arg_ptrs);
  free(storage);
  free(arg_ptrs);
  if (result != m3Err_none) {
    return wasm_error(ctx, "RuntimeError", result);
  }
  uint32_t ret_count = m3_GetRetCount(function);
  if (ret_count == 0) {
    return JS_UNDEFINED;
  }
  uint64_t *results = calloc(ret_count, sizeof(uint64_t));
  const void **ret_ptrs = calloc(ret_count, sizeof(void *));
  if (results == NULL || ret_ptrs == NULL) {
    free(results);
    free(ret_ptrs);
    return JS_ThrowOutOfMemory(ctx);
  }
  for (uint32_t i = 0; i < ret_count; i++) {
    ret_ptrs[i] = &results[i];
  }
  result = m3_GetResults(function, ret_count, ret_ptrs);
  if (result != m3Err_none) {
    free(results);
    free(ret_ptrs);
    return wasm_error(ctx, "RuntimeError", result);
  }
  JSValue output;
  if (ret_count == 1) {
    switch (m3_GetRetType(function, 0)) {
      case c_m3Type_i32:
        output = JS_NewInt32(ctx, *(int32_t *)&results[0]);
        break;
      case c_m3Type_i64:
        output = JS_NewBigInt64(ctx, *(int64_t *)&results[0]);
        break;
      case c_m3Type_f32:
        output = JS_NewFloat64(ctx, *(float *)&results[0]);
        break;
      case c_m3Type_f64:
        output = JS_NewFloat64(ctx, *(double *)&results[0]);
        break;
      default:
        output = JS_UNDEFINED;
        break;
    }
  } else {
    output = JS_NewArray(ctx);
    for (uint32_t i = 0; i < ret_count; i++) {
      JS_SetPropertyUint32(ctx, output, i, JS_UNDEFINED);
    }
  }
  free(results);
  free(ret_ptrs);
  return output;
}

static JSValue native_make_function(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  wasm_instance_t *instance = argc >= 1 ? instance_from(ctx, argv[0]) : NULL;
  if (instance == NULL) {
    return JS_ThrowTypeError(ctx, "invalid WebAssembly instance");
  }
  JSValue data[2];
  data[0] = JS_NewInt64(ctx, (int64_t)instance->id);
  data[1] = JS_DupValue(ctx, argv[1]);
  JSValue function = JS_NewCFunctionData(ctx, invoke_export, 0, 0, 2, data);
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  return function;
}

static void wasm_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  wasm_import_binding **link = &import_bindings;
  while (*link != NULL) {
    wasm_import_binding *binding = *link;
    if (binding->context == context) {
      *link = binding->next;
      JS_FreeValue(jsrt_context_js(context), binding->callback);
      free(binding->signature);
      free(binding);
      continue;
    }
    link = &binding->next;
  }
  for (size_t i = instance_count; i > 0; i--) {
    wasm_instance_t *instance = instances[i - 1];
    if (instance->context != context) {
      continue;
    }
    remove_instance(instance);
    m3_FreeRuntime(instance->runtime);
    m3_FreeEnvironment(instance->env);
    free(instance->wasm_bytes);
    free(instance);
  }
}

int jsrt_wasm_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, wasm_cleanup, context);
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
#define DEFINE(name, fn, length)                                             \
  JS_DefinePropertyValueStr(ctx, native, name,                               \
                            JS_NewCFunction(ctx, fn, name, length),          \
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE)
  DEFINE("validate", native_validate, 1);
  DEFINE("instantiate", native_instantiate, 1);
  DEFINE("exportKind", native_export_kind, 2);
  DEFINE("getGlobal", native_get_global, 2);
  DEFINE("setGlobal", native_set_global, 4);
  DEFINE("makeFunction", native_make_function, 2);
  DEFINE("memoryBuffer", native_memory_buffer, 1);
  DEFINE("memorySize", native_memory_size, 1);
  DEFINE("linkImport", native_link_import, 5);
  DEFINE("linkGlobal", native_link_global, 5);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_wasm", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:wasm", jsrt_wasm_qbc,
                                      jsrt_wasm_qbc_size);
}
