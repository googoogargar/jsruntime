/*
 * node:os C side: POSIX/Android platform primitives.
 */
#define _GNU_SOURCE
#include "os/module.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "quickjs.h"

extern const uint8_t jsrt_os_qbc[];
extern const uint32_t jsrt_os_qbc_size;

static void define_hidden(JSContext *ctx, JSValueConst object, const char *name,
                          JSValue value) {
  (void)JS_DefinePropertyValueStr(
      ctx, object, name, value, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

/* ------------------------------------------------------------------------- */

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

/* 0 sysname, 1 release, 2 version, 3 machine, 4 nodename */
static JSValue native_uname(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  int32_t field = 0;
  if (argc >= 1 && JS_ToInt32(ctx, &field, argv[0]) < 0) {
    return JS_EXCEPTION;
  }
  struct utsname info;
  if (uname(&info) != 0) {
    return JS_NewString(ctx, "");
  }
  switch (field) {
    case 0:
      return JS_NewString(ctx, info.sysname);
    case 1:
      return JS_NewString(ctx, info.release);
    case 2:
      return JS_NewString(ctx, info.version);
    case 3:
      return JS_NewString(ctx, info.machine);
    case 4:
      return JS_NewString(ctx, info.nodename);
    default:
      return JS_NewString(ctx, "");
  }
}

static JSValue native_hostname(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  char buffer[256];
  if (gethostname(buffer, sizeof(buffer)) != 0) {
    return JS_NewString(ctx, "");
  }
  buffer[sizeof(buffer) - 1] = '\0';
  return JS_NewString(ctx, buffer);
}

static JSValue native_get_priority(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  int32_t pid = 0;
  if (argc >= 1) {
    JS_ToInt32(ctx, &pid, argv[0]);
  }
  errno = 0;
  int priority = getpriority(PRIO_PROCESS, (id_t)pid);
  if (priority == -1 && errno != 0) {
    return JS_ThrowInternalError(ctx, "getpriority failed");
  }
  return JS_NewInt32(ctx, priority);
}

static JSValue native_set_priority(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  int32_t priority = 0;
  int32_t pid = 0;
  if (argc >= 1) {
    JS_ToInt32(ctx, &priority, argv[0]);
  }
  if (argc >= 2) {
    JS_ToInt32(ctx, &pid, argv[1]);
  }
  if (setpriority(PRIO_PROCESS, (id_t)pid, priority) != 0) {
    return JS_ThrowInternalError(ctx, "setpriority failed");
  }
  return JS_UNDEFINED;
}

static JSValue native_homedir(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  const char *home = getenv("HOME");
  if (home == NULL || home[0] == '\0') {
    struct passwd *entry = getpwuid(getuid());
    if (entry != NULL && entry->pw_dir != NULL) {
      home = entry->pw_dir;
    }
  }
  return JS_NewString(ctx, home != NULL ? home : "/");
}

static JSValue native_tmpdir(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  const char *tmp = getenv("TMPDIR");
  if (tmp != NULL && tmp[0] != '\0') {
    return JS_NewString(ctx, tmp);
  }
#if defined(__ANDROID__)
  struct stat info;
  if (stat("/data/local/tmp", &info) == 0 && S_ISDIR(info.st_mode)) {
    return JS_NewString(ctx, "/data/local/tmp");
  }
#endif
  return JS_NewString(ctx, "/tmp");
}

static JSValue native_totalmem(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  struct sysinfo info;
  if (sysinfo(&info) != 0) {
    return JS_NewFloat64(ctx, 0);
  }
  return JS_NewFloat64(ctx, (double)info.totalram * (double)info.mem_unit);
}

static JSValue native_freemem(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  struct sysinfo info;
  if (sysinfo(&info) != 0) {
    return JS_NewFloat64(ctx, 0);
  }
  return JS_NewFloat64(ctx, (double)info.freeram * (double)info.mem_unit);
}

static JSValue native_uptime(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  struct sysinfo info;
  if (sysinfo(&info) != 0) {
    return JS_NewFloat64(ctx, 0);
  }
  return JS_NewFloat64(ctx, (double)info.uptime);
}

static JSValue native_loadavg(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  /* getloadavg() is not portable to Android's bionic libc; sysinfo() exposes
   * the same three load averages in 16.16 fixed point. */
  struct sysinfo info;
  JSValue array = JS_NewArray(ctx);
  if (sysinfo(&info) != 0) {
    return array;
  }
  for (int i = 0; i < 3; i++) {
    double value = (double)info.loads[i] / 65536.0;
    JS_SetPropertyUint32(ctx, array, (uint32_t)i, JS_NewFloat64(ctx, value));
  }
  return array;
}

static char *read_cpu_model(void) {
  FILE *file = fopen("/proc/cpuinfo", "rb");
  if (file == NULL) {
    return NULL;
  }
  char line[512];
  char *model = NULL;
  while (fgets(line, sizeof(line), file) != NULL) {
    const char *keys[] = {"model name", "Hardware", "Processor", "cpu model"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
      size_t key_length = strlen(keys[i]);
      if (strncmp(line, keys[i], key_length) == 0) {
        char *colon = strchr(line, ':');
        if (colon != NULL) {
          colon++;
          while (*colon == ' ' || *colon == '\t') {
            colon++;
          }
          size_t length = strcspn(colon, "\r\n");
          model = strndup(colon, length);
        }
      }
    }
    if (model != NULL) {
      break;
    }
  }
  fclose(file);
  return model;
}

static JSValue native_cpus(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  long count = sysconf(_SC_NPROCESSORS_ONLN);
  if (count < 1) {
    count = 1;
  }
  char *model = read_cpu_model();
  JSValue array = JS_NewArray(ctx);
  for (long i = 0; i < count; i++) {
    JSValue entry = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, entry, "model",
                      JS_NewString(ctx, model != NULL ? model : "unknown"));
    JS_SetPropertyStr(ctx, entry, "speed", JS_NewInt32(ctx, 0));
    JSValue times = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, times, "user", JS_NewInt32(ctx, 0));
    JS_SetPropertyStr(ctx, times, "nice", JS_NewInt32(ctx, 0));
    JS_SetPropertyStr(ctx, times, "sys", JS_NewInt32(ctx, 0));
    JS_SetPropertyStr(ctx, times, "idle", JS_NewInt32(ctx, 0));
    JS_SetPropertyStr(ctx, times, "irq", JS_NewInt32(ctx, 0));
    JS_SetPropertyStr(ctx, entry, "times", times);
    JS_SetPropertyUint32(ctx, array, (uint32_t)i, entry);
  }
  free(model);
  return array;
}

