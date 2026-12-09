/*
 * napi — a Node-API subset on QuickJS and a .node dynamic module loader.
 *
 * napi_value handles wrap QuickJS values with handle-scope lifetimes; napi_env
 * is per loaded addon. No V8 API is provided. Async work uses the general
 * thread pool (uv_queue_work-style entry points can be layered on top).
 */
#define _GNU_SOURCE
#include "napi/module.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"
#include "quickjs.h"
#include <node_api.h>

extern const uint8_t jsrt_napi_qbc[];
extern const uint32_t jsrt_napi_qbc_size;

typedef struct napi_value__ {
  JSValue value;
  struct napi_value__ *next;
} napi_value__;

typedef struct napi_env__ {
  jsrt_context_t *context;
  JSContext *ctx;
  napi_value values;
  JSValue last_exception;
  bool pending;
  bool has_exception;
  struct napi_env__ *next_env;
} napi_env__;

struct napi_callback_info__ {
  napi_value this_value;
  napi_value *argv;
  size_t argc;
  void *data;
};

struct napi_handle_scope__ {
  napi_value mark;
};

struct napi_escapable_handle_scope__ {
  napi_handle_scope scope;
  struct napi_escapable_handle_scope__ *unused;
};

static JSValue napi_load_error(JSContext *ctx, const char *code, const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message",
                            JS_NewString(ctx, message != NULL ? message : "napi error"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static void free_values_until(napi_env env, napi_value mark) {
  while (env->values != (napi_value__ *)mark && env->values != NULL) {
    napi_value__ *wrapper = env->values;
    env->values = wrapper->next;
    JS_FreeValue(env->ctx, wrapper->value);
    free(wrapper);
  }
}

static napi_env__ *env_list;
static void *get_wrap_object(JSContext *ctx, JSValueConst value);
static napi_env__ *last_env;

typedef struct napi_async_work__ {
  napi_env env;
  napi_async_execute_callback execute;
  napi_async_complete_callback complete;
  void *data;
  bool queued;
} napi_async_work__;

typedef struct uv_loop_s uv_loop_t;
typedef struct uv_work_s uv_work_t;

static napi_env env_from_pointer(void *pointer) {
  return (napi_env)pointer;
}

static napi_value wrap_value(napi_env env, JSValue value) {
  napi_value__ *wrapper = calloc(1, sizeof(*wrapper));
  if (wrapper == NULL) {
    JS_FreeValue(env->ctx, value);
    return NULL;
  }
  wrapper->value = value;
  wrapper->next = env->values;
  env->values = wrapper;
  return (napi_value)wrapper;
}

static JSValue unwrap_value(napi_env env, napi_value value) {
  (void)env;
  if (value == NULL) {
    return JS_UNDEFINED;
  }
  return ((napi_value__ *)value)->value;
}

static napi_status pending_exception(napi_env env) {
  if (!env->pending) {
    env->last_exception = JS_GetException(env->ctx);
    env->pending = true;
  }
  return napi_pending_exception;
}

static napi_status set_exception(napi_env env, JSValue error) {
  if (env->pending) {
    JS_FreeValue(env->ctx, error);
    return napi_pending_exception;
  }
  env->last_exception = error;
  env->pending = true;
  return napi_ok;
}

static napi_value make_error(napi_env env, const char *code, const char *message) {
  JSValue error = JS_NewError(env->ctx);
  if (JS_IsException(error)) {
    return NULL;
  }
  if (code != NULL) {
    JS_SetPropertyStr(env->ctx, error, "code",
                      JS_NewString(env->ctx, code));
  }
  if (message != NULL) {
    JS_SetPropertyStr(env->ctx, error, "message",
                      JS_NewString(env->ctx, message));
  }
  return wrap_value(env, error);
}

/* ------------------------------------------------------------------------- */
/* Status and primitive helpers                                              */
/* ------------------------------------------------------------------------- */

napi_status napi_get_last_error_info(napi_env env, const napi_extended_error_info **result) {
  (void)env;
  static napi_extended_error_info info;
  info.error_message = "";
  info.engine_error_code = 0;
  info.engine_reserved = NULL;
  info.error_code = napi_ok;
  *result = &info;
  return napi_ok;
}

napi_status napi_get_undefined(napi_env env, napi_value *result) {
  *result = wrap_value(env, JS_UNDEFINED);
  return napi_ok;
}

napi_status napi_get_null(napi_env env, napi_value *result) {
  *result = wrap_value(env, JS_NULL);
  return napi_ok;
}

napi_status napi_get_global(napi_env env, napi_value *result) {
  JSValue global = JS_GetGlobalObject(env->ctx);
  *result = wrap_value(env, global);
  return napi_ok;
}

napi_status napi_get_boolean(napi_env env, bool value, napi_value *result) {
  *result = wrap_value(env, JS_NewBool(env->ctx, value));
  return napi_ok;
}

napi_status napi_create_int32(napi_env env, int32_t value, napi_value *result) {
  *result = wrap_value(env, JS_NewInt32(env->ctx, value));
  return napi_ok;
}

napi_status napi_create_uint32(napi_env env, uint32_t value, napi_value *result) {
  *result = wrap_value(env, JS_NewUint32(env->ctx, value));
  return napi_ok;
}

napi_status napi_create_int64(napi_env env, int64_t value, napi_value *result) {
  *result = wrap_value(env, JS_NewInt64(env->ctx, value));
  return napi_ok;
}

napi_status napi_create_double(napi_env env, double value, napi_value *result) {
  *result = wrap_value(env, JS_NewFloat64(env->ctx, value));
  return napi_ok;
}

napi_status napi_create_string_utf8(napi_env env, const char *str, size_t length,
                                    napi_value *result) {
  if (str == NULL) {
    return napi_invalid_arg;
  }
  if (length == (size_t)-1) {
    length = strlen(str);
  }
  *result = wrap_value(env, JS_NewStringLen(env->ctx, str, length));
  return napi_ok;
}

napi_status napi_get_value_int32(napi_env env, napi_value value, int32_t *result) {
  JSValue input = unwrap_value(env, value);
  if (!JS_IsNumber(input)) {
    return napi_number_expected;
  }
  int32_t output = 0;
  if (JS_ToInt32(env->ctx, &output, input) < 0) {
    return pending_exception(env);
  }
  *result = output;
  return napi_ok;
}

napi_status napi_get_value_uint32(napi_env env, napi_value value, uint32_t *result) {
  JSValue input = unwrap_value(env, value);
  uint32_t output = 0;
  if (JS_ToUint32(env->ctx, &output, input) < 0) {
    return pending_exception(env);
  }
  *result = output;
  return napi_ok;
}

napi_status napi_get_value_int64(napi_env env, napi_value value, int64_t *result) {
  JSValue input = unwrap_value(env, value);
  int64_t output = 0;
  if (JS_ToInt64(env->ctx, &output, input) < 0) {
    return pending_exception(env);
  }
  *result = output;
  return napi_ok;
}

napi_status napi_get_value_double(napi_env env, napi_value value, double *result) {
  JSValue input = unwrap_value(env, value);
  double output = 0;
  if (JS_ToFloat64(env->ctx, &output, input) < 0) {
    return pending_exception(env);
  }
  *result = output;
  return napi_ok;
}

napi_status napi_get_value_bool(napi_env env, napi_value value, bool *result) {
  JSValue input = unwrap_value(env, value);
  if (!JS_IsBool(input)) {
    return napi_boolean_expected;
  }
  *result = JS_ToBool(env->ctx, input) != 0;
  return napi_ok;
}

napi_status napi_get_value_string_utf8(napi_env env, napi_value value, char *buf,
                                       size_t bufsize, size_t *result) {
  size_t length = 0;
  const char *text = JS_ToCStringLen(env->ctx, &length, unwrap_value(env, value));
  if (text == NULL) {
    return pending_exception(env);
  }
  if (result != NULL) {
    *result = length;
  }
  if (buf != NULL && bufsize > 0) {
    size_t copy = length < bufsize - 1 ? length : bufsize - 1;
    memcpy(buf, text, copy);
    buf[copy] = '\0';
  }
  JS_FreeCString(env->ctx, text);
  return napi_ok;
}

napi_status napi_typeof(napi_env env, napi_value value, napi_valuetype *result) {
  JSValue input = unwrap_value(env, value);
  if (JS_IsUndefined(input)) {
    *result = napi_undefined;
  } else if (JS_IsNull(input)) {
    *result = napi_null;
  } else if (JS_IsBool(input)) {
    *result = napi_boolean;
  } else if (JS_IsNumber(input)) {
    *result = napi_number;
  } else if (JS_IsString(input)) {
    *result = napi_string;
  } else if (JS_IsSymbol(input)) {
    *result = napi_symbol;
  } else if (JS_IsBigInt(env->ctx, input)) {
    *result = napi_bigint;
  } else if (JS_IsFunction(env->ctx, input)) {
    *result = napi_function;
  } else if (get_wrap_object(env->ctx, input) != NULL) {
    *result = napi_external;
  } else {
    *result = napi_object;
  }
  return napi_ok;
}

napi_status napi_is_array(napi_env env, napi_value value, bool *result) {
  *result = JS_IsArray(env->ctx, unwrap_value(env, value));
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Objects and properties                                                    */
/* ------------------------------------------------------------------------- */

napi_status napi_create_object(napi_env env, napi_value *result) {
  *result = wrap_value(env, JS_NewObject(env->ctx));
  return napi_ok;
}

napi_status napi_create_array(napi_env env, napi_value *result) {
  *result = wrap_value(env, JS_NewArray(env->ctx));
  return napi_ok;
}

napi_status napi_create_array_with_length(napi_env env, size_t length,
                                          napi_value *result) {
  JSValue array = JS_NewArray(env->ctx);
  JS_SetPropertyStr(env->ctx, array, "length", JS_NewInt64(env->ctx, (int64_t)length));
  *result = wrap_value(env, array);
  return napi_ok;
}

napi_status napi_set_named_property(napi_env env, napi_value object,
                                    const char *name, napi_value value) {
  JS_SetPropertyStr(env->ctx, unwrap_value(env, object), name,
                    JS_DupValue(env->ctx, unwrap_value(env, value)));
  return napi_ok;
}

napi_status napi_get_named_property(napi_env env, napi_value object,
                                    const char *name, napi_value *result) {
  *result = wrap_value(env, JS_GetPropertyStr(env->ctx, unwrap_value(env, object), name));
  return napi_ok;
}

napi_status napi_has_named_property(napi_env env, napi_value object,
                                    const char *name, bool *result) {
  JSValue value = unwrap_value(env, object);
  *result = JS_HasProperty(env->ctx, value, JS_NewAtom(env->ctx, name)) > 0;
  return napi_ok;
}

napi_status napi_set_element(napi_env env, napi_value object, uint32_t index,
                             napi_value value) {
  JS_SetPropertyUint32(env->ctx, unwrap_value(env, object), index,
                       JS_DupValue(env->ctx, unwrap_value(env, value)));
  return napi_ok;
}

napi_status napi_get_element(napi_env env, napi_value object, uint32_t index,
                             napi_value *result) {
  *result = wrap_value(env, JS_GetPropertyUint32(env->ctx, unwrap_value(env, object), index));
  return napi_ok;
}

napi_status napi_get_property_names(napi_env env, napi_value object,
                                    napi_value *result) {
  JSPropertyEnum *table = NULL;
  uint32_t length = 0;
  if (JS_GetOwnPropertyNames(env->ctx, &table, &length, unwrap_value(env, object),
                             JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
    return pending_exception(env);
  }
  JSValue array = JS_NewArray(env->ctx);
  for (uint32_t i = 0; i < length; i++) {
    JS_SetPropertyUint32(env->ctx, array, i, JS_AtomToString(env->ctx, table[i].atom));
  }
  JS_FreePropertyEnum(env->ctx, table, length);
  *result = wrap_value(env, array);
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Errors and exceptions                                                     */
/* ------------------------------------------------------------------------- */

napi_status napi_throw(napi_env env, napi_value error) {
  return set_exception(env, JS_DupValue(env->ctx, unwrap_value(env, error)));
}

napi_status napi_throw_error(napi_env env, const char *code, const char *message) {
  napi_value error = make_error(env, code, message);
  return error == NULL ? napi_generic_failure : set_exception(env, unwrap_value(env, error));
}

napi_status napi_throw_type_error(napi_env env, const char *code, const char *message) {
  JSValue error = JS_NewError(env->ctx);
  JS_SetPropertyStr(env->ctx, error, "name", JS_NewString(env->ctx, "TypeError"));
  JS_SetPropertyStr(env->ctx, error, "message",
                    JS_NewString(env->ctx, message != NULL ? message : "TypeError"));
  if (code != NULL) {
    JS_SetPropertyStr(env->ctx, error, "code", JS_NewString(env->ctx, code));
  }
  return set_exception(env, error);
}

napi_status napi_throw_range_error(napi_env env, const char *code, const char *message) {
  JSValue error = JS_NewError(env->ctx);
  JS_SetPropertyStr(env->ctx, error, "name", JS_NewString(env->ctx, "RangeError"));
  JS_SetPropertyStr(env->ctx, error, "message",
                    JS_NewString(env->ctx, message != NULL ? message : "RangeError"));
  if (code != NULL) {
    JS_SetPropertyStr(env->ctx, error, "code", JS_NewString(env->ctx, code));
  }
  return set_exception(env, error);
}

napi_status napi_create_error(napi_env env, napi_value code, napi_value message,
                              napi_value *result) {
  (void)code;
  JSValue error = JS_NewError(env->ctx);
  if (message != NULL) {
    size_t length = 0;
    const char *text = JS_ToCStringLen(env->ctx, &length, unwrap_value(env, message));
    if (text != NULL) {
      JS_SetPropertyStr(env->ctx, error, "message", JS_NewStringLen(env->ctx, text, length));
      JS_FreeCString(env->ctx, text);
    }
  }
  *result = wrap_value(env, error);
  return napi_ok;
}

napi_status napi_create_type_error(napi_env env, napi_value code, napi_value message,
                                   napi_value *result) {
  (void)code;
  (void)message;
  JSValue error = JS_NewError(env->ctx);
  JS_SetPropertyStr(env->ctx, error, "name", JS_NewString(env->ctx, "TypeError"));
  *result = wrap_value(env, error);
  return napi_ok;
}

napi_status napi_is_exception_pending(napi_env env, bool *result) {
  *result = env->pending;
  return napi_ok;
}

napi_status napi_get_and_clear_last_exception(napi_env env, napi_value *result) {
  if (!env->pending) {
    *result = wrap_value(env, JS_UNDEFINED);
    return napi_ok;
  }
  env->pending = false;
  *result = wrap_value(env, env->last_exception);
  env->last_exception = JS_UNDEFINED;
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Functions and callbacks                                                   */
/* ------------------------------------------------------------------------- */

static JSValue napi_function_trampoline(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv, int magic,
                                        JSValue *func_data) {
  (void)magic;
  int64_t env_pointer = 0;
  int64_t callback_pointer = 0;
  int64_t data_pointer = 0;
  JS_ToInt64(ctx, &env_pointer, func_data[0]);
  JS_ToInt64(ctx, &callback_pointer, func_data[1]);
  JS_ToInt64(ctx, &data_pointer, func_data[2]);
  napi_env env = env_from_pointer((void *)(intptr_t)env_pointer);
  if (env == NULL) {
    return JS_ThrowInternalError(ctx, "napi environment is gone");
  }
  napi_callback callback = (napi_callback)(intptr_t)callback_pointer;
  napi_value mark = env->values;
  struct napi_callback_info__ info;
  memset(&info, 0, sizeof(info));
  info.argc = (size_t)argc;
  info.argv = calloc((size_t)argc, sizeof(napi_value));
  if (argc > 0 && info.argv == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  for (int i = 0; i < argc; i++) {
    info.argv[i] = wrap_value(env, JS_DupValue(ctx, argv[i]));
  }
  info.this_value = wrap_value(env, JS_DupValue(ctx, this_val));
  info.data = (void *)(intptr_t)data_pointer;
  napi_value result = callback(env, &info);
  JSValue output = result != NULL ? JS_DupValue(ctx, ((napi_value__ *)result)->value)
                                  : JS_UNDEFINED;
  JSValue exception = JS_UNDEFINED;
  bool pending = env->pending;
  if (pending) {
    exception = env->last_exception;
    env->last_exception = JS_UNDEFINED;
    env->pending = false;
    JS_FreeValue(ctx, output);
  }
  free(info.argv);
  free_values_until(env, mark);
  return pending ? exception : output;
}

napi_status napi_create_function(napi_env env, const char *utf8name, size_t length,
                                 napi_callback cb, void *data, napi_value *result) {
  (void)length;
  JSValue function_data[3];
  function_data[0] = JS_NewInt64(env->ctx, (int64_t)(intptr_t)env);
  function_data[1] = JS_NewInt64(env->ctx, (int64_t)(intptr_t)cb);
  function_data[2] = JS_NewInt64(env->ctx, (int64_t)(intptr_t)data);
  JSValue function = JS_NewCFunctionData(env->ctx, napi_function_trampoline, 0, 0, 3,
                                         function_data);
  for (int i = 0; i < 3; i++) {
    JS_FreeValue(env->ctx, function_data[i]);
  }
  if (utf8name != NULL) {
    JS_DefinePropertyValueStr(env->ctx, function, "name",
                              JS_NewString(env->ctx, utf8name),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  }
  *result = wrap_value(env, function);
  return napi_ok;
}

napi_status napi_get_cb_info(napi_env env, napi_callback_info cbinfo, size_t *argc,
                             napi_value *argv, napi_value *this_arg, void **data) {
  (void)env;
  if (cbinfo == NULL) {
    return napi_invalid_arg;
  }
  size_t capacity = argc != NULL ? *argc : 0;
  size_t copy = capacity < cbinfo->argc ? capacity : cbinfo->argc;
  if (argv != NULL) {
    for (size_t i = 0; i < copy; i++) {
      argv[i] = cbinfo->argv[i];
    }
  }
  if (argc != NULL) {
    *argc = cbinfo->argc;
  }
  if (this_arg != NULL) {
    *this_arg = cbinfo->this_value;
  }
  if (data != NULL) {
    *data = cbinfo->data;
  }
  return napi_ok;
}

napi_status napi_call_function(napi_env env, napi_value recv, napi_value func,
                               size_t argc, const napi_value *argv, napi_value *result) {
  JSValue *values = calloc(argc != 0 ? argc : 1, sizeof(JSValue));
  if (values == NULL) {
    return napi_generic_failure;
  }
  for (size_t i = 0; i < argc; i++) {
    values[i] = unwrap_value(env, argv[i]);
  }
  JSValue output = JS_Call(env->ctx, unwrap_value(env, func), unwrap_value(env, recv),
                           (int)argc, values);
  free(values);
  if (JS_IsException(output)) {
    return pending_exception(env);
  }
  if (result != NULL) {
    *result = wrap_value(env, output);
  } else {
    JS_FreeValue(env->ctx, output);
  }
  return napi_ok;
}

napi_status napi_get_new_target(napi_env env, napi_callback_info cbinfo,
                                napi_value *result) {
  (void)env;
  (void)cbinfo;
  *result = NULL;
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Handle scopes                                                             */
/* ------------------------------------------------------------------------- */

napi_status napi_open_handle_scope(napi_env env, napi_handle_scope *result) {
  struct napi_handle_scope__ *scope = calloc(1, sizeof(*scope));
  if (scope == NULL) {
    return napi_generic_failure;
  }
  scope->mark = env->values;
  *result = scope;
  return napi_ok;
}

napi_status napi_close_handle_scope(napi_env env, napi_handle_scope scope) {
  if (scope == NULL) {
    return napi_invalid_arg;
  }
  while (env->values != scope->mark) {
    napi_value__ *wrapper = env->values;
    env->values = wrapper->next;
    JS_FreeValue(env->ctx, wrapper->value);
    free(wrapper);
  }
  free(scope);
  return napi_ok;
}

napi_status napi_open_escapable_handle_scope(napi_env env,
                                             napi_escapable_handle_scope *result) {
  struct napi_escapable_handle_scope__ *scope = calloc(1, sizeof(*scope));
  if (scope == NULL) {
    return napi_generic_failure;
  }
  napi_open_handle_scope(env, &scope->scope);
  *result = scope;
  return napi_ok;
}

napi_status napi_close_escapable_handle_scope(napi_env env,
                                              napi_escapable_handle_scope scope) {
  if (scope == NULL) {
    return napi_invalid_arg;
  }
  napi_close_handle_scope(env, scope->scope);
  free(scope);
  return napi_ok;
}

napi_status napi_escape_handle(napi_env env, napi_escapable_handle_scope scope,
                               napi_value escapee, napi_value *result) {
  (void)env;
  (void)scope;
  *result = escapee;
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Buffers                                                                   */
/* ------------------------------------------------------------------------- */

napi_status napi_create_buffer(napi_env env, size_t length, void **data,
                               napi_value *result) {
  uint8_t *bytes = malloc(length != 0 ? length : 1);
  if (bytes == NULL) {
    return napi_generic_failure;
  }
  JSValue buffer = JS_NewArrayBufferCopy(env->ctx, bytes, length);
  free(bytes);
  if (data != NULL) {
    size_t total = 0;
    uint8_t *base = JS_GetArrayBuffer(env->ctx, &total, buffer);
    *data = base;
  }
  *result = wrap_value(env, buffer);
  return napi_ok;
}

napi_status napi_get_buffer_info(napi_env env, napi_value value, void **data,
                                 size_t *length) {
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(env->ctx, &total, unwrap_value(env, value));
  if (base == NULL) {
    return napi_invalid_arg;
  }
  if (data != NULL) {
    *data = base;
  }
  if (length != NULL) {
    *length = total;
  }
  return napi_ok;
}

napi_status napi_create_arraybuffer(napi_env env, size_t length, void **data,
                                    napi_value *result) {
  uint8_t *bytes = calloc(length != 0 ? length : 1, 1);
  if (bytes == NULL) {
    return napi_generic_failure;
  }
  JSValue buffer = JS_NewArrayBufferCopy(env->ctx, bytes, length);
  free(bytes);
  if (data != NULL) {
    size_t total = 0;
    *data = JS_GetArrayBuffer(env->ctx, &total, buffer);
  }
  *result = wrap_value(env, buffer);
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Module loading                                                            */
/* ------------------------------------------------------------------------- */

typedef napi_value (*napi_register_module_v1_fn)(napi_env, napi_value);

static JSValue native_load(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "napi.load requires a filename");
  }
  const char *filename = JS_ToCString(ctx, argv[0]);
  if (filename == NULL) {
    return JS_EXCEPTION;
  }
  void *handle = dlopen(filename, RTLD_NOW | RTLD_LOCAL);
  JS_FreeCString(ctx, filename);
  if (handle == NULL) {
    const char *message = dlerror();
    return napi_load_error(ctx, "ERR_DLOPEN_FAILED",
                           message != NULL ? message : "dlopen failed");
  }
  napi_register_module_v1_fn register_module =
      (napi_register_module_v1_fn)dlsym(handle, "napi_register_module_v1");
  if (register_module == NULL) {
    dlclose(handle);
    return napi_load_error(ctx, "ERR_DLOPEN_FAILED",
                           "addon does not export napi_register_module_v1");
  }
  napi_env__ *env = calloc(1, sizeof(*env));
  if (env == NULL) {
    dlclose(handle);
    return JS_ThrowOutOfMemory(ctx);
  }
  env->context = jsrt_context_owner(ctx);
  env->ctx = ctx;
  env->last_exception = JS_UNDEFINED;
  env->next_env = env_list;
  env_list = env;
  last_env = env;
  JSValue exports = JS_NewObject(ctx);
  napi_value exports_wrapper = wrap_value(env, JS_DupValue(ctx, exports));
  napi_value result = register_module((napi_env)env, exports_wrapper);
  JSValue output = result != NULL ? JS_DupValue(ctx, ((napi_value__ *)result)->value)
                                  : JS_DupValue(ctx, exports);
  if (env->pending) {
    JSValue exception = env->last_exception;
    env->last_exception = JS_UNDEFINED;
    env->pending = false;
    JS_FreeValue(ctx, output);
    JS_FreeValue(ctx, exports);
    return exception;
  }
  JS_FreeValue(ctx, exports);
  return output;
}

static void napi_cleanup_classes(jsrt_context_t *context);

static void napi_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  napi_env__ **link = &env_list;
  while (*link != NULL) {
    napi_env__ *env = *link;
    if (env->context == context) {
      while (env->values != NULL) {
        napi_value__ *wrapper = env->values;
        env->values = wrapper->next;
        JS_FreeValue(env->ctx, wrapper->value);
        free(wrapper);
      }
      if (!JS_IsUndefined(env->last_exception)) {
        JS_FreeValue(env->ctx, env->last_exception);
      }
      *link = env->next_env;
      free(env);
      continue;
    }
    link = &env->next_env;
  }
  napi_cleanup_classes(context);
}


/* ------------------------------------------------------------------------- */
/* Classes, wrapping, externals and references                               */
/* ------------------------------------------------------------------------- */

typedef struct {
  void *data;
  napi_finalize finalize;
  void *hint;
} napi_wrap_data;

typedef struct napi_ref__ {
  JSValue value;
} napi_ref__;

static JSClassID napi_wrap_class_id;
static bool napi_wrap_class_created;

static void napi_wrap_finalizer(JSRuntime *rt, JSValue value) {
  (void)rt;
  napi_wrap_data *data = JS_GetOpaque(value, napi_wrap_class_id);
  if (data == NULL) {
    return;
  }
  if (data->finalize != NULL) {
    data->finalize(NULL, data->data, data->hint);
  }
  free(data);
}

static const JSClassDef k_napi_wrap_class = {
    .class_name = "NapiWrap",
    .finalizer = napi_wrap_finalizer,
};

static void ensure_wrap_class(JSContext *ctx) {
  if (!napi_wrap_class_created) {
    JS_NewClassID(&napi_wrap_class_id);
    napi_wrap_class_created = true;
  }
  (void)JS_NewClass(JS_GetRuntime(ctx), napi_wrap_class_id, &k_napi_wrap_class);
}

static JSValue make_wrap_object(JSContext *ctx, void *native,
                                napi_finalize finalize, void *hint) {
  ensure_wrap_class(ctx);
  JSValue object = JS_NewObjectClass(ctx, (int)napi_wrap_class_id);
  if (JS_IsException(object)) {
    return object;
  }
  napi_wrap_data *data = calloc(1, sizeof(*data));
  if (data == NULL) {
    JS_FreeValue(ctx, object);
    return JS_ThrowOutOfMemory(ctx);
  }
  data->data = native;
  data->finalize = finalize;
  data->hint = hint;
  JS_SetOpaque(object, data);
  return object;
}

static void *get_wrap_object(JSContext *ctx, JSValueConst value) {
  if (!napi_wrap_class_created || !JS_IsObject(value)) {
    return NULL;
  }
  return JS_GetOpaque(value, napi_wrap_class_id);
}

static JSValue make_method_jsvalue(napi_env env, napi_callback callback,
                                   void *data) {
  JSValue values[3];
  values[0] = JS_NewInt64(env->ctx, (int64_t)(intptr_t)env);
  values[1] = JS_NewInt64(env->ctx, (int64_t)(intptr_t)callback);
  values[2] = JS_NewInt64(env->ctx, (int64_t)(intptr_t)data);
  JSValue function = JS_NewCFunctionData(env->ctx, napi_function_trampoline, 0, 0,
                                         3, values);
  for (int i = 0; i < 3; i++) {
    JS_FreeValue(env->ctx, values[i]);
  }
  return function;
}

typedef struct {
  napi_env env;
  napi_callback constructor;
  void *data;
  napi_property_descriptor *properties;
  size_t property_count;
  JSValue prototype;
  uint64_t context;
} napi_class_data;

static napi_class_data **class_registry;
static size_t class_registry_count;

static void napi_cleanup_classes(jsrt_context_t *context) {
  size_t write = 0;
  for (size_t i = 0; i < class_registry_count; i++) {
    napi_class_data *class_data = class_registry[i];
    if (class_data->context != (uint64_t)(uintptr_t)context) {
      class_registry[write++] = class_data;
      continue;
    }
    JS_FreeValue(jsrt_context_js(context), class_data->prototype);
    free(class_data);
  }
  class_registry_count = write;
}

static JSValue napi_class_trampoline(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv, int magic) {
  if (magic < 0 || (size_t)magic >= class_registry_count) {
    return JS_ThrowInternalError(ctx, "napi class is gone");
  }
  napi_class_data *class_data = class_registry[magic];
  napi_env env = class_data->env;
  napi_callback constructor = class_data->constructor;
  void *data_pointer = class_data->data;
  if (env == NULL) {
    return JS_ThrowInternalError(ctx, "napi environment is gone");
  }
  JSValue instance = JS_NewObjectProto(ctx, class_data->prototype);
  if (JS_IsException(instance)) {
    return instance;
  }
  napi_value mark = env->values;
  struct napi_callback_info__ info;
  memset(&info, 0, sizeof(info));
  info.argc = (size_t)argc;
  info.argv = calloc((size_t)argc, sizeof(napi_value));
  if (argc > 0 && info.argv == NULL) {
    JS_FreeValue(ctx, instance);
    return JS_ThrowOutOfMemory(ctx);
  }
  for (int i = 0; i < argc; i++) {
    info.argv[i] = wrap_value(env, JS_DupValue(ctx, argv[i]));
  }
  info.this_value = wrap_value(env, JS_DupValue(ctx, instance));
  info.data = data_pointer;
  napi_value result = constructor(env, &info);
  JSValue output = instance;
  if (result != NULL) {
    JSValue value = ((napi_value__ *)result)->value;
    if (!JS_IsUndefined(value) && !JS_IsNull(value)) {
      JS_FreeValue(ctx, output);
      output = JS_DupValue(ctx, value);
    }
  }
  JSValue exception = JS_UNDEFINED;
  bool pending = env->pending;
  if (pending) {
    exception = env->last_exception;
    env->last_exception = JS_UNDEFINED;
    env->pending = false;
    JS_FreeValue(ctx, output);
  }
  free(info.argv);
  free_values_until(env, mark);
  return pending ? exception : output;
}

napi_status napi_define_class(napi_env env, const char *utf8name, size_t length,
                              napi_callback constructor, void *data,
                              size_t property_count,
                              const napi_property_descriptor *properties,
                              napi_value *result) {
  (void)length;
  JSContext *ctx = env->ctx;
  napi_class_data *class_data = calloc(1, sizeof(*class_data));
  if (class_data == NULL) {
    return napi_generic_failure;
  }
  class_data->env = env;
  class_data->constructor = constructor;
  class_data->data = data;
  class_data->context = (uint64_t)(uintptr_t)env->context;
  napi_class_data **grown = realloc(class_registry,
                                    (class_registry_count + 1) * sizeof(*grown));
  if (grown == NULL) {
    free(class_data);
    return napi_generic_failure;
  }
  class_registry = grown;
  int magic = (int)class_registry_count;
  class_registry[class_registry_count++] = class_data;
  JSValue constructor_value = JS_NewCFunctionMagic(
      ctx, napi_class_trampoline, utf8name != NULL ? utf8name : "NapiClass", 0,
      JS_CFUNC_constructor_magic, magic);
  if (JS_IsException(constructor_value)) {
    return napi_pending_exception;
  }
  if (utf8name != NULL) {
    JS_DefinePropertyValueStr(ctx, constructor_value, "name",
                              JS_NewString(ctx, utf8name),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  }
  JSValue prototype = JS_NewObject(ctx);
  class_data->prototype = JS_DupValue(ctx, prototype);
  JS_SetPropertyStr(ctx, constructor_value, "prototype", JS_DupValue(ctx, prototype));
  JS_SetConstructor(ctx, constructor_value, prototype);
  JS_SetPropertyStr(ctx, prototype, "constructor", JS_DupValue(ctx, constructor_value));
  for (size_t i = 0; i < property_count; i++) {
    const napi_property_descriptor *property = &properties[i];
    const char *name = property->utf8name;
    if (name == NULL && property->name != NULL) {
      name = (const char *)(intptr_t)property->name;
    }
    if (name == NULL) {
      continue;
    }
    JSValue target = (property->attributes & napi_static) != 0 ? constructor_value
                                                              : prototype;
    if (property->method != NULL) {
      JS_SetPropertyStr(ctx, target, name,
                        make_method_jsvalue(env, property->method, property->data));
    } else if (property->getter != NULL || property->setter != NULL) {
      JSValue getter_value = property->getter != NULL
          ? make_method_jsvalue(env, property->getter, property->data)
          : JS_UNDEFINED;
      JSValue setter_value = property->setter != NULL
          ? make_method_jsvalue(env, property->setter, property->data)
          : JS_UNDEFINED;
      JS_DefinePropertyGetSet(ctx, target, JS_NewAtom(ctx, name), getter_value,
                              setter_value,
                              JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
    } else if (property->value != NULL) {
      JS_SetPropertyStr(ctx, target, name,
                        JS_DupValue(ctx, unwrap_value(env, property->value)));
    }
  }
  JS_FreeValue(ctx, prototype);
  *result = wrap_value(env, constructor_value);
  return napi_ok;
}

napi_status napi_wrap(napi_env env, napi_value js_object, void *native_object,
                      napi_finalize finalize_cb, void *finalize_hint,
                      napi_ref *result) {
  JSContext *ctx = env->ctx;
  JSValue wrapper = make_wrap_object(ctx, native_object, finalize_cb, finalize_hint);
  if (JS_IsException(wrapper)) {
    return napi_pending_exception;
  }
  JS_SetPropertyStr(ctx, unwrap_value(env, js_object), "__jsrt_napi_wrap",
                    JS_DupValue(ctx, wrapper));
  if (result != NULL) {
    napi_ref__ *reference = calloc(1, sizeof(*reference));
    if (reference != NULL) {
      reference->value = JS_DupValue(ctx, unwrap_value(env, js_object));
      *result = (napi_ref)reference;
    }
  }
  JS_FreeValue(ctx, wrapper);
  return napi_ok;
}

napi_status napi_unwrap(napi_env env, napi_value js_object, void **result) {
  JSContext *ctx = env->ctx;
  JSValue wrapper = JS_GetPropertyStr(ctx, unwrap_value(env, js_object),
                                      "__jsrt_napi_wrap");
  if (JS_IsException(wrapper) || JS_IsUndefined(wrapper)) {
    JS_FreeValue(ctx, wrapper);
    return napi_invalid_arg;
  }
  napi_wrap_data *data = (napi_wrap_data *)get_wrap_object(ctx, wrapper);
  JS_FreeValue(ctx, wrapper);
  if (data == NULL) {
    return napi_invalid_arg;
  }
  *result = data->data;
  return napi_ok;
}

napi_status napi_remove_wrap(napi_env env, napi_value js_object, void **result) {
  JSContext *ctx = env->ctx;
  JSValue wrapper = JS_GetPropertyStr(ctx, unwrap_value(env, js_object),
                                      "__jsrt_napi_wrap");
  if (JS_IsException(wrapper) || JS_IsUndefined(wrapper)) {
    JS_FreeValue(ctx, wrapper);
    return napi_invalid_arg;
  }
  napi_wrap_data *data = (napi_wrap_data *)get_wrap_object(ctx, wrapper);
  if (data != NULL && result != NULL) {
    *result = data->data;
  }
  JS_SetPropertyStr(ctx, unwrap_value(env, js_object), "__jsrt_napi_wrap",
                    JS_UNDEFINED);
  JS_FreeValue(ctx, wrapper);
  return data != NULL ? napi_ok : napi_invalid_arg;
}

napi_status napi_create_external(napi_env env, void *data,
                                 napi_finalize finalize_cb, void *finalize_hint,
                                 napi_value *result) {
  JSValue wrapper = make_wrap_object(env->ctx, data, finalize_cb, finalize_hint);
  if (JS_IsException(wrapper)) {
    return napi_pending_exception;
  }
  *result = wrap_value(env, wrapper);
  return napi_ok;
}

napi_status napi_get_value_external(napi_env env, napi_value value, void **result) {
  napi_wrap_data *data = (napi_wrap_data *)get_wrap_object(env->ctx, unwrap_value(env, value));
  if (data == NULL) {
    return napi_invalid_arg;
  }
  *result = data->data;
  return napi_ok;
}

napi_status napi_create_reference(napi_env env, napi_value value, uint32_t refcount,
                                  napi_ref *result) {
  (void)refcount;
  napi_ref__ *reference = calloc(1, sizeof(*reference));
  if (reference == NULL) {
    return napi_generic_failure;
  }
  reference->value = JS_DupValue(env->ctx, unwrap_value(env, value));
  *result = (napi_ref)reference;
  return napi_ok;
}

napi_status napi_delete_reference(napi_env env, napi_ref ref) {
  if (ref != NULL) {
    JS_FreeValue(env->ctx, ref->value);
    free(ref);
  }
  return napi_ok;
}

napi_status napi_get_reference_value(napi_env env, napi_ref ref,
                                     napi_value *result) {
  if (ref == NULL) {
    *result = NULL;
    return napi_invalid_arg;
  }
  *result = wrap_value(env, JS_DupValue(env->ctx, ref->value));
  return napi_ok;
}

napi_status napi_reference_ref(napi_env env, napi_ref ref, uint32_t *result) {
  (void)env;
  (void)ref;
  if (result != NULL) {
    *result = 1;
  }
  return napi_ok;
}

napi_status napi_reference_unref(napi_env env, napi_ref ref, uint32_t *result) {
  (void)env;
  (void)ref;
  if (result != NULL) {
    *result = 0;
  }
  return napi_ok;
}


/* ------------------------------------------------------------------------- */
/* napi_define_properties and threadsafe functions                           */
/* ------------------------------------------------------------------------- */

napi_status napi_define_properties(napi_env env, napi_value object,
                                   size_t property_count,
                                   const napi_property_descriptor *properties) {
  JSContext *ctx = env->ctx;
  JSValue target = unwrap_value(env, object);
  for (size_t i = 0; i < property_count; i++) {
    const napi_property_descriptor *property = &properties[i];
    const char *name = property->utf8name;
    if (name == NULL && property->name != NULL) {
      name = (const char *)(intptr_t)property->name;
    }
    if (name == NULL) {
      continue;
    }
    if (property->method != NULL) {
      JS_SetPropertyStr(ctx, target, name,
                        make_method_jsvalue(env, property->method, property->data));
    } else if (property->getter != NULL || property->setter != NULL) {
      JSValue getter_value = property->getter != NULL
          ? make_method_jsvalue(env, property->getter, property->data)
          : JS_UNDEFINED;
      JSValue setter_value = property->setter != NULL
          ? make_method_jsvalue(env, property->setter, property->data)
          : JS_UNDEFINED;
      JS_DefinePropertyGetSet(ctx, target, JS_NewAtom(ctx, name), getter_value,
                              setter_value,
                              JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
    } else if (property->value != NULL) {
      JS_SetPropertyStr(ctx, target, name,
                        JS_DupValue(ctx, unwrap_value(env, property->value)));
    }
  }
  return napi_ok;
}

typedef struct napi_threadsafe_function__ {
  napi_env env;
  JSValue js_func;
  void *context;
  napi_threadsafe_function_call_js call_js_cb;
  int thread_count;
  int pending;
  bool finalize_scheduled;
  pthread_mutex_t lock;
} napi_threadsafe_function__;

typedef struct {
  napi_threadsafe_function__ *function;
  void *data;
} napi_tsfn_call;

typedef struct {
  napi_threadsafe_function__ *function;
} napi_tsfn_finalize;

static void tsfn_free(napi_threadsafe_function__ *function) {
  JSContext *ctx = function->env ? function->env->ctx : NULL;
  if (ctx != NULL && !JS_IsUndefined(function->js_func)) {
    JS_FreeValue(ctx, function->js_func);
  }
  pthread_mutex_destroy(&function->lock);
  free(function);
}

static void tsfn_finalize_task(void *arg) {
  napi_tsfn_finalize *finalize = arg;
  tsfn_free(finalize->function);
  free(finalize);
}

static void tsfn_maybe_finalize(napi_threadsafe_function__ *function) {
  pthread_mutex_lock(&function->lock);
  bool should_finalize =
      function->thread_count <= 0 && function->pending == 0 &&
      !function->finalize_scheduled;
  if (should_finalize) {
    function->finalize_scheduled = true;
  }
  pthread_mutex_unlock(&function->lock);
  if (!should_finalize) {
    return;
  }
  napi_tsfn_finalize *finalize = calloc(1, sizeof(*finalize));
  if (finalize == NULL) {
    return;
  }
  finalize->function = function;
  jsrt_loop_t *loop = jsrt_context_loop(function->env->context);
  if (loop == NULL ||
      jsrt_loop_post_threadsafe(loop, tsfn_finalize_task, finalize) != JSRT_OK) {
    free(finalize);
  }
}

static void tsfn_dispatch(void *arg) {
  napi_tsfn_call *call = arg;
  napi_threadsafe_function__ *function = call->function;
  JSContext *ctx = function->env->ctx;
  if (function->call_js_cb != NULL) {
    napi_value__ *wrapper = calloc(1, sizeof(*wrapper));
    if (wrapper != NULL) {
      wrapper->value = JS_DupValue(ctx, function->js_func);
      function->call_js_cb(function->env, (napi_value)wrapper,
                           function->context, call->data);
      JS_FreeValue(ctx, wrapper->value);
      free(wrapper);
    }
  } else if (!JS_IsUndefined(function->js_func)) {
    JSValue result = JS_Call(ctx, function->js_func, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(result)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JS_FreeValue(ctx, result);
  }
  free(call);
  pthread_mutex_lock(&function->lock);
  function->pending--;
  pthread_mutex_unlock(&function->lock);
  tsfn_maybe_finalize(function);
}

napi_status napi_create_threadsafe_function(
    napi_env env, napi_value func, napi_value async_resource,
    napi_value async_resource_name, size_t max_queue_size,
    size_t initial_thread_count, void *thread_finalize_data,
    napi_finalize thread_finalize_cb, void *context,
    napi_threadsafe_function_call_js call_js_cb,
    napi_threadsafe_function *result) {
  (void)async_resource;
  (void)async_resource_name;
  (void)max_queue_size;
  (void)thread_finalize_data;
  (void)thread_finalize_cb;
  if (func == NULL && call_js_cb == NULL) {
    return napi_invalid_arg;
  }
  napi_threadsafe_function__ *function = calloc(1, sizeof(*function));
  if (function == NULL) {
    return napi_generic_failure;
  }
  pthread_mutex_init(&function->lock, NULL);
  function->env = env;
  function->js_func = func != NULL
      ? JS_DupValue(env->ctx, unwrap_value(env, func))
      : JS_UNDEFINED;
  function->context = context;
  function->call_js_cb = call_js_cb;
  function->thread_count = (int)initial_thread_count;
  *result = (napi_threadsafe_function)function;
  return napi_ok;
}

napi_status napi_get_threadsafe_function_context(napi_threadsafe_function func,
                                                 void **result) {
  if (func == NULL) {
    return napi_invalid_arg;
  }
  *result = func->context;
  return napi_ok;
}

napi_status napi_call_threadsafe_function(napi_threadsafe_function func,
                                          void *data,
                                          napi_threadsafe_function_call_mode mode) {
  (void)mode;
  if (func == NULL) {
    return napi_invalid_arg;
  }
  napi_tsfn_call *call = calloc(1, sizeof(*call));
  if (call == NULL) {
    return napi_generic_failure;
  }
  call->function = func;
  call->data = data;
  pthread_mutex_lock(&func->lock);
  func->pending++;
  pthread_mutex_unlock(&func->lock);
  jsrt_loop_t *loop = jsrt_context_loop(func->env->context);
  if (loop == NULL ||
      jsrt_loop_post_threadsafe(loop, tsfn_dispatch, call) != JSRT_OK) {
    pthread_mutex_lock(&func->lock);
    func->pending--;
    pthread_mutex_unlock(&func->lock);
    free(call);
    return napi_generic_failure;
  }
  return napi_ok;
}

napi_status napi_acquire_threadsafe_function(napi_threadsafe_function func) {
  if (func == NULL) {
    return napi_invalid_arg;
  }
  pthread_mutex_lock(&func->lock);
  func->thread_count++;
  pthread_mutex_unlock(&func->lock);
  return napi_ok;
}

napi_status napi_release_threadsafe_function(
    napi_threadsafe_function func, napi_threadsafe_function_release_mode mode) {
  (void)mode;
  if (func == NULL) {
    return napi_invalid_arg;
  }
  pthread_mutex_lock(&func->lock);
  func->thread_count--;
  pthread_mutex_unlock(&func->lock);
  tsfn_maybe_finalize(func);
  return napi_ok;
}

napi_status napi_unref_threadsafe_function(node_api_basic_env env,
                                           napi_threadsafe_function func) {
  (void)env;
  (void)func;
  return napi_ok;
}

napi_status napi_ref_threadsafe_function(node_api_basic_env env,
                                         napi_threadsafe_function func) {
  (void)env;
  (void)func;
  return napi_ok;
}

/* ------------------------------------------------------------------------- */
/* Async work (general thread pool) and a minimal uv_queue_work shim         */
/* ------------------------------------------------------------------------- */

static void async_work_execute(void *arg) {
  napi_async_work__ *work = arg;
  work->execute(work->env, work->data);
}

static void async_work_complete(void *arg, int status) {
  napi_async_work__ *work = arg;
  work->complete(work->env, status == JSRT_THREADPOOL_OK ? napi_ok : napi_generic_failure,
                 work->data);
  free(work);
}

napi_status napi_create_async_work(napi_env env, napi_value async_resource,
                                   napi_value async_resource_name,
                                   napi_async_execute_callback execute,
                                   napi_async_complete_callback complete,
                                   void *data, napi_async_work *result) {
  (void)async_resource;
  (void)async_resource_name;
  napi_async_work__ *work = calloc(1, sizeof(*work));
  if (work == NULL) {
    return napi_generic_failure;
  }
  work->env = env;
  work->execute = execute;
  work->complete = complete;
  work->data = data;
  *result = (napi_async_work)work;
  return napi_ok;
}

napi_status napi_queue_async_work(napi_env env, napi_async_work work) {
  if (work == NULL || work->queued) {
    return napi_invalid_arg;
  }
  jsrt_threadpool_t *pool = jsrt_context_threadpool(env->context);
  if (pool == NULL ||
      jsrt_threadpool_submit(pool, async_work_execute, async_work_complete, work) != JSRT_OK) {
    return napi_generic_failure;
  }
  work->queued = true;
  return napi_ok;
}

napi_status napi_cancel_async_work(napi_env env, napi_async_work work) {
  (void)env;
  (void)work;
  return napi_generic_failure;
}

napi_status napi_delete_async_work(napi_env env, napi_async_work work) {
  (void)env;
  if (work != NULL && !work->queued) {
    free(work);
  }
  return napi_ok;
}

void *uv_default_loop(void) {
  static int loop_placeholder;
  return &loop_placeholder;
}

typedef struct {
  uv_work_t *request;
  void (*work)(uv_work_t *);
  void (*after)(uv_work_t *, int);
} napi_uv_work_request;

static void uv_work_execute(void *arg);

static void uv_work_complete(void *arg, int status) {
  napi_uv_work_request *request = arg;
  if (request->after != NULL) {
    request->after(request->request, status == JSRT_THREADPOOL_OK ? 0 : -1);
  }
  free(request);
}

static void uv_work_execute(void *arg) {
  napi_uv_work_request *request = arg;
  if (request->work != NULL) {
    request->work(request->request);
  }
}

int uv_queue_work(uv_loop_t *loop, uv_work_t *request,
                  void (*work)(uv_work_t *), void (*after)(uv_work_t *, int)) {
  (void)loop;
  if (last_env == NULL) {
    return -1;
  }
  napi_uv_work_request *entry = calloc(1, sizeof(*entry));
  if (entry == NULL) {
    return -1;
  }
  entry->request = request;
  entry->work = work;
  entry->after = after;
  jsrt_threadpool_t *pool = jsrt_context_threadpool(last_env->context);
  if (pool == NULL || jsrt_threadpool_submit(pool, uv_work_execute, uv_work_complete, entry) != JSRT_OK) {
    free(entry);
    return -1;
  }
  return 0;
}

int jsrt_napi_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, napi_cleanup, context);
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  JS_DefinePropertyValueStr(ctx, native, "load",
                            JS_NewCFunction(ctx, native_load, "load", 1),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_napi", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:napi", jsrt_napi_qbc,
                                      jsrt_napi_qbc_size);
}
