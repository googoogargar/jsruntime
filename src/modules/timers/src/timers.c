/*
 * node:timers C side.
 *
 * The JS module owns the Timeout objects and semantics; this side only talks to
 * the event loop: it maps handles to loop timer ids, dispatches firings back
 * into JS (__jsrt_timer_dispatch), and cancels per-context timers during
 * teardown.
 */
#define _GNU_SOURCE
#include "timers/module.h"

#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_timers_qbc[];
extern const uint32_t jsrt_timers_qbc_size;

typedef struct {
  uint64_t handle;
  uint64_t loop_timer_id;
  jsrt_context_t *context;
  bool repeat;
} timer_binding;

static timer_binding **bindings;
static size_t binding_count;
static size_t binding_cap;
static uint64_t next_handle;

static void define_hidden_property(JSContext *ctx, JSValueConst object,
                                   const char *name, JSValue value) {
  (void)JS_DefinePropertyValueStr(
      ctx, object, name, value, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

static timer_binding *find_binding(uint64_t handle) {
  for (size_t i = 0; i < binding_count; i++) {
    if (bindings[i]->handle == handle) {
      return bindings[i];
    }
  }
  return NULL;
}

static timer_binding *remove_binding(uint64_t handle) {
  for (size_t i = 0; i < binding_count; i++) {
    if (bindings[i]->handle != handle) {
      continue;
    }
    timer_binding *binding = bindings[i];
    bindings[i] = bindings[--binding_count];
    return binding;
  }
  return NULL;
}

static void timer_fire(jsrt_loop_t *loop, void *arg) {
  (void)loop;
  timer_binding *binding = arg;
  const uint64_t handle = binding->handle;
  const bool repeat = binding->repeat;
  jsrt_context_t *context = binding->context;

  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue dispatch = JS_GetPropertyStr(ctx, global, "__jsrt_timer_dispatch");
  JS_FreeValue(ctx, global);
  if (JS_IsFunction(ctx, dispatch)) {
    JSValue argument = JS_NewFloat64(ctx, (double)handle);
    JSValue result = JS_Call(ctx, dispatch, JS_UNDEFINED, 1, &argument);
    if (JS_IsException(result)) {
      jsrt_context_dump_exception(context);
    }
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, argument);
  }
  JS_FreeValue(ctx, dispatch);

  if (!repeat) {
    timer_binding *removed = remove_binding(handle);
    if (removed != NULL) {
      free(removed);
    }
  }
}

static JSValue native_add_timer(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context == NULL) {
    return JS_ThrowInternalError(ctx, "timer created outside a runtime");
  }
  int64_t delay_ms = 0;
  if (argc >= 1) {
    int32_t value = 0;
    if (JS_ToInt32(ctx, &value, argv[0]) < 0) {
      return JS_EXCEPTION;
    }
    delay_ms = value < 0 ? 0 : value;
  }
  bool repeat = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;

  if (binding_count == binding_cap) {
    size_t cap = binding_cap != 0 ? binding_cap * 2 : 16;
    timer_binding **grown = realloc(bindings, cap * sizeof(*grown));
    if (grown == NULL) {
      return JS_ThrowOutOfMemory(ctx);
    }
    bindings = grown;
    binding_cap = cap;
  }
  timer_binding *binding = calloc(1, sizeof(*binding));
  if (binding == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  binding->handle = ++next_handle;
  binding->context = context;
  binding->repeat = repeat;

  jsrt_loop_t *loop = jsrt_context_loop(context);
  binding->loop_timer_id = jsrt_loop_add_timer_ex(
      loop, delay_ms, repeat ? delay_ms : 0, true, timer_fire, binding);
  if (binding->loop_timer_id == 0) {
    free(binding);
    return JS_ThrowOutOfMemory(ctx);
  }
  bindings[binding_count++] = binding;
  return JS_NewFloat64(ctx, (double)binding->handle);
}

static JSValue native_cancel_timer(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context == NULL || argc < 1) {
    return JS_UNDEFINED;
  }
  double raw = 0;
  if (JS_ToFloat64(ctx, &raw, argv[0]) < 0) {
    return JS_EXCEPTION;
  }
  timer_binding *binding = remove_binding((uint64_t)raw);
  if (binding != NULL) {
    (void)jsrt_loop_cancel_timer(jsrt_context_loop(binding->context),
                                 binding->loop_timer_id);
    free(binding);
  }
  return JS_UNDEFINED;
}

static JSValue native_set_timer_ref(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_UNDEFINED;
  }
  double raw = 0;
  if (JS_ToFloat64(ctx, &raw, argv[0]) < 0) {
    return JS_EXCEPTION;
  }
  timer_binding *binding = find_binding((uint64_t)raw);
  if (binding != NULL) {
    (void)jsrt_loop_timer_set_ref(jsrt_context_loop(binding->context),
                                  binding->loop_timer_id,
                                  JS_ToBool(ctx, argv[1]) != 0);
  }
  return JS_UNDEFINED;
}

static void timers_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = binding_count; i > 0; i--) {
    timer_binding *binding = bindings[i - 1];
    if (binding->context != context) {
      continue;
    }
    (void)jsrt_loop_cancel_timer(jsrt_context_loop(context),
                                 binding->loop_timer_id);
    free(remove_binding(binding->handle));
  }
}

int jsrt_timers_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  define_hidden_property(ctx, native, "addTimer",
                         JS_NewCFunction(ctx, native_add_timer, "addTimer", 2));
  define_hidden_property(
      ctx, native, "cancelTimer",
      JS_NewCFunction(ctx, native_cancel_timer, "cancelTimer", 1));
  define_hidden_property(
      ctx, native, "setTimerRef",
      JS_NewCFunction(ctx, native_set_timer_ref, "setTimerRef", 2));
  define_hidden_property(ctx, global, "__jsrt_timers", native);
  JS_FreeValue(ctx, global);

  jsrt_context_add_cleanup(context, timers_cleanup, context);
  return jsrt_builtin_module_register(context, "node:timers", jsrt_timers_qbc,
                                      jsrt_timers_qbc_size);
}