static JSValue native_available_parallelism(JSContext *ctx, JSValueConst this_val,
                                            int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  long count = sysconf(_SC_NPROCESSORS_ONLN);
  return JS_NewInt32(ctx, count > 0 ? (int)count : 1);
}

static JSValue native_endianness(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  union {
    uint32_t value;
    uint8_t bytes[4];
  } probe;
  probe.value = 1;
  return JS_NewString(ctx, probe.bytes[0] == 1 ? "LE" : "BE");
}

static JSValue native_user_info(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  struct passwd *entry = getpwuid(getuid());
  JSValue info = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, info, "uid", JS_NewInt32(ctx, (int)getuid()));
  JS_SetPropertyStr(ctx, info, "gid", JS_NewInt32(ctx, (int)getgid()));
  JS_SetPropertyStr(
      ctx, info, "username",
      JS_NewString(ctx, entry != NULL && entry->pw_name != NULL ? entry->pw_name
                                                                : ""));
  JS_SetPropertyStr(
      ctx, info, "homedir",
      JS_NewString(ctx, entry != NULL && entry->pw_dir != NULL ? entry->pw_dir
                                                               : "/"));
  const char *shell = getenv("SHELL");
  JS_SetPropertyStr(ctx, info, "shell",
                    JS_NewString(ctx, shell != NULL ? shell : "/bin/sh"));
  return info;
}

