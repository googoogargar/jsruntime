/*
 * node:dns C side.
 *
 * POSIX resolver implementation: getaddrinfo (lookup, resolve4/6 approximation)
 * and getnameinfo (lookupService, reverse). Asynchronous work is submitted to
 * the runtime's general 2-thread pool; completion runs on the loop thread and
 * settles a promise. Codes follow Node.js (ENOTFOUND, EAI_AGAIN, ...).
 */
#define _GNU_SOURCE
#include "dns/module.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_dns_qbc[];
extern const uint32_t jsrt_dns_qbc_size;

typedef enum {
  kOpLookup,
  kOpLookupService,
  kOpReverse,
} dns_op_t;

typedef struct {
  jsrt_context_t *context;
  JSValue resolve;
  JSValue reject;
  dns_op_t op;
  char *hostname;
  int family;
  int flags;
  int port;
  struct addrinfo *results;
  int gai_error;
  char *host;
  char *service;
  char **names;
  size_t name_count;
} dns_task_t;

static const char *gai_code(int gai) {
  switch (gai) {
    case EAI_NONAME:
      return "ENOTFOUND";
    case EAI_AGAIN:
      return "EAI_AGAIN";
    case EAI_FAIL:
      return "EAI_FAIL";
    case EAI_MEMORY:
      return "ENOMEM";
    case EAI_FAMILY:
      return "EAI_FAMILY";
    case EAI_SERVICE:
      return "EAI_SERVICE";
    case EAI_SYSTEM:
      return strerror(errno);
    default:
      return "EAI_FAIL";
  }
}

static JSValue create_gai_error(JSContext *ctx, dns_task_t *task) {
  const char *code = gai_code(task->gai_error);
  char message[512];
  snprintf(message, sizeof(message), "getaddrinfo %s %s", code,
           task->hostname != NULL ? task->hostname : "");
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message", JS_NewString(ctx, message),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewString(ctx, code),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "errno",
                            JS_NewInt32(ctx, task->gai_error),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "syscall",
                            JS_NewString(ctx, "getaddrinfo"),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  if (task->hostname != NULL) {
    JS_DefinePropertyValueStr(ctx, error, "hostname",
                              JS_NewString(ctx, task->hostname),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  }
  return error;
}

/* ------------------------------------------------------------------------- */
/* Worker side                                                               */
/* ------------------------------------------------------------------------- */

static void dns_work(void *arg) {
  dns_task_t *task = arg;
  if (task->op == kOpLookup) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = task->family;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = task->flags;
    struct addrinfo *results = NULL;
    int rc = getaddrinfo(task->hostname, NULL, &hints, &results);
    if (rc != 0) {
      task->gai_error = rc;
      return;
    }
    task->results = results;
    return;
  }
  if (task->op == kOpReverse || task->op == kOpLookupService) {
    struct sockaddr_storage storage;
    memset(&storage, 0, sizeof(storage));
    socklen_t length = 0;
    if (strchr(task->hostname, ':') != NULL) {
      struct sockaddr_in6 *address = (struct sockaddr_in6 *)&storage;
      address->sin6_family = AF_INET6;
      address->sin6_port = htons((uint16_t)task->port);
      if (inet_pton(AF_INET6, task->hostname, &address->sin6_addr) != 1) {
        task->gai_error = EAI_NONAME;
        return;
      }
      length = sizeof(*address);
    } else {
      struct sockaddr_in *address = (struct sockaddr_in *)&storage;
      address->sin_family = AF_INET;
      address->sin_port = htons((uint16_t)task->port);
      if (inet_pton(AF_INET, task->hostname, &address->sin_addr) != 1) {
        task->gai_error = EAI_NONAME;
        return;
      }
      length = sizeof(*address);
    }
    char host[NI_MAXHOST];
    char service[NI_MAXSERV];
    int flags = task->op == kOpReverse ? NI_NAMEREQD : 0;
    int rc = getnameinfo((struct sockaddr *)&storage, length, host, sizeof(host),
                         service, sizeof(service), flags);
    if (rc != 0) {
      task->gai_error = rc;
      return;
    }
    task->host = strdup(host);
    task->service = strdup(service);
  }
}

/* ------------------------------------------------------------------------- */
/* Loop-side completion                                                      */
/* ------------------------------------------------------------------------- */

static JSValue build_result(JSContext *ctx, dns_task_t *task) {
  if (task->op == kOpLookup) {
    JSValue addresses = JS_NewArray(ctx);
    uint32_t index = 0;
    for (struct addrinfo *entry = task->results; entry != NULL;
         entry = entry->ai_next) {
      char buffer[INET6_ADDRSTRLEN];
      void *source = NULL;
      int family = 0;
      if (entry->ai_family == AF_INET) {
        source = &((struct sockaddr_in *)entry->ai_addr)->sin_addr;
        family = 4;
      } else if (entry->ai_family == AF_INET6) {
        source = &((struct sockaddr_in6 *)entry->ai_addr)->sin6_addr;
        family = 6;
      } else {
        continue;
      }
      if (inet_ntop(entry->ai_family, source, buffer, sizeof(buffer)) == NULL) {
        continue;
      }
      JSValue item = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, item, "address", JS_NewString(ctx, buffer));
      JS_SetPropertyStr(ctx, item, "family", JS_NewInt32(ctx, family));
      JS_SetPropertyUint32(ctx, addresses, index++, item);
    }
    return addresses;
  }
  if (task->op == kOpLookupService) {
    JSValue result = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, result, "hostname",
                      JS_NewString(ctx, task->host != NULL ? task->host : ""));
    JS_SetPropertyStr(ctx, result, "service",
                      JS_NewString(ctx, task->service != NULL ? task->service : ""));
    return result;
  }
  JSValue names = JS_NewArray(ctx);
  if (task->host != NULL) {
    JS_SetPropertyUint32(ctx, names, 0, JS_NewString(ctx, task->host));
  }
  return names;
}

