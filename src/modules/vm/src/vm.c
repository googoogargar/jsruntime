/*
 * node:vm C side.
 *
 * Provides realm contexts on the shared runtime (see the ShadowRealm design),
 * evaluation in the current or a realm context, sandbox global copying and
 * timeout enforcement through QuickJS' interrupt handler.
 *
 * Values crossing the realm boundary are copied: primitives are preserved and
 * plain objects go through JSON. Functions and non-serialisable objects are
 * reported as unsupported (documented difference from V8's live sandboxes).
 */
#define _GNU_SOURCE
#include "vm/module.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_vm_qbc[];
extern const uint32_t jsrt_vm_qbc_size;

typedef struct {
  char *name;
  JSValue value;
} vm_ref_t;

typedef struct {
  JSValue value;
} vm_out_ref_t;

typedef struct {
  jsrt_context_t *owner;
  JSRuntime *runtime;
  JSContext *realm;
  vm_ref_t *refs;
  size_t ref_count;
  vm_out_ref_t *out_refs;
  size_t out_ref_count;
} vm_realm_t;

static JSClassID g_realm_class_id;
static bool g_realm_class_created;

static void realm_finalizer(JSRuntime *rt, JSValue value) {
  (void)rt;
  vm_realm_t *realm = JS_GetOpaque(value, g_realm_class_id);
  if (realm == NULL) {
    return;
  }
  if (realm->realm != NULL && realm->owner != NULL) {
    jsrt_context_queue_dead_realm(realm->owner, realm->realm);
  }
  for (size_t i = 0; i < realm->ref_count; i++) {
    if (realm->runtime != NULL) {
      JS_FreeValueRT(realm->runtime, realm->refs[i].value);
    }
    if (realm->refs[i].name != NULL) free(realm->refs[i].name);
  }
  for (size_t i = 0; i < realm->out_ref_count; i++) {
    if (realm->runtime != NULL) {
      JS_FreeValueRT(realm->runtime, realm->out_refs[i].value);
    }
  }
  free(realm->out_refs);
  free(realm->refs);
  free(realm);
}

static const JSClassDef kRealmClass = {
    .class_name = "VMRealm",
    .finalizer = realm_finalizer,
};

static void ensure_realm_class(JSContext *ctx) {
  if (!g_realm_class_created) {
    JS_NewClassID(&g_realm_class_id);
    g_realm_class_created = true;
  }
  (void)JS_NewClass(JS_GetRuntime(ctx), g_realm_class_id, &kRealmClass);
}

static vm_realm_t *get_realm(JSContext *ctx, JSValueConst value) {
  return JS_GetOpaque2(ctx, value, g_realm_class_id);
}

static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

typedef struct {
  int64_t deadline_ms;
} interrupt_state_t;

static int vm_interrupt_handler(JSRuntime *rt, void *opaque) {
  (void)rt;
  interrupt_state_t *state = opaque;
  return now_ms() >= state->deadline_ms ? 1 : 0;
}

static JSValue make_error_with_code(JSContext *ctx, const char *code,
                                    const char *message) {
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message", JS_NewString(ctx, message),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return JS_Throw(ctx, error);
}

static JSValue vm_realm_error(JSContext *ctx, JSContext *realm_ctx);
/* Proxy apply trap: QuickJS passes (target, thisArg, argumentsList), so
 * unwrap the argument array before forwarding to the realm call. */
static JSValue vm_out_ref_call(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv, int magic, JSValue *func_data);

static JSValue vm_out_ref_apply(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  if (argc < 3 || !JS_IsArray(ctx, argv[2])) return JS_UNDEFINED;
  JSValue length_value = JS_GetPropertyStr(ctx, argv[2], "length");
  int count = 0;
  JS_ToInt32(ctx, &count, length_value);
  JS_FreeValue(ctx, length_value);
  JSValueConst *args = count > 0 ? js_malloc(ctx, sizeof(*args) * (size_t)count) : NULL;
  if (count > 0 && args == NULL) return JS_ThrowOutOfMemory(ctx);
  for (int i = 0; i < count; i++) {
    JSValue item = JS_GetPropertyUint32(ctx, argv[2], (uint32_t)i);
    ((JSValue *)args)[i] = item;
  }
  JSValue result = vm_out_ref_call(ctx, JS_UNDEFINED, count, args, 0, func_data);
  for (int i = 0; i < count; i++) JS_FreeValue(ctx, ((JSValue *)args)[i]);
  if (args != NULL) js_free(ctx, args);
  return result;
}

static JSValue make_realm_function_proxy(JSContext *ctx,
                                         JSValueConst realm_object,
                                         int64_t id);
static JSValue convert_value(JSContext *target_ctx, JSContext *source_ctx,
                            JSValueConst value);
static JSValue export_function_result(JSContext *ctx, JSValueConst realm_object,
                                      vm_realm_t *realm, JSContext *realm_ctx,
                                      JSValueConst value) {
  vm_out_ref_t *grown = realloc(realm->out_refs,
      (realm->out_ref_count + 1) * sizeof(*grown));
  if (grown == NULL) return JS_ThrowOutOfMemory(ctx);
  realm->out_refs = grown;
  size_t id = realm->out_ref_count++;
  realm->out_refs[id].value = JS_DupValue(realm_ctx, value);
  JSValue exported = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "function"));
  JS_SetPropertyStr(ctx, exported, "value",
                    make_realm_function_proxy(ctx, realm_object, (int64_t)id));
  return exported;
}

static JSValue vm_ref_call(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv, int magic, JSValue *func_data);
static vm_ref_t *vm_get_ref(JSContext *ctx, JSValueConst realm_object,
                            int64_t id);
static JSValue make_out_object_proxy(JSContext *ctx,
                                     JSValueConst realm_object, int64_t id);
static JSValue vm_store_function_ref(JSContext *ctx, JSValueConst realm_object,
                                     vm_realm_t *realm, JSValueConst function);

static JSValue vm_ref_apply(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv, int magic, JSValue *func_data);

static JSValue vm_ref_apply(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  if (argc < 3 || !JS_IsArray(ctx, argv[2])) return JS_UNDEFINED;
  JSValue len = JS_GetPropertyStr(ctx, argv[2], "length");
  int count = 0;
  JS_ToInt32(ctx, &count, len);
  JS_FreeValue(ctx, len);
  JSValueConst *items = count > 0 ? js_malloc(ctx, sizeof(*items) * (size_t)count) : NULL;
  if (count > 0 && items == NULL) return JS_ThrowOutOfMemory(ctx);
  for (int i = 0; i < count; i++) ((JSValue *)items)[i] = JS_GetPropertyUint32(ctx, argv[2], (uint32_t)i);
  JSValue result = vm_ref_call(ctx, JS_UNDEFINED, count, items, 0, func_data);
  for (int i = 0; i < count; i++) JS_FreeValue(ctx, ((JSValue *)items)[i]);
  if (items != NULL) js_free(ctx, items);
  return result;
}