static JSValue native_network_interfaces(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  JSValue result = JS_NewObject(ctx);
  struct ifaddrs *interfaces = NULL;
  if (getifaddrs(&interfaces) != 0) {
    return result;
  }
  char buffer[INET6_ADDRSTRLEN];
  for (struct ifaddrs *entry = interfaces; entry != NULL; entry = entry->ifa_next) {
    if (entry->ifa_addr == NULL) {
      continue;
    }
    int family = entry->ifa_addr->sa_family;
    const char *kind = NULL;
    void *address = NULL;
    void *netmask = NULL;
    if (family == AF_INET) {
      kind = "IPv4";
      address = &((struct sockaddr_in *)entry->ifa_addr)->sin_addr;
      netmask = entry->ifa_netmask != NULL
                    ? &((struct sockaddr_in *)entry->ifa_netmask)->sin_addr
                    : NULL;
    } else if (family == AF_INET6) {
      kind = "IPv6";
      address = &((struct sockaddr_in6 *)entry->ifa_addr)->sin6_addr;
      netmask = entry->ifa_netmask != NULL
                    ? &((struct sockaddr_in6 *)entry->ifa_netmask)->sin6_addr
                    : NULL;
    } else {
      continue;
    }
    if (inet_ntop(family, address, buffer, sizeof(buffer)) == NULL) {
      continue;
    }
    JSValue interface_value = JS_GetPropertyStr(ctx, result, entry->ifa_name);
    if (!JS_IsArray(ctx, interface_value)) {
      JS_FreeValue(ctx, interface_value);
      interface_value = JS_NewArray(ctx);
      JS_SetPropertyStr(ctx, result, entry->ifa_name,
                        JS_DupValue(ctx, interface_value));
    }
    JSValue item = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, item, "address", JS_NewString(ctx, buffer));
    JS_SetPropertyStr(ctx, item, "family", JS_NewString(ctx, kind));
    if (netmask != NULL && inet_ntop(family, netmask, buffer, sizeof(buffer)) != NULL) {
      JS_SetPropertyStr(ctx, item, "netmask", JS_NewString(ctx, buffer));
    } else {
      JS_SetPropertyStr(ctx, item, "netmask", JS_NewString(ctx, ""));
    }
    char mac[20];
    snprintf(mac, sizeof(mac), "00:00:00:00:00:00");
    JS_SetPropertyStr(ctx, item, "mac", JS_NewString(ctx, mac));
    JS_SetPropertyStr(ctx, item, "internal",
                      JS_NewBool(ctx, (entry->ifa_flags & IFF_LOOPBACK) != 0));
    JS_SetPropertyStr(ctx, item, "cidr", JS_NULL);
    if (family == AF_INET6) {
      JS_SetPropertyStr(ctx, item,
                        "scopeid",
                        JS_NewFloat64(
                            ctx, ((struct sockaddr_in6 *)entry->ifa_addr)->sin6_scope_id));
    }
    uint32_t length = 0;
    JSValue length_value = JS_GetPropertyStr(ctx, interface_value, "length");
    JS_ToUint32(ctx, &length, length_value);
    JS_FreeValue(ctx, length_value);
    JS_SetPropertyUint32(ctx, interface_value, length, item);
    JS_FreeValue(ctx, interface_value);
  }
  freeifaddrs(interfaces);
  return result;
}