static void free_task(JSContext *ctx, dns_task_t *task) {
  if (task->results != NULL) {
    freeaddrinfo(task->results);
  }
  free(task->hostname);
  free(task->host);
  free(task->service);
  if (task->names != NULL) {
    for (size_t i = 0; i < task->name_count; i++) {
      free(task->names[i]);
    }
    free(task->names);
  }
  free(task);
}

static void dns_after(void *arg, int status) {
  dns_task_t *task = arg;
  JSContext *ctx = jsrt_context_js(task->context);
  if (status != JSRT_THREADPOOL_OK) {
    task->gai_error = EAI_FAIL;
  }
  if (task->gai_error != 0) {
    JSValue error = create_gai_error(ctx, task);
    JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else {
    JSValue result = build_result(ctx, task);
    JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, resolved);
    JS_FreeValue(ctx, result);
  }
  JS_FreeValue(ctx, task->resolve);
  JS_FreeValue(ctx, task->reject);
  free_task(ctx, task);
}

static JSValue start_task(JSContext *ctx, dns_task_t *task) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free_task(ctx, task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  jsrt_threadpool_t *pool = jsrt_context_threadpool(task->context);
  if (pool == NULL ||
      jsrt_threadpool_submit(pool, dns_work, dns_after, task) != JSRT_OK) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    free_task(ctx, task);
    return JS_ThrowInternalError(ctx, "dns thread pool is not available");
  }
  return promise;
}

/* ------------------------------------------------------------------------- */
/* Native functions                                                          */
/* ------------------------------------------------------------------------- */

static char *dup_string(JSContext *ctx, JSValueConst value) {
  const char *text = JS_ToCString(ctx, value);
  if (text == NULL) {
    return NULL;
  }
  char *copy = strdup(text);
  JS_FreeCString(ctx, text);
  return copy;
}

static JSValue native_lookup(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "lookup requires a hostname");
  }
  dns_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = kOpLookup;
  task->hostname = dup_string(ctx, argv[0]);
  if (argc >= 2) {
    int32_t family = 0;
    JS_ToInt32(ctx, &family, argv[1]);
    task->family = family == 4 ? AF_INET : family == 6 ? AF_INET6 : AF_UNSPEC;
  } else {
    task->family = AF_UNSPEC;
  }
  if (argc >= 3) {
    int32_t flags = 0;
    JS_ToInt32(ctx, &flags, argv[2]);
    task->flags = flags;
  }
  return start_task(ctx, task);
}

static JSValue native_lookup_service(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "lookupService requires (address, port)");
  }
  dns_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = kOpLookupService;
  task->hostname = dup_string(ctx, argv[0]);
  int32_t port = 0;
  JS_ToInt32(ctx, &port, argv[1]);
  task->port = port;
  return start_task(ctx, task);
}

static JSValue native_reverse(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "reverse requires an address");
  }
  dns_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->context = jsrt_context_owner(ctx);
  task->op = kOpReverse;
  task->hostname = dup_string(ctx, argv[0]);
  return start_task(ctx, task);
}

static JSValue native_get_servers(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  (void)argc;
  (void)argv;
  JSValue servers = JS_NewArray(ctx);
  FILE *file = fopen("/etc/resolv.conf", "rb");
  if (file == NULL) {
    return servers;
  }
  char line[512];
  uint32_t index = 0;
  while (fgets(line, sizeof(line), file) != NULL) {
    if (strncmp(line, "nameserver", 10) != 0) {
      continue;
    }
    char *start = line + 10;
    while (*start == ' ' || *start == '\t') {
      start++;
    }
    size_t length = strcspn(start, " \t\r\n");
    if (length == 0) {
      continue;
    }
    char buffer[64];
    if (length >= sizeof(buffer)) {
      continue;
    }
    memcpy(buffer, start, length);
    buffer[length] = '\0';
    JS_SetPropertyUint32(ctx, servers, index++, JS_NewString(ctx, buffer));
  }
  fclose(file);
  return servers;
}

int jsrt_dns_install(jsrt_context_t *context) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  JS_DefinePropertyValueStr(
      ctx, native, "lookup",
      JS_NewCFunction(ctx, native_lookup, "lookup", 3),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "lookupService",
      JS_NewCFunction(ctx, native_lookup_service, "lookupService", 2),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "reverse",
      JS_NewCFunction(ctx, native_reverse, "reverse", 1),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(
      ctx, native, "getServers",
      JS_NewCFunction(ctx, native_get_servers, "getServers", 0),
      JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_dns", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);

  return jsrt_builtin_module_register(context, "node:dns", jsrt_dns_qbc,
                                      jsrt_dns_qbc_size);
}