static JSValue make_argument_proxy(JSContext *ctx, JSValueConst realm_object,
                                   vm_realm_t *realm, JSValueConst function) {
  size_t id = realm->ref_count;
  vm_ref_t *grown = realloc(realm->refs, (realm->ref_count + 1) * sizeof(*grown));
  if (grown == NULL) return JS_ThrowOutOfMemory(ctx);
  realm->refs = grown;
  realm->refs[id].name = NULL;
  realm->refs[id].value = JS_DupValue(ctx, function);
  realm->ref_count++;
  JSValue data[2] = { JS_NewInt64(ctx, (int64_t)id), JS_DupValue(ctx, realm_object) };
  JSValue construct = JS_NewCFunctionData(realm->realm, vm_ref_call, 0, 1, 2, data);
  JS_SetConstructorBit(realm->realm, construct, 1);
  JS_DefinePropertyValueStr(realm->realm, construct, "prototype",
      JS_NewObject(realm->realm),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JSValue handler = JS_NewObject(realm->realm);
  JSValue apply_data[2] = { JS_DupValue(ctx, data[0]), JS_DupValue(ctx, data[1]) };
  JS_SetPropertyStr(realm->realm, handler, "apply",
      JS_NewCFunctionData(realm->realm, vm_ref_apply, 0, 0, 2, apply_data));
  JSValue ctor = JS_GetPropertyStr(realm->realm,
      JS_GetGlobalObject(realm->realm), "Proxy");
  JSValue args[2] = { construct, handler };
  JSValue wrapper = JS_CallConstructor(realm->realm, ctor, 2, args);
  JS_FreeValue(realm->realm, ctor);
  JS_FreeValue(realm->realm, apply_data[0]);
  JS_FreeValue(realm->realm, apply_data[1]);
  JS_DefinePropertyValueStr(realm->realm, wrapper, "prototype",
      JS_NewObject(realm->realm),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  return wrapper;
}

static JSValue vm_out_ref_call(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv, int magic, JSValue *func_data) {
  vm_realm_t *realm = get_realm(ctx, func_data[0]);
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[1]);
  if (realm == NULL || realm->realm == NULL || id < 0 ||
      (size_t)id >= realm->out_ref_count) {
    return JS_ThrowTypeError(ctx, "invalid VM function reference");
  }
  JSContext *realm_ctx = realm->realm;
  JSValue *args = argc > 0 ? js_malloc(ctx, sizeof(*args) * (size_t)argc) : NULL;
  if (argc > 0 && args == NULL) return JS_ThrowOutOfMemory(ctx);
  for (int i = 0; i < argc; i++) {
    args[i] = JS_IsFunction(ctx, argv[i])
        ? make_argument_proxy(ctx, func_data[0], realm, argv[i])
        : convert_value(realm_ctx, ctx, argv[i]);
  }
  (void)this_val;
  JSValue result = magic != 0
      ? JS_CallConstructor(realm_ctx, realm->out_refs[id].value, argc, args)
      : JS_Call(realm_ctx, realm->out_refs[id].value, JS_UNDEFINED, argc, args);
  for (int i = 0; i < argc; i++) JS_FreeValue(realm_ctx, args[i]);
  if (args != NULL) js_free(ctx, args);
  if (JS_IsException(result)) return vm_realm_error(ctx, realm_ctx);
  JSValue converted = JS_IsFunction(realm_ctx, result)
      ? export_function_result(ctx, func_data[0], realm, realm_ctx, result)
      : convert_value(ctx, realm_ctx, result);
  if (JS_IsFunction(realm_ctx, result)) {
    JSValue info = converted;
    converted = JS_GetPropertyStr(ctx, info, "value");
    JS_FreeValue(ctx, info);
  }
  JS_FreeValue(realm_ctx, result);
  return converted;
}

static JSValue make_realm_function_proxy(JSContext *ctx,
                                         JSValueConst realm_object,
                                         int64_t id) {
  JSValue data[2] = { JS_DupValue(ctx, realm_object), JS_NewInt64(ctx, id) };
  JSValue construct = JS_NewCFunctionData(ctx, vm_out_ref_call, 0, 1, 2, data);
  JSValue handler = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, handler, "apply",
      JS_NewCFunctionData(ctx, vm_out_ref_apply, 0, 0, 2, data));
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  JS_SetConstructorBit(ctx, construct, 1);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ctor = JS_GetPropertyStr(ctx, global, "Proxy");
  JSValue args[2] = { construct, handler };
  JSValue proxy = JS_CallConstructor(ctx, ctor, 2, args);
  JS_FreeValue(ctx, ctor);
  JS_FreeValue(ctx, global);
  return proxy;
}

/* Convert a value from the realm into the caller's context. Objects are
 * JSON-serialised; unsupported values become { kind: "unsupported" }. */
static JSValue export_value(JSContext *ctx, JSContext *realm_ctx,
                            JSValueConst value) {
  JSValue exported = JS_NewObject(ctx);
  if (JS_IsUndefined(value)) {
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "undefined"));
    return exported;
  }
  if (JS_IsNull(value)) {
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "null"));
    return exported;
  }
  if (JS_IsBool(value)) {
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "boolean"));
    JS_SetPropertyStr(ctx, exported, "value",
                      JS_NewBool(ctx, JS_ToBool(realm_ctx, value)));
    return exported;
  }
  if (JS_IsNumber(value)) {
    double number = 0;
    JS_ToFloat64(realm_ctx, &number, value);
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "number"));
    JS_SetPropertyStr(ctx, exported, "value", JS_NewFloat64(ctx, number));
    return exported;
  }
  if (JS_IsString(value)) {
    const char *text = JS_ToCString(realm_ctx, value);
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "string"));
    JS_SetPropertyStr(ctx, exported, "value",
                      JS_NewString(ctx, text != NULL ? text : ""));
    if (text != NULL) {
      JS_FreeCString(realm_ctx, text);
    }
    return exported;
  }
  JSValue json = JS_JSONStringify(realm_ctx, value, JS_UNDEFINED, JS_UNDEFINED);
  if (JS_IsException(json)) {
    JS_FreeValue(realm_ctx, json);
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "unsupported"));
    return exported;
  }
  if (JS_IsUndefined(json)) {
    JS_FreeValue(realm_ctx, json);
    JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "unsupported"));
    return exported;
  }
  const char *text = JS_ToCString(realm_ctx, json);
  JS_SetPropertyStr(ctx, exported, "kind", JS_NewString(ctx, "json"));
  JS_SetPropertyStr(ctx, exported, "value",
                    JS_NewString(ctx, text != NULL ? text : "null"));
  if (text != NULL) {
    JS_FreeCString(realm_ctx, text);
  }
  JS_FreeValue(realm_ctx, json);
  return exported;
}

/* Evaluate source, optionally with a timeout, and return an exported value. */
static JSValue eval_source(JSContext *ctx, JSContext *target_ctx,
                           const char *source, const char *filename,
                           int64_t timeout_ms) {
  JSRuntime *runtime = JS_GetRuntime(target_ctx);
  interrupt_state_t state = {0};
  bool timed = timeout_ms > 0;
  if (timed) {
    state.deadline_ms = now_ms() + timeout_ms;
    JS_SetInterruptHandler(runtime, vm_interrupt_handler, &state);
  }
  JSValue result = JS_Eval(target_ctx, source, strlen(source),
                           filename != NULL ? filename : "<vm>",
                           JS_EVAL_TYPE_GLOBAL);
  if (timed) {
    JS_SetInterruptHandler(runtime, NULL, NULL);
  }
  if (JS_IsException(result)) {
    if (timed && now_ms() >= state.deadline_ms) {
      JSValue exception = JS_GetException(target_ctx);
      JS_FreeValue(target_ctx, exception);
      return make_error_with_code(ctx, "ERR_SCRIPT_EXECUTION_TIMEOUT",
                                  "Script execution timed out");
    }
    /* Re-raise a copy of the realm error in the caller context. */
    JSValue exception = JS_GetException(target_ctx);
    const char *text = JS_ToCString(target_ctx, exception);
    JSValue error = make_error_with_code(ctx, "ERR_SCRIPT_EXECUTION_FAILED",
                                         text != NULL ? text : "script error");
    if (text != NULL) {
      JS_FreeCString(target_ctx, text);
    }
    JS_FreeValue(target_ctx, exception);
    return error;
  }
  JSValue exported = export_value(ctx, target_ctx, result);
  JS_FreeValue(target_ctx, result);
  return exported;
}

/* ------------------------------------------------------------------------- */

