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
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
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

static JSValue native_umask(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc >= 1) {
    int32_t mask = 0;
    JS_ToInt32(ctx, &mask, argv[0]);
    mode_t previous = umask((mode_t)mask);
    return JS_NewInt32(ctx, (int32_t)previous);
  }
  mode_t current = umask(0);
  umask(current);
  return JS_NewInt32(ctx, (int32_t)current);
}

static JSValue native_chdir(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "chdir requires a path");
  }
  const char *path = JS_ToCString(ctx, argv[0]);
  if (path == NULL) {
    return JS_EXCEPTION;
  }
  int result = chdir(path);
  if (result != 0) {
    int error = errno;
    JS_FreeCString(ctx, path);
    return JS_ThrowInternalError(ctx, "chdir failed: %s", strerror(error));
  }
  JS_FreeCString(ctx, path);
  return JS_UNDEFINED;
}

static JSValue native_getuid(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewInt32(ctx, (int32_t)getuid());
}

static JSValue native_geteuid(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewInt32(ctx, (int32_t)geteuid());
}

static JSValue native_getgid(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewInt32(ctx, (int32_t)getgid());
}

static JSValue native_getegid(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewInt32(ctx, (int32_t)getegid());
}

static JSValue native_available_memory(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  FILE *file = fopen("/proc/meminfo", "r");
  if (file == NULL) {
    return JS_NewFloat64(ctx, 0);
  }
  char line[256];
  double available = 0;
  while (fgets(line, sizeof(line), file) != NULL) {
    if (strncmp(line, "MemAvailable:", 13) == 0) {
      available = strtod(line + 13, NULL) * 1024.0;
      break;
    }
  }
  fclose(file);
  return JS_NewFloat64(ctx, available);
}

static JSValue native_constrained_memory(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  /* No cgroup limit is applied on this runtime. */
  return JS_NewFloat64(ctx, 0);
}

static JSValue native_memory_usage(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  uint64_t rss = 0;
  FILE *statm = fopen("/proc/self/statm", "r");
  if (statm != NULL) {
    unsigned long total_pages = 0;
    unsigned long resident_pages = 0;
    if (fscanf(statm, "%lu %lu", &total_pages, &resident_pages) == 2) {
      long page_size = sysconf(_SC_PAGESIZE);
      if (page_size > 0) {
        rss = (uint64_t)resident_pages * (uint64_t)page_size;
      }
    }
    fclose(statm);
  }
  JSMemoryUsage usage;
  memset(&usage, 0, sizeof(usage));
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (context != NULL) {
    JS_ComputeMemoryUsage(jsrt_context_runtime(context), &usage);
  }
  JSValue result = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, result, "rss", JS_NewFloat64(ctx, (double)rss));
  JS_SetPropertyStr(ctx, result, "heapTotal",
                    JS_NewFloat64(ctx, (double)usage.malloc_size));
  JS_SetPropertyStr(ctx, result, "heapUsed",
                    JS_NewFloat64(ctx, (double)usage.memory_used_size));
  JS_SetPropertyStr(ctx, result, "external", JS_NewFloat64(ctx, 0));
  JS_SetPropertyStr(ctx, result, "arrayBuffers",
                    JS_NewFloat64(ctx, (double)usage.binary_object_size));
  return result;
}

static JSValue native_cpu_usage(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  struct rusage usage;
  memset(&usage, 0, sizeof(usage));
  getrusage(RUSAGE_SELF, &usage);
  JSValue result = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, result, "user",
                    JS_NewFloat64(ctx,
                        (double)usage.ru_utime.tv_sec * 1000000.0 +
                        (double)usage.ru_utime.tv_usec));
  JS_SetPropertyStr(ctx, result, "system",
                    JS_NewFloat64(ctx,
                        (double)usage.ru_stime.tv_sec * 1000000.0 +
                        (double)usage.ru_stime.tv_usec));
  return result;
}