static JSValue native_signals(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  JSValue signals = JS_NewObject(ctx);
#define ADD_SIGNAL(name) \
  JS_SetPropertyStr(ctx, signals, #name, JS_NewInt32(ctx, name))
  ADD_SIGNAL(SIGHUP);
  ADD_SIGNAL(SIGINT);
  ADD_SIGNAL(SIGQUIT);
  ADD_SIGNAL(SIGILL);
  ADD_SIGNAL(SIGTRAP);
  ADD_SIGNAL(SIGABRT);
  ADD_SIGNAL(SIGBUS);
  ADD_SIGNAL(SIGFPE);
  ADD_SIGNAL(SIGKILL);
  ADD_SIGNAL(SIGUSR1);
  ADD_SIGNAL(SIGSEGV);
  ADD_SIGNAL(SIGUSR2);
  ADD_SIGNAL(SIGPIPE);
  ADD_SIGNAL(SIGALRM);
  ADD_SIGNAL(SIGTERM);
  ADD_SIGNAL(SIGCHLD);
  ADD_SIGNAL(SIGCONT);
  ADD_SIGNAL(SIGSTOP);
  ADD_SIGNAL(SIGTSTP);
  ADD_SIGNAL(SIGTTIN);
  ADD_SIGNAL(SIGTTOU);
  ADD_SIGNAL(SIGURG);
  ADD_SIGNAL(SIGXCPU);
  ADD_SIGNAL(SIGXFSZ);
  ADD_SIGNAL(SIGVTALRM);
  ADD_SIGNAL(SIGPROF);
  ADD_SIGNAL(SIGWINCH);
  ADD_SIGNAL(SIGIO);
  ADD_SIGNAL(SIGPWR);
  ADD_SIGNAL(SIGSYS);
#undef ADD_SIGNAL
  return signals;
}

int jsrt_os_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  define_hidden(ctx, native, "platform",
                JS_NewCFunction(ctx, native_platform, "platform", 0));
  define_hidden(ctx, native, "arch",
                JS_NewCFunction(ctx, native_arch, "arch", 0));
  define_hidden(ctx, native, "uname",
                JS_NewCFunction(ctx, native_uname, "uname", 1));
  define_hidden(ctx, native, "hostname",
                JS_NewCFunction(ctx, native_hostname, "hostname", 0));
  define_hidden(ctx, native, "getPriority",
                JS_NewCFunction(ctx, native_get_priority, "getPriority", 1));
  define_hidden(ctx, native, "setPriority",
                JS_NewCFunction(ctx, native_set_priority, "setPriority", 2));
  define_hidden(ctx, native, "homedir",
                JS_NewCFunction(ctx, native_homedir, "homedir", 0));
  define_hidden(ctx, native, "tmpdir",
                JS_NewCFunction(ctx, native_tmpdir, "tmpdir", 0));
  define_hidden(ctx, native, "totalmem",
                JS_NewCFunction(ctx, native_totalmem, "totalmem", 0));
  define_hidden(ctx, native, "freemem",
                JS_NewCFunction(ctx, native_freemem, "freemem", 0));
  define_hidden(ctx, native, "uptime",
                JS_NewCFunction(ctx, native_uptime, "uptime", 0));
  define_hidden(ctx, native, "loadavg",
                JS_NewCFunction(ctx, native_loadavg, "loadavg", 0));
  define_hidden(ctx, native, "cpus",
                JS_NewCFunction(ctx, native_cpus, "cpus", 0));
  define_hidden(
      ctx, native, "availableParallelism",
      JS_NewCFunction(ctx, native_available_parallelism, "availableParallelism", 0));
  define_hidden(ctx, native, "endianness",
                JS_NewCFunction(ctx, native_endianness, "endianness", 0));
  define_hidden(ctx, native, "userInfo",
                JS_NewCFunction(ctx, native_user_info, "userInfo", 0));
  define_hidden(
      ctx, native, "networkInterfaces",
      JS_NewCFunction(ctx, native_network_interfaces, "networkInterfaces", 0));
  define_hidden(ctx, native, "signals",
                JS_NewCFunction(ctx, native_signals, "signals", 0));
  define_hidden(ctx, global, "__jsrt_os", native);
  JS_FreeValue(ctx, global);

  return jsrt_builtin_module_register(context, "node:os", jsrt_os_qbc,
                                      jsrt_os_qbc_size);
}