static JSValue native_eval_this(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "evalInThisContext requires source code");
  }
  const char *source = JS_ToCString(ctx, argv[0]);
  const char *filename =
      argc >= 2 && JS_IsString(argv[1]) ? JS_ToCString(ctx, argv[1]) : NULL;
  int64_t timeout = 0;
  if (argc >= 3 && JS_IsNumber(argv[2])) {
    JS_ToInt64(ctx, &timeout, argv[2]);
  }
  if (source == NULL) {
    if (filename != NULL) {
      JS_FreeCString(ctx, filename);
    }
    return JS_EXCEPTION;
  }
  JSRuntime *runtime = JS_GetRuntime(ctx);
  interrupt_state_t state = {0};
  bool timed = timeout > 0;
  if (timed) {
    state.deadline_ms = now_ms() + timeout;
    JS_SetInterruptHandler(runtime, vm_interrupt_handler, &state);
  }
  JSValue value = JS_Eval(ctx, source, strlen(source),
                          filename != NULL ? filename : "<vm>",
                          JS_EVAL_TYPE_GLOBAL);
  if (timed) {
    JS_SetInterruptHandler(runtime, NULL, NULL);
  }
  JS_FreeCString(ctx, source);
  if (filename != NULL) {
    JS_FreeCString(ctx, filename);
  }
  if (JS_IsException(value) && timed && now_ms() >= state.deadline_ms) {
    JSValue exception = JS_GetException(ctx);
    JS_FreeValue(ctx, exception);
    return make_error_with_code(ctx, "ERR_SCRIPT_EXECUTION_TIMEOUT",
                                "Script execution timed out");
  }
  return value;
}

static JSValue native_create_realm(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  jsrt_context_t *owner = jsrt_context_owner(ctx);
  if (owner == NULL) {
    return JS_ThrowInternalError(ctx, "vm realm created outside a runtime");
  }
  ensure_realm_class(ctx);
  JSContext *realm_ctx = jsrt_context_create_realm(owner);
  if (realm_ctx == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  vm_realm_t *realm = calloc(1, sizeof(*realm));
  if (realm == NULL) {
    jsrt_context_queue_dead_realm(owner, realm_ctx);
    return JS_ThrowOutOfMemory(ctx);
  }
  realm->owner = owner;
  realm->runtime = JS_GetRuntime(ctx);
  realm->realm = realm_ctx;
  JSValue object = JS_NewObjectClass(ctx, g_realm_class_id);
  if (JS_IsException(object)) {
    jsrt_context_queue_dead_realm(owner, realm_ctx);
    free(realm);
    return object;
  }
  JS_SetOpaque(object, realm);
  return object;
}

static JSValue native_eval_realm(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "evalRealm requires (realm, source)");
  }
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) {
    return JS_ThrowTypeError(ctx, "invalid vm realm");
  }
  const char *source = JS_ToCString(ctx, argv[1]);
  const char *filename =
      argc >= 3 && JS_IsString(argv[2]) ? JS_ToCString(ctx, argv[2]) : NULL;
  int64_t timeout = 0;
  if (argc >= 4 && JS_IsNumber(argv[3])) {
    JS_ToInt64(ctx, &timeout, argv[3]);
  }
  if (source == NULL) {
    if (filename != NULL) {
      JS_FreeCString(ctx, filename);
    }
    return JS_EXCEPTION;
  }
  JSValue result = eval_source(ctx, realm->realm, source,
                               filename != NULL ? filename : "<vm>", timeout);
  JS_FreeCString(ctx, source);
  if (filename != NULL) {
    JS_FreeCString(ctx, filename);
  }
  return result;
}

static JSValue native_set_global(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "setGlobal requires (realm, name, value)");
  }
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) {
    return JS_ThrowTypeError(ctx, "invalid vm realm");
  }
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) {
    return JS_EXCEPTION;
  }
  JSContext *realm_ctx = realm->realm;
  JSValue global = JS_GetGlobalObject(realm_ctx);
  JSValue copy = JS_UNDEFINED;
  if (JS_IsUndefined(argv[2])) {
    copy = JS_UNDEFINED;
  } else if (JS_IsNull(argv[2])) {
    copy = JS_NULL;
  } else if (JS_IsBool(argv[2])) {
    copy = JS_NewBool(realm_ctx, JS_ToBool(ctx, argv[2]));
  } else if (JS_IsNumber(argv[2])) {
    double number = 0;
    JS_ToFloat64(ctx, &number, argv[2]);
    copy = JS_NewFloat64(realm_ctx, number);
  } else if (JS_IsString(argv[2])) {
    const char *text = JS_ToCString(ctx, argv[2]);
    copy = JS_NewString(realm_ctx, text != NULL ? text : "");
    if (text != NULL) {
      JS_FreeCString(ctx, text);
    }
  } else {
    JS_FreeValue(realm_ctx, global);
    JS_FreeCString(ctx, name);
    return JS_ThrowTypeError(ctx, "sandbox value is not directly copyable");
  }
  JS_SetPropertyStr(realm_ctx, global, name, copy);
  JS_FreeValue(realm_ctx, global);
  JS_FreeCString(ctx, name);
  return JS_UNDEFINED;
}

static JSValue convert_value(JSContext *target_ctx, JSContext *source_ctx,
                            JSValueConst value) {
  if (JS_IsUndefined(value)) return JS_UNDEFINED;
  if (JS_IsNull(value)) return JS_NULL;
  if (JS_IsBool(value)) return JS_NewBool(target_ctx, JS_ToBool(source_ctx, value));
  if (JS_IsNumber(value)) {
    double number = 0;
    JS_ToFloat64(source_ctx, &number, value);
    return JS_NewFloat64(target_ctx, number);
  }
  if (JS_IsString(value)) {
    const char *text = JS_ToCString(source_ctx, value);
    JSValue copy = JS_NewString(target_ctx, text != NULL ? text : "");
    if (text != NULL) JS_FreeCString(source_ctx, text);
    return copy;
  }
  if (JS_IsSymbol(value)) {
    JSValue description = JS_GetPropertyStr(source_ctx, value, "description");
    const char *text = JS_ToCString(source_ctx, description);
    JSValue copy = JS_NewSymbol(target_ctx,
                                text != NULL ? text : "", 0);
    if (text != NULL) JS_FreeCString(source_ctx, text);
    JS_FreeValue(source_ctx, description);
    return copy;
  }
  JSValue json = JS_JSONStringify(source_ctx, value, JS_UNDEFINED, JS_UNDEFINED);
  if (JS_IsException(json) || JS_IsUndefined(json)) {
    if (!JS_IsException(json)) JS_FreeValue(source_ctx, json);
    return JS_UNDEFINED;
  }
  const char *text = JS_ToCString(source_ctx, json);
  JSValue result = text != NULL
      ? JS_ParseJSON(target_ctx, text, strlen(text), "<vm-value>")
      : JS_UNDEFINED;
  if (text != NULL) JS_FreeCString(source_ctx, text);
  JS_FreeValue(source_ctx, json);
  return result;
}