static JSValue native_resource_usage(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  struct rusage usage;
  memset(&usage, 0, sizeof(usage));
  getrusage(RUSAGE_SELF, &usage);
  JSValue result = JS_NewObject(ctx);
#define SET_RUSAGE_FIELD(name, value) \
  JS_SetPropertyStr(ctx, result, name, JS_NewInt64(ctx, (int64_t)(value)))
  SET_RUSAGE_FIELD("maxRSS", usage.ru_maxrss);
  SET_RUSAGE_FIELD("sharedMemorySize", usage.ru_ixrss);
  SET_RUSAGE_FIELD("unsharedDataSize", usage.ru_idrss);
  SET_RUSAGE_FIELD("unsharedStackSize", usage.ru_isrss);
  SET_RUSAGE_FIELD("minorPageFault", usage.ru_minflt);
  SET_RUSAGE_FIELD("majorPageFault", usage.ru_majflt);
  SET_RUSAGE_FIELD("swappedOut", usage.ru_nswap);
  SET_RUSAGE_FIELD("fsRead", usage.ru_inblock);
  SET_RUSAGE_FIELD("fsWrite", usage.ru_oublock);
  SET_RUSAGE_FIELD("ipcSent", usage.ru_msgsnd);
  SET_RUSAGE_FIELD("ipcReceived", usage.ru_msgrcv);
  SET_RUSAGE_FIELD("signalsCount", usage.ru_nsignals);
  SET_RUSAGE_FIELD("voluntaryContextSwitches", usage.ru_nvcsw);
  SET_RUSAGE_FIELD("involuntaryContextSwitches", usage.ru_nivcsw);
#undef SET_RUSAGE_FIELD
  return result;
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

static JSValue native_ppid(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewInt32(ctx, (int)getppid());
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


/* ------------------------------------------------------------------------- */
/* stdin (epoll) and signals (self-pipe)                                     */
/* ------------------------------------------------------------------------- */

static JSValue stdin_callback;
static jsrt_context_t *stdin_context;
static bool stdin_watching;

static void stdin_event(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  (void)events;
  (void)arg;
  unsigned char buffer[65536];
  for (;;) {
    if (!stdin_watching) {
      return;
    }
    ssize_t bytes = read(fd, buffer, sizeof(buffer));
    if (bytes < 0) {
      if (errno == EINTR) {
        continue;
      }
      return;
    }
    JSContext *ctx = jsrt_context_js(stdin_context);
    JSValue argument;
    if (bytes == 0) {
      argument = JS_NULL;
    } else {
      argument = JS_NewArrayBufferCopy(ctx, buffer, (size_t)bytes);
    }
    JSValue callback = JS_DupValue(ctx, stdin_callback);
    JSValue result = JS_Call(ctx, callback, JS_UNDEFINED, 1, &argument);
    JS_FreeValue(ctx, callback);
    JS_FreeValue(ctx, argument);
    if (JS_IsException(result)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JS_FreeValue(ctx, result);
    if (bytes == 0 || (size_t)bytes < sizeof(buffer)) {
      return;
    }
  }
}

static JSValue native_stdin_start(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 1 || !JS_IsFunction(ctx, argv[0])) {
    return JS_ThrowTypeError(ctx, "stdinStart requires a callback");
  }
  jsrt_context_t *context = jsrt_context_owner(ctx);
  if (stdin_watching) {
    return JS_UNDEFINED;
  }
  int flags = fcntl(0, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(0, F_SETFL, flags | O_NONBLOCK);
  }
  stdin_context = context;
  stdin_callback = JS_DupValue(ctx, argv[0]);
  if (jsrt_loop_add_fd(jsrt_context_loop(context), 0, JSRT_IO_READ, stdin_event,
                       NULL) != JSRT_OK) {
    JS_FreeValue(ctx, stdin_callback);
    stdin_callback = JS_UNDEFINED;
    return JS_ThrowInternalError(ctx, "unable to watch stdin with epoll");
  }
  stdin_watching = true;
  return JS_UNDEFINED;
}

static JSValue native_stdin_stop(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  if (stdin_watching) {
    jsrt_loop_remove_fd(jsrt_context_loop(stdin_context), 0);
    stdin_watching = false;
    JS_FreeValue(ctx, stdin_callback);
    stdin_callback = JS_UNDEFINED;
  }
  return JS_UNDEFINED;
}

static JSValue native_is_tty(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  return JS_NewBool(ctx, isatty(0) == 1);
}

static int signal_pipe[2] = {-1, -1};
static JSValue signal_callback;
static jsrt_context_t *signal_context;
static bool signals_watching;

static void signal_handler(int signum) {
  unsigned char byte = (unsigned char)signum;
  ssize_t ignored = write(signal_pipe[1], &byte, 1);
  (void)ignored;
}

static void signal_event(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  (void)events;
  (void)arg;
  unsigned char buffer[128];
  for (;;) {
    ssize_t bytes = read(fd, buffer, sizeof(buffer));
    if (bytes <= 0) {
      return;
    }
    JSContext *ctx = jsrt_context_js(signal_context);
    for (ssize_t i = 0; i < bytes; i++) {
      if (!signals_watching) {
        return;
      }
      JSValue callback = JS_DupValue(ctx, signal_callback);
      JSValue argument = JS_NewInt32(ctx, buffer[i]);
      JSValue result = JS_Call(ctx, callback, JS_UNDEFINED, 1, &argument);
      JS_FreeValue(ctx, callback);
      JS_FreeValue(ctx, argument);
      if (JS_IsException(result)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
      }
      JS_FreeValue(ctx, result);
    }
  }
}

static JSValue native_signals_start(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1 || !JS_IsFunction(ctx, argv[0])) {
    return JS_ThrowTypeError(ctx, "signalsStart requires a callback");
  }
  if (signals_watching) {
    return JS_UNDEFINED;
  }
  if (pipe(signal_pipe) != 0) {
    return JS_ThrowInternalError(ctx, "unable to create the signal pipe");
  }
  for (int i = 0; i < 2; i++) {
    int flags = fcntl(signal_pipe[i], F_GETFL, 0);
    if (flags >= 0) {
      fcntl(signal_pipe[i], F_SETFL, flags | O_NONBLOCK);
    }
    fcntl(signal_pipe[i], F_SETFD, FD_CLOEXEC);
  }
  struct sigaction action;
  memset(&action, 0, sizeof(action));
  action.sa_handler = signal_handler;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESTART;
  const int signals[] = {SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGUSR1, SIGUSR2};
  for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
    sigaction(signals[i], &action, NULL);
  }
  signal_context = jsrt_context_owner(ctx);
  signal_callback = JS_DupValue(ctx, argv[0]);
  if (jsrt_loop_add_fd_ex(jsrt_context_loop(signal_context), signal_pipe[0],
                          JSRT_IO_READ, 0, signal_event, NULL) != JSRT_OK) {
    JS_FreeValue(ctx, signal_callback);
    signal_callback = JS_UNDEFINED;
    return JS_ThrowInternalError(ctx, "unable to watch signals with epoll");
  }
  signals_watching = true;
  return JS_UNDEFINED;
}

