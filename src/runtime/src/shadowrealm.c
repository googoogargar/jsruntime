/*
 * ShadowRealm support.
 *
 * A ShadowRealm owns a separate QuickJS context on the same JSRuntime: it has
 * its own global object and intrinsics, while timers/microtasks still run on
 * the single event loop. Values crossing the boundary are restricted to
 * primitives (objects, including functions, raise a TypeError), which is the
 * part of the specification that can be implemented before the module system
 * (importValue) and callable wrapping land.
 *
 * Realm contexts are tracked by the owning runtime context and freed at safe
 * points: a GC finalizer only queues the context, the loop frees it outside
 * GC/JavaScript execution.
 */
#include "shadowrealm.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "quickjs.h"

typedef struct jsrt_shadow_realm {
  jsrt_context_t *owner;
  JSContext *realm_ctx;
} jsrt_shadow_realm;

static JSClassID shadow_realm_class_id;
static bool shadow_realm_class_id_created;

static void shadow_realm_finalizer(JSRuntime *rt, JSValue value) {
  (void)rt;
  jsrt_shadow_realm *realm = JS_GetOpaque(value, shadow_realm_class_id);
  if (realm == NULL) {
    return;
  }
  if (realm->realm_ctx != NULL && realm->owner != NULL) {
    jsrt_context_queue_dead_realm(realm->owner, realm->realm_ctx);
  }
  free(realm);
}

static const JSClassDef shadow_realm_class = {
    .class_name = "ShadowRealm",
    .finalizer = shadow_realm_finalizer,
};

static void ensure_shadow_realm_class(JSContext *ctx) {
  if (!shadow_realm_class_id_created) {
    JS_NewClassID(&shadow_realm_class_id);
    shadow_realm_class_id_created = true;
  }
  /* Returns -1 when the class is already registered for this runtime, which is
   * the normal case for the main context and every realm context. */
  (void)JS_NewClass(JS_GetRuntime(ctx), shadow_realm_class_id,
                    &shadow_realm_class);
}

/* Build an error in the caller realm carrying the realm-side message. */
static JSValue throw_realm_error(JSContext *ctx, JSContext *realm_ctx) {
  JSValue exception = JS_GetException(realm_ctx);
  char *message = jsrt_context_format_exception(realm_ctx, exception);
  JS_FreeValue(realm_ctx, exception);
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    free(message);
    return error;
  }
  if (message != NULL) {
    JS_DefinePropertyValueStr(ctx, error, "message", JS_NewString(ctx, message),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    free(message);
  }
  return JS_Throw(ctx, error);
}

static JSValue shadow_realm_evaluate(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  jsrt_shadow_realm *realm =
      JS_GetOpaque2(ctx, this_val, shadow_realm_class_id);
  if (realm == NULL || realm->realm_ctx == NULL) {
    return JS_ThrowTypeError(ctx, "invalid ShadowRealm receiver");
  }
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "ShadowRealm.evaluate requires a source text");
  }
  const char *source = JS_ToCString(ctx, argv[0]);
  if (source == NULL) {
    return JS_EXCEPTION;
  }
  JSValue result = JS_Eval(realm->realm_ctx, source, strlen(source),
                           "<shadowrealm>", JS_EVAL_TYPE_GLOBAL);
  JS_FreeCString(ctx, source);

  if (JS_IsException(result)) {
    return throw_realm_error(ctx, realm->realm_ctx);
  }
  if (JS_IsObject(result)) {
    JS_FreeValue(realm->realm_ctx, result);
    return JS_ThrowTypeError(
        ctx, "ShadowRealm.evaluate must return a primitive value");
  }
  return result;
}

static JSValue shadow_realm_import_value(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "ShadowRealm.importValue requires a specifier");
  }
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue helper = JS_GetPropertyStr(ctx, global, "__jsrt_module_import_value");
  JS_FreeValue(ctx, global);
  if (!JS_IsFunction(ctx, helper)) {
    JS_FreeValue(ctx, helper);
    return JS_ThrowTypeError(
        ctx, "ShadowRealm.importValue() requires the module system");
  }
  JSValue name = argc >= 2 ? argv[1] : JS_UNDEFINED;
  JSValue result = JS_Call(ctx, helper, JS_UNDEFINED, 2,
                           (JSValueConst[]){argv[0], name});
  JS_FreeValue(ctx, helper);
  if (JS_IsException(result)) {
    return result;
  }
  /* ShadowRealm values crossing the boundary are primitives. */
  if (JS_IsObject(result)) {
    JS_FreeValue(ctx, result);
    return JS_ThrowTypeError(
        ctx, "ShadowRealm.importValue only supports primitive exports");
  }
  return result;
}

static JSValue shadow_realm_constructor(JSContext *ctx, JSValueConst new_target,
                                        int argc, JSValueConst *argv) {
  (void)new_target;
  (void)argc;
  (void)argv;
  jsrt_context_t *owner = jsrt_context_owner(ctx);
  if (owner == NULL) {
    return JS_ThrowInternalError(ctx, "ShadowRealm created outside a runtime");
  }
  JSRuntime *runtime = JS_GetRuntime(ctx);
  JSContext *realm_ctx = JS_NewContext(runtime);
  if (realm_ctx == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_SetContextOpaque(realm_ctx, owner);

  jsrt_shadow_realm *realm = calloc(1, sizeof(*realm));
  if (realm == NULL) {
    JS_FreeContext(realm_ctx);
    return JS_ThrowOutOfMemory(ctx);
  }
  realm->owner = owner;
  realm->realm_ctx = realm_ctx;

  JSValue object = JS_NewObjectClass(ctx, shadow_realm_class_id);
  if (JS_IsException(object)) {
    JS_FreeContext(realm_ctx);
    free(realm);
    return object;
  }
  JS_SetOpaque(object, realm);
  jsrt_context_track_realm(owner, realm_ctx);
  /* The realm gets its own intrinsics, including its own ShadowRealm. */
  jsrt_shadowrealm_install(owner, realm_ctx);
  return object;
}

void jsrt_shadowrealm_install(jsrt_context_t *owner, JSContext *ctx) {
  (void)owner;
  ensure_shadow_realm_class(ctx);

  JSValue global = JS_GetGlobalObject(ctx);
  JSValue constructor = JS_NewCFunction2(ctx, shadow_realm_constructor,
                                         "ShadowRealm", 0,
                                         JS_CFUNC_constructor, 0);
  if (JS_IsException(constructor)) {
    JS_FreeValue(ctx, global);
    return;
  }
  JSValue prototype = JS_NewObject(ctx);
  if (JS_IsException(prototype)) {
    JS_FreeValue(ctx, constructor);
    JS_FreeValue(ctx, global);
    return;
  }
  JS_SetPropertyStr(ctx, prototype, "evaluate",
                    JS_NewCFunction(ctx, shadow_realm_evaluate, "evaluate", 1));
  JS_SetPropertyStr(
      ctx, prototype, "importValue",
      JS_NewCFunction(ctx, shadow_realm_import_value, "importValue", 2));
  JS_SetPropertyStr(ctx, prototype, "constructor",
                    JS_DupValue(ctx, constructor));
  /* Instances created with JS_NewObjectClass inherit this class prototype. */
  JS_SetClassProto(ctx, shadow_realm_class_id,
                   JS_DupValue(ctx, prototype));
  JS_SetPropertyStr(ctx, constructor, "prototype", prototype);
  JS_SetPropertyStr(ctx, global, "ShadowRealm", constructor);
  JS_FreeValue(ctx, global);
}
