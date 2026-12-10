/* Registers the precompiled node:async_hooks builtin module. */
#include "async_hooks/module.h"

#include "internal/builtin_module.h"

extern const uint8_t jsrt_async_hooks_qbc[];
extern const uint32_t jsrt_async_hooks_qbc_size;


#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "context.h"
#include "quickjs.h"

typedef struct {
  jsrt_context_t *context;
  JSValue callback;
  bool in_hook;
} promise_hook_state_t;

static promise_hook_state_t *hook_states;
static size_t hook_state_count;

static promise_hook_state_t *hook_state_for(jsrt_context_t *context) {
  for (size_t i = 0; i < hook_state_count; i++) {
    if (hook_states[i].context == context) {
      return &hook_states[i];
    }
  }
  promise_hook_state_t *grown = realloc(hook_states,
                                        (hook_state_count + 1) * sizeof(*grown));
  if (grown == NULL) {
    return NULL;
  }
  hook_states = grown;
  promise_hook_state_t *state = &hook_states[hook_state_count++];
  memset(state, 0, sizeof(*state));
  state->context = context;
  state->callback = JS_UNDEFINED;
  return state;
}

static void promise_hook_dispatch(JSContext *ctx, int event,
                                  JSValueConst promise, void *opaque) {
  promise_hook_state_t *state = opaque;
  if (state == NULL || state->in_hook || !JS_IsFunction(ctx, state->callback)) {
    return;
  }
  state->in_hook = true;
  JSValue arguments[2];
  arguments[0] = JS_NewInt32(ctx, event);
  arguments[1] = JS_DupValue(ctx, promise);
  JSValue result = JS_Call(ctx, state->callback, JS_UNDEFINED, 2, arguments);
  JS_FreeValue(ctx, arguments[0]);
  JS_FreeValue(ctx, arguments[1]);
  if (JS_IsException(result)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
  }
  JS_FreeValue(ctx, result);
  state->in_hook = false;
}

static JSValue native_set_promise_hook(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  promise_hook_state_t *state = hook_state_for(context);
  if (state == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_FreeValue(ctx, state->callback);
  if (argc >= 1 && JS_IsFunction(ctx, argv[0])) {
    state->callback = JS_DupValue(ctx, argv[0]);
    JS_SetPromiseHook(jsrt_context_runtime(context), promise_hook_dispatch,
                      state);
  } else {
    state->callback = JS_UNDEFINED;
    JS_SetPromiseHook(jsrt_context_runtime(context), NULL, NULL);
  }
  return JS_UNDEFINED;
}

static void promise_hook_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = hook_state_count; i > 0; i--) {
    if (hook_states[i - 1].context != context) {
      continue;
    }
    JS_FreeValue(jsrt_context_js(context), hook_states[i - 1].callback);
    hook_states[i - 1] = hook_states[--hook_state_count];
  }
}

int jsrt_async_hooks_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  jsrt_context_add_cleanup(context, promise_hook_cleanup, context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  JS_DefinePropertyValueStr(ctx, native, "setPromiseHook",
                            JS_NewCFunction(ctx, native_set_promise_hook,
                                            "setPromiseHook", 1),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_async_hooks_native", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);
  return jsrt_builtin_module_register(context, "node:async_hooks",
                                      jsrt_async_hooks_qbc,
                                      jsrt_async_hooks_qbc_size);
}
