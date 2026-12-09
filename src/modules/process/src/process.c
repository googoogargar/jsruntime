/*
 * node:process C side.
 *
 * Platform-specific primitives (Android/POSIX): cwd, env, pid, platform,
 * arch, monotonic clock, synchronous stdout/stderr writes, nextTick and
 * process exit. The JS module composes the Node.js-compatible `process`
 * object on top.
 */
#define _GNU_SOURCE
#include "process/module.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_process_qbc[];
extern const uint32_t jsrt_process_qbc_size;

#ifndef JSRT_RUNTIME_VERSION
#define JSRT_RUNTIME_VERSION "0.0.0"
#endif

extern char **environ;

typedef struct {
  jsrt_context_t *context;
  JSValue callback;
  JSValue args;
} next_tick_t;

static next_tick_t **ticks;
static size_t tick_count;
static size_t tick_cap;
static int64_t start_ns;

static void define_hidden_property(JSContext *ctx, JSValueConst object,
                                   const char *name, JSValue value) {
  (void)JS_DefinePropertyValueStr(
      ctx, object, name, value, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

static int64_t monotonic_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void remove_tick_at(size_t index) {
  free(ticks[index]);
  ticks[index] = ticks[--tick_count];
}

static void run_next_tick(void *arg) {
  next_tick_t *tick = arg;
  JSContext *ctx = jsrt_context_js(tick->context);
  int argc = 0;
  JSValue *argv = NULL;
  uint32_t length = 0;
  if (JS_IsArray(ctx, tick->args)) {
    JSValue length_value = JS_GetPropertyStr(ctx, tick->args, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    if (length > 64) {
      length = 64;
    }
    argv = calloc(length != 0 ? length : 1, sizeof(*argv));
    for (uint32_t i = 0; i < length; i++) {
      argv[i] = JS_GetPropertyUint32(ctx, tick->args, i);
    }
    argc = (int)length;
  }
  JSValue result = JS_Call(ctx, tick->callback, JS_UNDEFINED, argc, argv);
  if (JS_IsException(result)) {
    jsrt_context_dump_exception(tick->context);
  }
  JS_FreeValue(ctx, result);
  if (argv != NULL) {
    for (int i = 0; i < argc; i++) {
      JS_FreeValue(ctx, argv[i]);
    }
    free(argv);
  }
  JS_FreeValue(ctx, tick->callback);
  JS_FreeValue(ctx, tick->args);
  for (size_t i = 0; i < tick_count; i++) {
    if (ticks[i] == tick) {
      remove_tick_at(i);
      return;
    }
  }
}

static JSValue native_next_tick(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context == NULL || argc < 1 || !JS_IsFunction(ctx, argv[0])) {
    return JS_ThrowTypeError(ctx, "nextTick requires a callback function");
  }
  if (tick_count == tick_cap) {
    size_t cap = tick_cap != 0 ? tick_cap * 2 : 8;
    next_tick_t **grown = realloc(ticks, cap * sizeof(*grown));
    if (grown == NULL) {
      return JS_ThrowOutOfMemory(ctx);
    }
    ticks = grown;
    tick_cap = cap;
  }
  next_tick_t *tick = calloc(1, sizeof(*tick));
  if (tick == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  tick->context = context;
  tick->callback = JS_DupValue(ctx, argv[0]);
  tick->args = argc >= 2 && JS_IsArray(ctx, argv[1]) ? JS_DupValue(ctx, argv[1])
                                                     : JS_NewArray(ctx);
  if (jsrt_loop_next_tick(jsrt_context_loop(context), run_next_tick, tick) !=
      JSRT_OK) {
    JS_FreeValue(ctx, tick->callback);
    JS_FreeValue(ctx, tick->args);
    free(tick);
    return JS_ThrowOutOfMemory(ctx);
  }
  ticks[tick_count++] = tick;
  return JS_UNDEFINED;
}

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

static JSValue native_env(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  JSValue env = JS_NewObject(ctx);
  if (JS_IsException(env)) {
    return env;
  }
  if (environ != NULL) {
    for (char **entry = environ; *entry != NULL; entry++) {
      const char *equals = strchr(*entry, '=');
      if (equals == NULL || equals == *entry) {
        continue;
      }
      char *name = strndup(*entry, (size_t)(equals - *entry));
      if (name == NULL) {
        continue;
      }
      JS_SetPropertyStr(ctx, env, name, JS_NewString(ctx, equals + 1));
      free(name);
    }
  }
  return env;
}

static JSValue native_platform(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
#if defined(__ANDROID__)
  return JS_NewString(ctx, "android");
#else
  return JS_NewString(ctx, "linux");
#endif
}

static JSValue native_arch(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
#if defined(__aarch64__)
  return JS_NewString(ctx, "arm64");
#elif defined(__arm__)
  return JS_NewString(ctx, "arm");
#elif defined(__x86_64__)
  return JS_NewString(ctx, "x64");
#elif defined(__i386__)
  return JS_NewString(ctx, "ia32");
#else
  return JS_NewString(ctx, "unknown");
#endif
}

static JSValue native_pid(JSContext *ctx, JSValueConst this_val, int argc,
                          JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewInt32(ctx, (int)getpid());
}

static JSValue native_version(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewString(ctx, JSRT_RUNTIME_VERSION);
}

static JSValue native_hrtime_ns(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  if (start_ns == 0) {
    start_ns = monotonic_ns();
  }
  return JS_NewBigInt64(ctx, monotonic_ns() - start_ns);
}

static JSValue native_uptime_ms(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  if (start_ns == 0) {
    start_ns = monotonic_ns();
  }
  double elapsed_ms = (double)(monotonic_ns() - start_ns) / 1000000.0;
  return JS_NewFloat64(ctx, elapsed_ms);
}

/* process.stdout/stderr write synchronously (specification). */
static JSValue native_write_sync(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_FALSE;
  }
  int32_t fd = 1;
  if (JS_ToInt32(ctx, &fd, argv[0]) < 0) {
    return JS_EXCEPTION;
  }
  size_t length = 0;
  const char *text = JS_ToCStringLen(ctx, &length, argv[1]);
  if (text == NULL) {
    return JS_EXCEPTION;
  }
  size_t written = 0;
  while (written < length) {
    ssize_t n = write(fd, text + written, length - written);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    written += (size_t)n;
  }
  JS_FreeCString(ctx, text);
  return JS_NewInt32(ctx, (int)written);
}

static JSValue native_exit(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context == NULL) {
    return JS_UNDEFINED;
  }
  int32_t code = 0;
  if (argc >= 1) {
    if (JS_ToInt32(ctx, &code, argv[0]) < 0) {
      return JS_EXCEPTION;
    }
  }
  jsrt_context_request_exit(context, code);
  return JS_UNDEFINED;
}

static void process_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  JSContext *ctx = jsrt_context_js(context);
  for (size_t i = tick_count; i > 0; i--) {
    next_tick_t *tick = ticks[i - 1];
    if (tick->context != context) {
      continue;
    }
    JS_FreeValue(ctx, tick->callback);
    JS_FreeValue(ctx, tick->args);
    remove_tick_at(i - 1);
  }
}