static JSValue native_kill(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  int32_t pid = 0;
  int32_t signal_number = SIGTERM;
  if (argc >= 1) {
    JS_ToInt32(ctx, &pid, argv[0]);
  }
  if (argc >= 2) {
    JS_ToInt32(ctx, &signal_number, argv[1]);
  }
  if (kill((pid_t)pid, signal_number) != 0) {
    return JS_ThrowInternalError(ctx, "unable to send the signal");
  }
  return JS_UNDEFINED;
}

static void process_io_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  if (stdin_watching && stdin_context == context) {
    jsrt_loop_remove_fd(jsrt_context_loop(context), 0);
    stdin_watching = false;
    JS_FreeValue(jsrt_context_js(context), stdin_callback);
    stdin_callback = JS_UNDEFINED;
  }
  if (signals_watching && signal_context == context) {
    jsrt_loop_remove_fd(jsrt_context_loop(context), signal_pipe[0]);
    for (size_t i = 0; i < 2; i++) {
      if (signal_pipe[i] >= 0) {
        close(signal_pipe[i]);
        signal_pipe[i] = -1;
      }
    }
    signals_watching = false;
    JS_FreeValue(jsrt_context_js(context), signal_callback);
    signal_callback = JS_UNDEFINED;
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
  define_hidden_property(ctx, native, "ppid",
                         JS_NewCFunction(ctx, native_ppid, "ppid", 0));
  define_hidden_property(ctx, native, "version",
                         JS_NewCFunction(ctx, native_version, "version", 0));
  define_hidden_property(ctx, native, "hrtimeNs",
                         JS_NewCFunction(ctx, native_hrtime_ns, "hrtimeNs", 0));
  define_hidden_property(ctx, native, "uptimeMs",
                         JS_NewCFunction(ctx, native_uptime_ms, "uptimeMs", 0));
  define_hidden_property(ctx, native, "chdir",
                         JS_NewCFunction(ctx, native_chdir, "chdir", 1));
  define_hidden_property(ctx, native, "umask",
                         JS_NewCFunction(ctx, native_umask, "umask", 1));
  define_hidden_property(ctx, native, "getuid",
                         JS_NewCFunction(ctx, native_getuid, "getuid", 0));
  define_hidden_property(ctx, native, "geteuid",
                         JS_NewCFunction(ctx, native_geteuid, "geteuid", 0));
  define_hidden_property(ctx, native, "getgid",
                         JS_NewCFunction(ctx, native_getgid, "getgid", 0));
  define_hidden_property(ctx, native, "getegid",
                         JS_NewCFunction(ctx, native_getegid, "getegid", 0));
  define_hidden_property(ctx, native, "availableMemory",
                         JS_NewCFunction(ctx, native_available_memory, "availableMemory", 0));
  define_hidden_property(ctx, native, "constrainedMemory",
                         JS_NewCFunction(ctx, native_constrained_memory, "constrainedMemory", 0));
  define_hidden_property(ctx, native, "memoryUsage",
                         JS_NewCFunction(ctx, native_memory_usage, "memoryUsage", 0));
  define_hidden_property(ctx, native, "cpuUsage",
                         JS_NewCFunction(ctx, native_cpu_usage, "cpuUsage", 0));
  define_hidden_property(ctx, native, "resourceUsage",
                         JS_NewCFunction(ctx, native_resource_usage, "resourceUsage", 0));
  define_hidden_property(
      ctx, native, "writeSync",
      JS_NewCFunction(ctx, native_write_sync, "writeSync", 2));
  define_hidden_property(ctx, native, "nextTick",
                         JS_NewCFunction(ctx, native_next_tick, "nextTick", 2));
  define_hidden_property(ctx, native, "exit",
                         JS_NewCFunction(ctx, native_exit, "exit", 1));
  define_hidden_property(ctx, native, "stdinStart",
                         JS_NewCFunction(ctx, native_stdin_start, "stdinStart", 1));
  define_hidden_property(ctx, native, "stdinStop",
                         JS_NewCFunction(ctx, native_stdin_stop, "stdinStop", 0));
  define_hidden_property(ctx, native, "isTTY",
                         JS_NewCFunction(ctx, native_is_tty, "isTTY", 0));
  define_hidden_property(ctx, native, "signalsStart",
                         JS_NewCFunction(ctx, native_signals_start, "signalsStart", 1));
  define_hidden_property(ctx, native, "kill",
                         JS_NewCFunction(ctx, native_kill, "kill", 2));
  jsrt_context_add_cleanup(context, process_io_cleanup, context);
  define_hidden_property(ctx, native, "versionString",
                         JS_NewString(ctx, JSRT_RUNTIME_VERSION));
  define_hidden_property(ctx, global, "__jsrt_process", native);
  JS_FreeValue(ctx, global);

  jsrt_context_add_cleanup(context, process_io_cleanup, context);
  return jsrt_builtin_module_register(context, "node:process",
                                      jsrt_process_qbc,
                                      jsrt_process_qbc_size);
}