static JSValue vm_ref_call(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv, int magic, JSValue *func_data) {
  (void)magic;
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[0]);
  vm_ref_t *ref = NULL;
    vm_realm_t *realm = JS_GetOpaque2(ctx, func_data[1], g_realm_class_id);
  if (realm == NULL || id < 0 || (size_t)id >= realm->ref_count) {
    return JS_ThrowTypeError(ctx, "invalid sandbox function reference");
  }
  ref = &realm->refs[id];
  JSContext *owner_ctx = jsrt_context_js(realm->owner);
  JSValue *args = argc > 0 ? js_malloc(ctx, sizeof(*args) * (size_t)argc) : NULL;
  if (argc > 0 && args == NULL) return JS_ThrowOutOfMemory(ctx);
  for (int i = 0; i < argc; i++) {
    args[i] = convert_value(owner_ctx, ctx, argv[i]);
  }
  JSValue receiver = JS_UNDEFINED;
  if (!JS_IsFunction(ctx, this_val) && JS_IsObject(this_val)) {
    JSValue marker = JS_GetPropertyStr(ctx, this_val, "__jsrt_vm_ref_id");
    int64_t object_id = -1;
    if (!JS_IsUndefined(marker)) {
      JS_ToInt64(ctx, &object_id, marker);
    }
    JS_FreeValue(ctx, marker);
    if (object_id >= 0) {
      vm_ref_t *object_ref = vm_get_ref(ctx, func_data[1], object_id);
      if (object_ref != NULL) receiver = JS_DupValue(owner_ctx, object_ref->value);
    }
  }
  JSValue result = (magic != 0 && JS_IsUndefined(receiver))
      ? JS_CallConstructor(owner_ctx, ref->value, argc, args)
      : JS_Call(owner_ctx, ref->value, receiver, argc, args);
  JS_FreeValue(owner_ctx, receiver);
  for (int i = 0; i < argc; i++) JS_FreeValue(owner_ctx, args[i]);
  if (args != NULL) js_free(ctx, args);
  if (JS_IsException(result)) {
    JSValue exception = JS_GetException(owner_ctx);
    const char *text = JS_ToCString(owner_ctx, exception);
    JSValue error = make_error_with_code(
        ctx, "ERR_SCRIPT_EXECUTION_FAILED", text != NULL ? text : "sandbox callback error");
    if (text != NULL) JS_FreeCString(owner_ctx, text);
    JS_FreeValue(owner_ctx, exception);
    return error;
  }
  JSValue converted = convert_value(ctx, owner_ctx, result);
  JS_FreeValue(owner_ctx, result);
  return converted;
}

static JSValue native_set_global_callable(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) return JS_ThrowTypeError(ctx, "setGlobalCallable requires (realm, name, value)");
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) return JS_ThrowTypeError(ctx, "invalid vm realm");
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) return JS_EXCEPTION;
  size_t index = realm->ref_count;
  for (size_t i = 0; i < realm->ref_count; i++) {
    if (realm->refs[i].name != NULL && strcmp(realm->refs[i].name, name) == 0) {
      index = i;
      break;
    }
  }
  if (index == realm->ref_count) {
    vm_ref_t *grown = realloc(realm->refs, (realm->ref_count + 1) * sizeof(*grown));
    if (grown == NULL) { JS_FreeCString(ctx, name); return JS_ThrowOutOfMemory(ctx); }
    realm->refs = grown;
    realm->refs[index].name = strdup(name);
    realm->refs[index].value = JS_UNDEFINED;
    realm->ref_count++;
  }
  JS_FreeValueRT(JS_GetRuntime(ctx), realm->refs[index].value);
  realm->refs[index].value = JS_DupValue(ctx, argv[2]);
  JS_FreeCString(ctx, name);
  JSValue data[2] = { JS_NewInt64(ctx, (int64_t)index), JS_DupValue(ctx, argv[0]) };
  JSValue wrapper = JS_NewCFunctionData(realm->realm, vm_ref_call, 0, 0, 2, data);
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  if (JS_IsException(wrapper)) return wrapper;
  JS_SetConstructorBit(realm->realm, wrapper, 1);
  /* Copy static properties of sandbox functions into the realm wrapper so
   * non-enumerable Web globals (Symbol.for, Object.keys, ...) remain usable
   * when integrated runtimes define them on the sandbox object. */
  JSPropertyEnum *properties = NULL;
  uint32_t count = 0;
  if (JS_GetOwnPropertyNames(ctx, &properties, &count, argv[2],
                              JS_GPN_STRING_MASK) == 0) {
    for (uint32_t i = 0; i < count; i++) {
      const char *key = JS_AtomToCString(ctx, properties[i].atom);
      if (key == NULL || strcmp(key, "name") == 0 || strcmp(key, "length") == 0 ||
          strcmp(key, "caller") == 0 || strcmp(key, "arguments") == 0) {
        if (key != NULL) JS_FreeCString(ctx, key);
        JS_FreeAtom(ctx, properties[i].atom);
        continue;
      }
      JSValue field = JS_GetProperty(ctx, argv[2], properties[i].atom);
      if (!JS_IsException(field)) {
        JSValue converted = JS_IsFunction(ctx, field)
            ? make_argument_proxy(ctx, argv[0], realm, field)
            : convert_value(realm->realm, ctx, field);
        JSAtom target_atom = JS_NewAtom(realm->realm, key);
        JS_DefineProperty(realm->realm, wrapper, target_atom, converted,
                          JS_UNDEFINED, JS_UNDEFINED,
                          JS_PROP_HAS_VALUE | JS_PROP_WRITABLE |
                          JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
        JS_FreeAtom(realm->realm, target_atom);
      } else {
        JS_FreeValue(ctx, JS_GetException(ctx));
      }
      JS_FreeValue(ctx, field);
      JS_FreeCString(ctx, key);
      JS_FreeAtom(ctx, properties[i].atom);
    }
    js_free(ctx, properties);
  }
  JSValue global = JS_GetGlobalObject(realm->realm);
  const char *property_name = JS_ToCString(ctx, argv[1]);
  JS_SetPropertyStr(realm->realm, global,
                    property_name != NULL ? property_name : "", wrapper);
  if (property_name != NULL) JS_FreeCString(ctx, property_name);
  JS_FreeValue(realm->realm, global);
  return JS_UNDEFINED;
}

static vm_ref_t *vm_get_ref(JSContext *ctx, JSValueConst realm_object,
                            int64_t id);
static const char *proxy_key(JSContext *ctx, JSValueConst value,
                             JSValue *owned);
static JSValue make_argument_proxy(JSContext *ctx, JSValueConst realm_object,
                                   vm_realm_t *realm, JSValueConst function);

static JSValue export_function_result(JSContext *ctx,
                                      JSValueConst realm_object,
                                      vm_realm_t *realm, JSContext *realm_ctx,
                                      JSValueConst value);