int jsrt_process_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  define_hidden_property(ctx, native, "cwd",
                         JS_NewCFunction(ctx, native_cwd, "cwd", 0));
  define_hidden_property(ctx, native, "env",
                         JS_NewCFunction(ctx, native_env, "env", 0));
  define_hidden_property(ctx, native, "platform",
                         JS_NewCFunction(ctx, native_platform, "platform", 0));
  define_hidden_property(ctx, native, "arch",
                         JS_NewCFunction(ctx, native_arch, "arch", 0));
  define_hidden_property(ctx, native, "pid",
                         JS_NewCFunction(ctx, native_pid, "pid", 0));
  define_hidden_property(ctx, native, "version",
                         JS_NewCFunction(ctx, native_version, "version", 0));
  define_hidden_property(ctx, native, "hrtimeNs",
                         JS_NewCFunction(ctx, native_hrtime_ns, "hrtimeNs", 0));
  define_hidden_property(ctx, native, "uptimeMs",
                         JS_NewCFunction(ctx, native_uptime_ms, "uptimeMs", 0));
  define_hidden_property(
      ctx, native, "writeSync",
      JS_NewCFunction(ctx, native_write_sync, "writeSync", 2));
  define_hidden_property(ctx, native, "nextTick",
                         JS_NewCFunction(ctx, native_next_tick, "nextTick", 2));
  define_hidden_property(ctx, native, "exit",
                         JS_NewCFunction(ctx, native_exit, "exit", 1));
  define_hidden_property(ctx, native, "versionString",
                         JS_NewString(ctx, JSRT_RUNTIME_VERSION));
  define_hidden_property(ctx, global, "__jsrt_process", native);
  JS_FreeValue(ctx, global);

  jsrt_context_add_cleanup(context, process_cleanup, context);
  return jsrt_builtin_module_register(context, "node:process",
                                      jsrt_process_qbc,
                                      jsrt_process_qbc_size);
}