static JSValue vm_proxy_define(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[0]);
  vm_ref_t *ref = vm_get_ref(ctx, func_data[1], id);
  if (ref == NULL || argc < 3 || !JS_IsObject(argv[2])) return JS_FALSE;
  JSValue owned_key = JS_UNDEFINED;
  const char *key = proxy_key(ctx, argv[1], &owned_key);
  if (key == NULL) return JS_FALSE;
  JSContext *owner_ctx = jsrt_context_js(((vm_realm_t *)JS_GetOpaque2(
      ctx, func_data[1], g_realm_class_id))->owner);
  int flags = 0;
  JSValue value = JS_UNDEFINED;
  JSValue getter = JS_UNDEFINED;
  JSValue setter = JS_UNDEFINED;
  JSValue target_value = JS_UNDEFINED;
  JSValue target_getter = JS_UNDEFINED;
  JSValue target_setter = JS_UNDEFINED;
  static const struct { const char *name; int has; int bit; } boolean_flags[] = {
      { "configurable", JS_PROP_HAS_CONFIGURABLE, JS_PROP_CONFIGURABLE },
      { "enumerable", JS_PROP_HAS_ENUMERABLE, JS_PROP_ENUMERABLE },
      { "writable", JS_PROP_HAS_WRITABLE, JS_PROP_WRITABLE },
  };
  for (size_t i = 0; i < sizeof(boolean_flags) / sizeof(boolean_flags[0]); i++) {
    JSValue field = JS_GetPropertyStr(ctx, argv[2], boolean_flags[i].name);
    if (!JS_IsUndefined(field)) {
      flags |= boolean_flags[i].has;
      if (JS_ToBool(ctx, field)) flags |= boolean_flags[i].bit;
    }
    JS_FreeValue(ctx, field);
  }
  JSValue field = JS_GetPropertyStr(ctx, argv[2], "value");
  if (!JS_IsUndefined(field)) {
    flags |= JS_PROP_HAS_VALUE;
    target_value = JS_DupValue(ctx, field);
    if (JS_IsFunction(ctx, field)) {
      {
        JSValue info = export_function_result(owner_ctx, func_data[1],
            JS_GetOpaque2(ctx, func_data[1], g_realm_class_id), ctx, field);
        value = JS_GetPropertyStr(owner_ctx, info, "value");
        JS_FreeValue(owner_ctx, info);
      }
    } else {
      value = convert_value(owner_ctx, ctx, field);
    }
  }
  JS_FreeValue(ctx, field);
  field = JS_GetPropertyStr(ctx, argv[2], "get");
  if (JS_IsFunction(ctx, field)) {
    flags |= JS_PROP_HAS_GET;
    target_getter = JS_DupValue(ctx, field);
    getter = make_argument_proxy(owner_ctx, func_data[1],
        JS_GetOpaque2(ctx, func_data[1], g_realm_class_id), field);
  }
  JS_FreeValue(ctx, field);
  field = JS_GetPropertyStr(ctx, argv[2], "set");
  if (JS_IsFunction(ctx, field)) {
    flags |= JS_PROP_HAS_SET;
    target_setter = JS_DupValue(ctx, field);
    setter = make_argument_proxy(owner_ctx, func_data[1],
        JS_GetOpaque2(ctx, func_data[1], g_realm_class_id), field);
  }
  JS_FreeValue(ctx, field);
  /* The proxy target must receive the descriptor exactly as supplied in the
   * realm so QuickJS' invariant check passes; the sandbox receives a
   * cross-realm proxy for function values. */
  JSAtom target_atom = JS_NewAtom(ctx, key);
  JS_DefineProperty(ctx, argv[0], target_atom, target_value, target_getter,
                    target_setter, flags);
  JS_FreeAtom(ctx, target_atom);
  JSAtom owner_atom = JS_NewAtom(owner_ctx, key);
  int result = JS_DefineProperty(owner_ctx, ref->value, owner_atom, value,
                                 getter, setter, flags);
  if (result < 0) {
    JSValue ex = JS_GetException(owner_ctx);
    const char *msg = JS_ToCString(owner_ctx, ex);
    fprintf(stderr, "OWNERDEF key=%s result=%d err=%s\n", key, result,
            msg != NULL ? msg : "none");
    if (msg != NULL) JS_FreeCString(owner_ctx, msg);
    JS_FreeValue(owner_ctx, ex);
  }
  JS_FreeAtom(owner_ctx, owner_atom);
  JS_FreeValue(ctx, target_value);
  JS_FreeValue(ctx, target_getter);
  JS_FreeValue(ctx, target_setter);
  JS_FreeValue(owner_ctx, value);
  JS_FreeValue(owner_ctx, getter);
  JS_FreeValue(owner_ctx, setter);
  JS_FreeCString(ctx, key);
  JS_FreeValue(ctx, owned_key);
  return result < 0 ? JS_FALSE : JS_TRUE;
}

static JSValue make_object_proxy(JSContext *ctx, JSValueConst realm_object,
                                 int64_t id);

static vm_ref_t *vm_get_ref(JSContext *ctx, JSValueConst realm_object,
                            int64_t id) {
  vm_realm_t *realm = get_realm(ctx, realm_object);
  if (realm == NULL || id < 0 || (size_t)id >= realm->ref_count) {
    return NULL;
  }
  return &realm->refs[id];
}

static const char *proxy_key(JSContext *ctx, JSValueConst value,
                             JSValue *owned) {
  *owned = JS_UNDEFINED;
  if (JS_IsString(value)) {
    return JS_ToCString(ctx, value);
  }
  if (JS_IsNumber(value)) {
    int32_t index = 0;
    JS_ToInt32(ctx, &index, value);
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%d", index);
    *owned = JS_NewString(ctx, buffer);
    return JS_ToCString(ctx, *owned);
  }
  JSAtom atom = JS_ValueToAtom(ctx, value);
  if (atom == JS_ATOM_NULL) return NULL;
  const char *text = JS_AtomToCString(ctx, atom);
  JS_FreeAtom(ctx, atom);
  return text;
}

static JSValue vm_proxy_get(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[0]);
  vm_ref_t *ref = vm_get_ref(ctx, func_data[1], id);
  if (ref == NULL || argc < 2) return JS_UNDEFINED;
  JSValue owned_key = JS_UNDEFINED;
  const char *key = proxy_key(ctx, argv[1], &owned_key);
  if (key == NULL) return JS_UNDEFINED;
  JSContext *owner_ctx = jsrt_context_js(((vm_realm_t *)JS_GetOpaque2(
      ctx, func_data[1], g_realm_class_id))->owner);
  JSPropertyDescriptor target_desc;
  JSAtom target_atom = JS_NewAtom(ctx, key);
  int own = JS_GetOwnProperty(ctx, &target_desc, argv[0], target_atom);
  if (own == 1 &&
      !(target_desc.flags & JS_PROP_CONFIGURABLE) &&
      !(target_desc.flags & JS_PROP_WRITABLE) &&
      (target_desc.flags & JS_PROP_TMASK) == JS_PROP_NORMAL) {
    JSValue invariant = JS_DupValue(ctx, target_desc.value);
    JS_FreeAtom(ctx, target_atom);
    JS_FreeCString(ctx, key);
    JS_FreeValue(ctx, owned_key);
    return invariant;
  }
  JS_FreeAtom(ctx, target_atom);
  JSValue value = JS_GetPropertyStr(owner_ctx, ref->value, key);
  JS_FreeCString(ctx, key);
  JS_FreeValue(ctx, owned_key);
  if (JS_IsException(value)) {
    JSValue exception = JS_GetException(owner_ctx);
    JS_FreeValue(owner_ctx, exception);
    return JS_UNDEFINED;
  }
  if (JS_IsObject(value)) {
    JSValue marker = JS_GetPropertyStr(owner_ctx, value, "__jsrt_vm_fn_ref");
    if (JS_IsUndefined(marker)) {
      JS_FreeValue(owner_ctx, marker);
      marker = JS_GetPropertyStr(owner_ctx, value, "__jsrt_vm_obj_ref");
    }
    if (!JS_IsUndefined(marker)) {
      int64_t stored = -1;
      JS_ToInt64(owner_ctx, &stored, marker);
      JS_FreeValue(owner_ctx, marker);
      vm_realm_t *realm = JS_GetOpaque2(ctx, func_data[1], g_realm_class_id);
      if (realm != NULL && stored >= 0 && (size_t)stored < realm->ref_count) {
        JSValue original = JS_DupValue(ctx, realm->refs[stored].value);
        JS_FreeValue(owner_ctx, value);
        return original;
      }
    }
  }
  if (JS_IsFunction(owner_ctx, value)) {
    JSValue proxy = make_argument_proxy(ctx, func_data[1],
        JS_GetOpaque2(ctx, func_data[1], g_realm_class_id), value);
    JS_FreeValue(owner_ctx, value);
    return proxy;
  }
  if (JS_IsObject(value)) {
    vm_realm_t *realm = JS_GetOpaque2(ctx, func_data[1], g_realm_class_id);
    vm_ref_t *grown = realloc(realm->refs, (realm->ref_count + 1) * sizeof(*grown));
    if (grown == NULL) {
      JS_FreeValue(owner_ctx, value);
      return JS_UNDEFINED;
    }
    realm->refs = grown;
    size_t child = realm->ref_count++;
    realm->refs[child].name = NULL;
    realm->refs[child].value = value;
    JSValue proxy = make_object_proxy(ctx, func_data[1], (int64_t)child);
    return proxy;
  }
  JSValue result = convert_value(ctx, owner_ctx, value);
  JS_FreeValue(owner_ctx, value);
  return result;
}

static JSValue vm_store_function_ref(JSContext *ctx, JSValueConst realm_object,
                                     vm_realm_t *realm, JSValueConst function) {
  (void)realm_object;
  size_t id = realm->ref_count;
  vm_ref_t *grown = realloc(realm->refs, (realm->ref_count + 1) * sizeof(*grown));
  if (grown == NULL) return JS_ThrowOutOfMemory(ctx);
  realm->refs = grown;
  realm->refs[id].name = NULL;
  realm->refs[id].value = JS_DupValue(ctx, function);
  realm->ref_count++;
  return JS_NewInt64(ctx, (int64_t)id);
}

static JSValue vm_proxy_set(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[0]);
  vm_ref_t *ref = vm_get_ref(ctx, func_data[1], id);
  if (ref == NULL || argc < 3) return JS_FALSE;
  JSValue owned_key = JS_UNDEFINED;
  const char *key = proxy_key(ctx, argv[1], &owned_key);
  if (key == NULL) return JS_FALSE;
  JSContext *owner_ctx = jsrt_context_js(((vm_realm_t *)JS_GetOpaque2(
      ctx, func_data[1], g_realm_class_id))->owner);
  JSValue value = JS_UNDEFINED;
  JSValue proxy_id = JS_GetPropertyStr(ctx, argv[2], "__jsrt_vm_ref_id");
  int64_t source_id = -1;
  if (!JS_IsUndefined(proxy_id)) JS_ToInt64(ctx, &source_id, proxy_id);
  JS_FreeValue(ctx, proxy_id);
  vm_ref_t *source_ref = source_id >= 0
      ? vm_get_ref(ctx, func_data[1], source_id) : NULL;
  vm_realm_t *realm = JS_GetOpaque2(ctx, func_data[1], g_realm_class_id);
  JSValue stored_id = JS_UNDEFINED;
  if (source_ref != NULL) {
    value = JS_DupValue(owner_ctx, source_ref->value);
  } else if (JS_IsFunction(ctx, argv[2])) {
    stored_id = vm_store_function_ref(ctx, func_data[1], realm, argv[2]);
    value = make_argument_proxy(owner_ctx, func_data[1], realm, argv[2]);
  } else if (JS_IsArray(ctx, argv[2])) {
    size_t object_id = realm->ref_count;
    vm_ref_t *grown = realloc(realm->refs, (realm->ref_count + 1) * sizeof(*grown));
    if (grown == NULL) return JS_FALSE;
    realm->refs = grown;
    realm->refs[object_id].name = NULL;
    realm->refs[object_id].value = JS_DupValue(ctx, argv[2]);
    realm->ref_count++;
    stored_id = JS_NewInt64(owner_ctx, (int64_t)object_id);
    value = convert_value(owner_ctx, ctx, argv[2]);
  } else {
    value = convert_value(owner_ctx, ctx, argv[2]);
  }
  if (!JS_IsUndefined(stored_id)) {
    JS_DefinePropertyValueStr(owner_ctx, value,
        JS_IsFunction(ctx, argv[2]) ? "__jsrt_vm_fn_ref" : "__jsrt_vm_obj_ref",
        stored_id, JS_PROP_CONFIGURABLE);
  }
  int result = JS_SetPropertyStr(owner_ctx, ref->value, key, value);
  JS_FreeCString(ctx, key);
  return result < 0 ? JS_FALSE : JS_TRUE;
}

static JSValue make_object_proxy(JSContext *ctx, JSValueConst realm_object,
                                 int64_t id) {
  JSValue target = JS_NewObject(ctx);
  JSValue handler = JS_NewObject(ctx);
  JSValue data[2] = { JS_NewInt64(ctx, id), JS_DupValue(ctx, realm_object) };
  JS_SetPropertyStr(ctx, handler, "get",
      JS_NewCFunctionData(ctx, vm_proxy_get, 1, 0, 2, data));
  JS_SetPropertyStr(ctx, handler, "set",
      JS_NewCFunctionData(ctx, vm_proxy_set, 2, 0, 2, data));
  JS_SetPropertyStr(ctx, handler, "defineProperty",
      JS_NewCFunctionData(ctx, vm_proxy_define, 3, 0, 2, data));
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ctor = JS_GetPropertyStr(ctx, global, "Proxy");
  JSValue args[2] = { target, handler };
  JSValue proxy = JS_CallConstructor(ctx, ctor, 2, args);
  if (!JS_IsException(proxy)) {
    JS_DefinePropertyValueStr(ctx, proxy, "__jsrt_vm_ref_id", JS_NewInt64(ctx, id),
                              JS_PROP_CONFIGURABLE);
  }
  JS_FreeValue(ctx, ctor);
  JS_FreeValue(ctx, global);
  return proxy;
}

static JSValue vm_out_proxy_get(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  vm_realm_t *realm = get_realm(ctx, func_data[0]);
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[1]);
  if (realm == NULL || realm->realm == NULL || id < 0 ||
      (size_t)id >= realm->out_ref_count || argc < 2) {
    return JS_UNDEFINED;
  }
  JSValue owned_key = JS_UNDEFINED;
  const char *key = proxy_key(ctx, argv[1], &owned_key);
  if (key == NULL) return JS_UNDEFINED;
  JSValue value = JS_GetPropertyStr(realm->realm, realm->out_refs[id].value, key);
  JS_FreeCString(ctx, key);
  JS_FreeValue(ctx, owned_key);
  if (JS_IsException(value)) {
    JS_FreeValue(realm->realm, JS_GetException(realm->realm));
    return JS_UNDEFINED;
  }
  JSValue result = JS_IsFunction(realm->realm, value)
      ? export_function_result(ctx, func_data[0], realm, realm->realm, value)
      : convert_value(ctx, realm->realm, value);
  if (JS_IsFunction(realm->realm, value)) {
    JSValue info = result;
    result = JS_GetPropertyStr(ctx, info, "value");
    JS_FreeValue(ctx, info);
  }
  JS_FreeValue(realm->realm, value);
  return result;
}

static JSValue vm_out_proxy_set(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv, int magic, JSValue *func_data) {
  (void)this_val;
  (void)magic;
  vm_realm_t *realm = get_realm(ctx, func_data[0]);
  int64_t id = 0;
  JS_ToInt64(ctx, &id, func_data[1]);
  if (realm == NULL || realm->realm == NULL || id < 0 ||
      (size_t)id >= realm->out_ref_count || argc < 3) {
    return JS_FALSE;
  }
  JSValue owned_key = JS_UNDEFINED;
  const char *key = proxy_key(ctx, argv[1], &owned_key);
  if (key == NULL) return JS_FALSE;
  JSValue value = JS_IsFunction(ctx, argv[2])
      ? make_argument_proxy(ctx, func_data[0], realm, argv[2])
      : convert_value(realm->realm, ctx, argv[2]);
  int result = JS_SetPropertyStr(realm->realm, realm->out_refs[id].value, key, value);
  JS_FreeCString(ctx, key);
  JS_FreeValue(ctx, owned_key);
  return result < 0 ? JS_FALSE : JS_TRUE;
}

static JSValue make_out_object_proxy(JSContext *ctx, JSValueConst realm_object,
                                     int64_t id) {
  JSValue target = JS_NewObject(ctx);
  JSValue handler = JS_NewObject(ctx);
  JSValue data[2] = { JS_DupValue(ctx, realm_object), JS_NewInt64(ctx, id) };
  JS_SetPropertyStr(ctx, handler, "get",
      JS_NewCFunctionData(ctx, vm_out_proxy_get, 1, 0, 2, data));
  JS_SetPropertyStr(ctx, handler, "set",
      JS_NewCFunctionData(ctx, vm_out_proxy_set, 2, 0, 2, data));
  JS_FreeValue(ctx, data[0]);
  JS_FreeValue(ctx, data[1]);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ctor = JS_GetPropertyStr(ctx, global, "Proxy");
  JSValue args[2] = { target, handler };
  JSValue proxy = JS_CallConstructor(ctx, ctor, 2, args);
  JS_FreeValue(ctx, ctor);
  JS_FreeValue(ctx, global);
  return proxy;
}

static JSValue native_set_global_ref(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) return JS_ThrowTypeError(ctx, "setGlobalRef requires (realm, name, value)");
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) return JS_ThrowTypeError(ctx, "invalid vm realm");
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) return JS_EXCEPTION;
  size_t id = realm->ref_count;
  vm_ref_t *grown = realloc(realm->refs, (realm->ref_count + 1) * sizeof(*grown));
  if (grown == NULL) {
    JS_FreeCString(ctx, name);
    return JS_ThrowOutOfMemory(ctx);
  }
  realm->refs = grown;
  realm->refs[id].name = NULL;
  realm->refs[id].value = JS_DupValue(ctx, argv[2]);
  realm->ref_count++;
  JSValue proxy = make_object_proxy(realm->realm, argv[0], (int64_t)id);
  JSValue global = JS_GetGlobalObject(realm->realm);
  JS_SetPropertyStr(realm->realm, global, name, proxy);
  JS_FreeValue(realm->realm, global);
  JS_FreeCString(ctx, name);
  return JS_UNDEFINED;
}

static JSValue native_set_global_json(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) {
    return JS_ThrowTypeError(ctx, "setGlobalJson requires (realm, name, json)");
  }
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) {
    return JS_ThrowTypeError(ctx, "invalid vm realm");
  }
  const char *name = JS_ToCString(ctx, argv[1]);
  const char *json = JS_ToCString(ctx, argv[2]);
  if (name == NULL || json == NULL) {
    if (name != NULL) {
      JS_FreeCString(ctx, name);
    }
    return JS_EXCEPTION;
  }
  JSContext *realm_ctx = realm->realm;
  JSValue global = JS_GetGlobalObject(realm_ctx);
  JSValue parsed = JS_ParseJSON(realm_ctx, json, strlen(json), "<vm-sandbox>");
  if (JS_IsException(parsed)) {
    JS_FreeValue(realm_ctx, global);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, json);
    return JS_ThrowTypeError(ctx, "could not copy sandbox value for '%s'", name);
  }
  JS_SetPropertyStr(realm_ctx, global, name, parsed);
  JS_FreeValue(realm_ctx, global);
  JS_FreeCString(ctx, name);
  JS_FreeCString(ctx, json);
  return JS_UNDEFINED;
}

/* Convert a caller-context value into the realm context. */
static JSValue vm_realm_error(JSContext *ctx, JSContext *realm_ctx) {
  JSValue exception = JS_GetException(realm_ctx);
  const char *text = JS_ToCString(realm_ctx, exception);
  JSValue error = make_error_with_code(
      ctx, "ERR_SCRIPT_EXECUTION_FAILED", text != NULL ? text : "VM script error");
  if (text != NULL) JS_FreeCString(realm_ctx, text);
  JS_FreeValue(realm_ctx, exception);
  return error;
}

static JSValue import_argument(JSContext *ctx, JSContext *realm_ctx,
                               JSValueConst value) {
  if (JS_IsUndefined(value)) return JS_UNDEFINED;
  if (JS_IsNull(value)) return JS_NULL;
  if (JS_IsBool(value)) return JS_NewBool(realm_ctx, JS_ToBool(ctx, value));
  if (JS_IsNumber(value)) {
    double number = 0;
    JS_ToFloat64(ctx, &number, value);
    return JS_NewFloat64(realm_ctx, number);
  }
  if (JS_IsString(value)) {
    const char *text = JS_ToCString(ctx, value);
    JSValue result = JS_NewString(realm_ctx, text != NULL ? text : "");
    if (text != NULL) JS_FreeCString(ctx, text);
    return result;
  }
  JSValue json = JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED);
  if (JS_IsException(json) || JS_IsUndefined(json)) {
    if (!JS_IsException(json)) JS_FreeValue(ctx, json);
    return JS_UNDEFINED;
  }
  const char *text = JS_ToCString(ctx, json);
  JSValue result = text != NULL
      ? JS_ParseJSON(realm_ctx, text, strlen(text), "<vm-argument>")
      : JS_UNDEFINED;
  if (text != NULL) JS_FreeCString(ctx, text);
  JS_FreeValue(ctx, json);
  return result;
}

static JSValue native_call_function(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) return JS_ThrowTypeError(ctx, "callFunction requires (realm, name, args)");
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) {
    return JS_ThrowTypeError(ctx, "invalid vm realm");
  }
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) return JS_EXCEPTION;
  JSContext *realm_ctx = realm->realm;
  JSValue global = JS_GetGlobalObject(realm_ctx);
  JSValue fn = JS_GetPropertyStr(realm_ctx, global, name);
  JS_FreeValue(realm_ctx, global);
  if (!JS_IsFunction(realm_ctx, fn)) {
    JS_FreeValue(realm_ctx, fn);
    JS_FreeCString(ctx, name);
    return JS_ThrowTypeError(ctx, "VM global is not callable: %s", name);
  }
  int count = 0;
  JSValue length = JS_GetPropertyStr(ctx, argv[2], "length");
  JS_ToInt32(ctx, &count, length);
  JS_FreeValue(ctx, length);
  JSValue *args = count > 0 ? js_malloc(ctx, sizeof(*args) * (size_t)count) : NULL;
  if (count > 0 && args == NULL) {
    JS_FreeValue(realm_ctx, fn);
    JS_FreeCString(ctx, name);
    return JS_ThrowOutOfMemory(ctx);
  }
  bool construct = argc >= 4 && JS_ToBool(ctx, argv[3]);
  for (int i = 0; i < count; i++) {
    JSValue item = JS_GetPropertyUint32(ctx, argv[2], (uint32_t)i);
    if (JS_IsFunction(ctx, item)) {
      args[i] = make_argument_proxy(ctx, argv[0], realm, item);
    } else {
      args[i] = import_argument(ctx, realm_ctx, item);
    }
    JS_FreeValue(ctx, item);
  }
  JSValue result = construct
      ? JS_CallConstructor(realm_ctx, fn, count, args)
      : JS_Call(realm_ctx, fn, JS_UNDEFINED, count, args);
  for (int i = 0; i < count; i++) JS_FreeValue(realm_ctx, args[i]);
  if (args != NULL) js_free(ctx, args);
  JS_FreeValue(realm_ctx, fn);
  JS_FreeCString(ctx, name);
  if (JS_IsException(result)) return vm_realm_error(ctx, realm_ctx);
  JSValue exported = JS_IsFunction(realm_ctx, result)
      ? export_function_result(ctx, argv[0], realm, realm_ctx, result)
      : export_value(ctx, realm_ctx, result);
  JS_FreeValue(realm_ctx, result);
  return exported;
}

static JSValue native_realm_fn_get(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 3) return JS_UNDEFINED;
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) return JS_UNDEFINED;
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) return JS_UNDEFINED;
  JSValue global = JS_GetGlobalObject(realm->realm);
  JSValue fn = JS_GetPropertyStr(realm->realm, global, name);
  JS_FreeValue(realm->realm, global);
  JSValue value = JS_UNDEFINED;
  if (JS_IsObject(fn)) {
    JSAtom atom = JS_ValueToAtom(realm->realm, argv[2]);
    if (atom != JS_ATOM_NULL) {
      value = JS_GetProperty(realm->realm, fn, atom);
      JS_FreeAtom(realm->realm, atom);
    }
    if (JS_IsException(value)) {
      JS_FreeValue(realm->realm, JS_GetException(realm->realm));
      value = JS_UNDEFINED;
    }
  }
  JSValue converted = JS_IsFunction(realm->realm, value)
      ? export_function_result(ctx, argv[0], realm, realm->realm, value)
      : convert_value(ctx, realm->realm, value);
  if (JS_IsFunction(realm->realm, value)) {
    JSValue info = converted;
    converted = JS_GetPropertyStr(ctx, info, "value");
    JS_FreeValue(ctx, info);
  }
  JS_FreeValue(realm->realm, value);
  JS_FreeValue(realm->realm, fn);
  JS_FreeCString(ctx, name);
  return converted;
}

static JSValue native_realm_fn_set(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 4) return JS_FALSE;
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) return JS_FALSE;
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) return JS_FALSE;
  JSValue global = JS_GetGlobalObject(realm->realm);
  JSValue fn = JS_GetPropertyStr(realm->realm, global, name);
  JS_FreeValue(realm->realm, global);
  JSValue value = JS_IsFunction(ctx, argv[3])
      ? make_argument_proxy(ctx, argv[0], realm, argv[3])
      : convert_value(realm->realm, ctx, argv[3]);
  int result = -1;
  if (JS_IsObject(fn)) {
    JSAtom atom = JS_ValueToAtom(realm->realm, argv[2]);
    if (atom != JS_ATOM_NULL) {
      result = JS_SetProperty(realm->realm, fn, atom, value);
      JS_FreeAtom(realm->realm, atom);
    }
  }
  JS_FreeValue(realm->realm, fn);
  JS_FreeCString(ctx, name);
  return result < 0 ? JS_FALSE : JS_TRUE;
}

static JSValue native_snapshot_object(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) return JS_ThrowTypeError(ctx, "snapshotObject requires (realm, name)");
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) return JS_ThrowTypeError(ctx, "invalid vm realm");
  const char *name = JS_ToCString(ctx, argv[1]);
  if (name == NULL) return JS_EXCEPTION;
  JSContext *realm_ctx = realm->realm;
  JSValue global = JS_GetGlobalObject(realm_ctx);
  JSValue source = JS_GetPropertyStr(realm_ctx, global, name);
  JS_FreeValue(realm_ctx, global);
  JSValue proxy_id = JS_GetPropertyStr(realm_ctx, source, "__jsrt_vm_ref_id");
  if (!JS_IsUndefined(proxy_id)) {
    int64_t source_id = -1;
    JS_ToInt64(realm_ctx, &source_id, proxy_id);
    JS_FreeValue(realm_ctx, proxy_id);
    if (source_id >= 0 && (size_t)source_id < realm->ref_count) {
      JSValue original = JS_DupValue(ctx, realm->refs[source_id].value);
      JS_FreeValue(realm_ctx, source);
      return original;
    }
  } else {
    JS_FreeValue(realm_ctx, proxy_id);
  }
  bool source_is_array = JS_IsArray(realm_ctx, source);
  if (!source_is_array && JS_IsObject(source)) {
    JSValue length = JS_GetPropertyStr(realm_ctx, source, "length");
    if (JS_IsNumber(length)) source_is_array = true;
    JS_FreeValue(realm_ctx, length);
  }
  JSValue result = source_is_array ? JS_NewArray(ctx) : JS_NewObject(ctx);
  JSPropertyEnum *properties = NULL;
  uint32_t count = 0;
  if (JS_IsObject(source) &&
      JS_GetOwnPropertyNames(realm_ctx, &properties, &count, source,
                             JS_GPN_STRING_MASK) == 0) {
    for (uint32_t i = 0; i < count; i++) {
      const char *key = JS_AtomToCString(realm_ctx, properties[i].atom);
      if (key == NULL) {
        JS_FreeAtom(realm_ctx, properties[i].atom);
        continue;
      }
      JSValue value = JS_GetProperty(realm_ctx, source, properties[i].atom);
      if (!JS_IsException(value)) {
        JSValue converted = JS_IsFunction(realm_ctx, value)
            ? export_function_result(ctx, argv[0], realm, realm_ctx, value)
            : convert_value(ctx, realm_ctx, value);
        if (JS_IsFunction(realm_ctx, value)) {
          JSValue info = converted;
          converted = JS_GetPropertyStr(ctx, info, "value");
          JS_FreeValue(ctx, info);
        }
        JSAtom target_atom = JS_NewAtom(ctx, key);
        JS_DefinePropertyValue(ctx, result, target_atom, converted,
                               JS_PROP_WRITABLE | JS_PROP_ENUMERABLE |
                               JS_PROP_CONFIGURABLE);
        JS_FreeAtom(ctx, target_atom);
      } else {
        JS_FreeValue(realm_ctx, JS_GetException(realm_ctx));
      }
      JS_FreeValue(realm_ctx, value);
      JS_FreeCString(realm_ctx, key);
      JS_FreeAtom(realm_ctx, properties[i].atom);
    }
    js_free(realm_ctx, properties);
  }
  JS_FreeValue(realm_ctx, source);
  JS_FreeCString(ctx, name);
  return result;
}

static JSValue native_snapshot(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "snapshot requires a realm");
  }
  vm_realm_t *realm = get_realm(ctx, argv[0]);
  if (realm == NULL || realm->realm == NULL) {
    return JS_ThrowTypeError(ctx, "invalid vm realm");
  }
  JSContext *realm_ctx = realm->realm;
  JSValue global = JS_GetGlobalObject(realm_ctx);
  JSPropertyEnum *properties = NULL;
  uint32_t count = 0;
  JSValue snapshot = JS_NewObject(ctx);
  if (JS_GetOwnPropertyNames(realm_ctx, &properties, &count, global,
                             JS_GPN_STRING_MASK) == 0) {
    for (uint32_t i = 0; i < count; i++) {
      const char *name = JS_AtomToCString(realm_ctx, properties[i].atom);
      if (name == NULL) {
        continue;
      }
      JSValue value = JS_GetPropertyStr(realm_ctx, global, name);
      if (JS_IsFunction(realm_ctx, value)) {
        JSValue info = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, info, "kind", JS_NewString(ctx, "function"));
        JS_SetPropertyStr(ctx, info, "value", JS_NewString(ctx, name));
        JS_SetPropertyStr(ctx, snapshot, name, info);
      } else {
        JS_SetPropertyStr(ctx, snapshot, name,
                          export_value(ctx, realm_ctx, value));
      }
      JS_FreeValue(realm_ctx, value);
      JS_FreeCString(realm_ctx, name);
      JS_FreeAtom(realm_ctx, properties[i].atom);
    }
    js_free(realm_ctx, properties);
  }
  JS_FreeValue(realm_ctx, global);
  return snapshot;
}

int jsrt_vm_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  ensure_realm_class(ctx);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  JS_DefinePropertyValueStr(
      ctx, native, "evalThis",
      JS_NewCFunction(ctx, native_eval_this, "evalThis", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "createRealm",
      JS_NewCFunction(ctx, native_create_realm, "createRealm", 0),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "evalRealm",
      JS_NewCFunction(ctx, native_eval_realm, "evalRealm", 4),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "setGlobal",
      JS_NewCFunction(ctx, native_set_global, "setGlobal", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "setGlobalJson",
      JS_NewCFunction(ctx, native_set_global_json, "setGlobalJson", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "snapshotObject",
      JS_NewCFunction(ctx, native_snapshot_object, "snapshotObject", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "snapshot",
      JS_NewCFunction(ctx, native_snapshot, "snapshot", 1),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "realmFnGet",
      JS_NewCFunction(ctx, native_realm_fn_get, "realmFnGet", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "realmFnSet",
      JS_NewCFunction(ctx, native_realm_fn_set, "realmFnSet", 4),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "setGlobalRef",
      JS_NewCFunction(ctx, native_set_global_ref, "setGlobalRef", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "setGlobalCallable",
      JS_NewCFunction(ctx, native_set_global_callable, "setGlobalCallable", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "callFunction",
      JS_NewCFunction(ctx, native_call_function, "callFunction", 4),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_vm", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);

  return jsrt_builtin_module_register(context, "node:vm", jsrt_vm_qbc,
                                      jsrt_vm_qbc_size);
}
