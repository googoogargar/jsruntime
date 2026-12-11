/*
 * node:net C side.
 *
 * POSIX TCP/UDP sockets integrated with the event loop. Every handle keeps an
 * epoll registration; control operations (accept/connect/recvfrom) are
 * exclusive while reads and writes progress independently so a socket can be
 * read and written concurrently, as Node streams require.
 */
#define _GNU_SOURCE
#include "net/module.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_net_qbc[];
extern const uint32_t jsrt_net_qbc_size;

typedef enum {
  kControlNone = 0,
  kControlAccept,
  kControlConnect,
  kControlRecvFrom,
} net_control_t;

typedef struct {
  uint64_t id;
  int fd;
  jsrt_context_t *context;

  net_control_t control;
  JSValue control_resolve;
  JSValue control_reject;
  size_t read_size; /* shared buffer size for reads/recvfrom */

  bool read_pending;
  JSValue read_resolve;
  JSValue read_reject;

  bool write_pending;
  JSValue write_resolve;
  JSValue write_reject;
  unsigned char *write_data;
  size_t write_len;
  size_t write_done;
  size_t write_total;

  bool watching;
  bool listening;
} net_handle_t;

static net_handle_t **handles;
static size_t handle_count;
static size_t handle_cap;
static uint64_t next_handle_id;

static net_handle_t *find_handle(uint64_t id) {
  for (size_t i = 0; i < handle_count; i++) {
    if (handles[i]->id == id) {
      return handles[i];
    }
  }
  return NULL;
}

static void remove_handle(net_handle_t *handle) {
  for (size_t i = 0; i < handle_count; i++) {
    if (handles[i] != handle) {
      continue;
    }
    handles[i] = handles[--handle_count];
    return;
  }
}

static const char *error_code(int error) {
  switch (error) {
    case EACCES:
    case EPERM:
      return "EACCES";
    case EADDRINUSE:
      return "EADDRINUSE";
    case EADDRNOTAVAIL:
      return "EADDRNOTAVAIL";
    case ECONNREFUSED:
      return "ECONNREFUSED";
    case ECONNRESET:
      return "ECONNRESET";
    case ECONNABORTED:
      return "ECONNABORTED";
    case EPIPE:
      return "EPIPE";
    case ETIMEDOUT:
      return "ETIMEDOUT";
    case EHOSTUNREACH:
    case ENETUNREACH:
      return "EHOSTUNREACH";
    case EBADF:
      return "EBADF";
    case EINVAL:
      return "EINVAL";
    case ENOTCONN:
      return "ENOTCONN";
    case EISCONN:
      return "EISCONN";
    case EAGAIN:
      return "EAGAIN";
    default:
      return "EIO";
  }
}

static JSValue create_error(JSContext *ctx, int error, const char *syscall,
                             const char *address, int port) {
  char message[512];
  if (address != NULL) {
    snprintf(message, sizeof(message), "%s: %s, %s %s:%d", error_code(error),
             strerror(error), syscall, address, port);
  } else {
    snprintf(message, sizeof(message), "%s: %s, %s", error_code(error),
             strerror(error), syscall);
  }
  JSValue value = JS_NewError(ctx);
  if (JS_IsException(value)) {
    return value;
  }
  JS_DefinePropertyValueStr(ctx, value, "message", JS_NewString(ctx, message),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, value, "code",
                            JS_NewString(ctx, error_code(error)),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, value, "errno", JS_NewInt32(ctx, error),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, value, "syscall", JS_NewString(ctx, syscall),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  if (address != NULL) {
    JS_DefinePropertyValueStr(ctx, value, "address",
                              JS_NewString(ctx, address),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_DefinePropertyValueStr(ctx, value, "port", JS_NewInt32(ctx, port),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  }
  return value;
}

static void set_socket_options(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  fcntl(fd, F_SETFD, FD_CLOEXEC);
}

static int make_sockaddr(const char *address, int port,
                         struct sockaddr_storage *storage, socklen_t *length) {
  memset(storage, 0, sizeof(*storage));
  if (address == NULL || address[0] == '\0') {
    struct sockaddr_in *ipv4 = (struct sockaddr_in *)storage;
    ipv4->sin_family = AF_INET;
    ipv4->sin_addr.s_addr = htonl(INADDR_ANY);
    ipv4->sin_port = htons((uint16_t)port);
    *length = sizeof(*ipv4);
    return 0;
  }
  if (strchr(address, ':') != NULL) {
    struct sockaddr_in6 *ipv6 = (struct sockaddr_in6 *)storage;
    ipv6->sin6_family = AF_INET6;
    ipv6->sin6_port = htons((uint16_t)port);
    if (inet_pton(AF_INET6, address, &ipv6->sin6_addr) != 1) {
      return -1;
    }
    *length = sizeof(*ipv6);
    return 0;
  }
  struct sockaddr_in *ipv4 = (struct sockaddr_in *)storage;
  ipv4->sin_family = AF_INET;
  ipv4->sin_port = htons((uint16_t)port);
  if (inet_pton(AF_INET, address, &ipv4->sin_addr) != 1) {
    return -1;
  }
  *length = sizeof(*ipv4);
  return 0;
}

static JSValue address_object(JSContext *ctx,
                              const struct sockaddr_storage *storage) {
  char buffer[INET6_ADDRSTRLEN];
  int family = 0;
  int port = 0;
  if (storage->ss_family == AF_INET) {
    const struct sockaddr_in *ipv4 = (const struct sockaddr_in *)storage;
    inet_ntop(AF_INET, &ipv4->sin_addr, buffer, sizeof(buffer));
    family = 4;
    port = ntohs(ipv4->sin_port);
  } else if (storage->ss_family == AF_INET6) {
    const struct sockaddr_in6 *ipv6 = (const struct sockaddr_in6 *)storage;
    inet_ntop(AF_INET6, &ipv6->sin6_addr, buffer, sizeof(buffer));
    family = 6;
    port = ntohs(ipv6->sin6_port);
  } else {
    return JS_NULL;
  }
  JSValue result = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, result, "address", JS_NewString(ctx, buffer));
  JS_SetPropertyStr(ctx, result, "family", JS_NewInt32(ctx, family));
  JS_SetPropertyStr(ctx, result, "port", JS_NewInt32(ctx, port));
  return result;
}

/* ------------------------------------------------------------------------- */
/* Watch management and promise settlement                                   */
/* ------------------------------------------------------------------------- */

static void on_ready(jsrt_loop_t *loop, int fd, unsigned events, void *arg);

static void update_watch(net_handle_t *handle) {
  unsigned events = 0;
  if (handle->control == kControlAccept || handle->control == kControlRecvFrom) {
    events |= JSRT_IO_READ;
  }
  if (handle->control == kControlConnect) {
    events |= JSRT_IO_WRITE;
  }
  if (handle->read_pending) {
    events |= JSRT_IO_READ;
  }
  if (handle->write_pending) {
    events |= JSRT_IO_WRITE;
  }
  if (!handle->watching) {
    if (events != 0 &&
        jsrt_loop_add_fd(jsrt_context_loop(handle->context), handle->fd, events,
                         on_ready, handle) == JSRT_OK) {
      handle->watching = true;
    }
    return;
  }
  (void)jsrt_loop_update_fd(jsrt_context_loop(handle->context), handle->fd, events);
}

static void call_settle(JSContext *ctx, JSValue fn, JSValue value) {
  if (JS_IsFunction(ctx, fn)) {
    JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 1, &value);
    JS_FreeValue(ctx, result);
  }
  JS_FreeValue(ctx, value);
}

static void settle_read(net_handle_t *handle, JSValue value) {
  JSContext *ctx = jsrt_context_js(handle->context);
  handle->read_pending = false;
  JSValue resolve = handle->read_resolve;
  handle->read_resolve = JS_UNDEFINED;
  JS_FreeValue(ctx, handle->read_reject);
  handle->read_reject = JS_UNDEFINED;
  call_settle(ctx, resolve, value);
  JS_FreeValue(ctx, resolve);
  update_watch(handle);
}

static void fail_read(net_handle_t *handle, int error) {
  JSContext *ctx = jsrt_context_js(handle->context);
  handle->read_pending = false;
  JSValue reject = handle->read_reject;
  handle->read_reject = JS_UNDEFINED;
  JS_FreeValue(ctx, handle->read_resolve);
  handle->read_resolve = JS_UNDEFINED;
  JSValue value = create_error(ctx, error, "read", NULL, 0);
  call_settle(ctx, reject, value);
  JS_FreeValue(ctx, reject);
  update_watch(handle);
}

static void settle_write(net_handle_t *handle, size_t written) {
  JSContext *ctx = jsrt_context_js(handle->context);
  handle->write_pending = false;
  JSValue resolve = handle->write_resolve;
  handle->write_resolve = JS_UNDEFINED;
  JS_FreeValue(ctx, handle->write_reject);
  handle->write_reject = JS_UNDEFINED;
  free(handle->write_data);
  handle->write_data = NULL;
  handle->write_len = 0;
  handle->write_done = 0;
  JSValue value = JS_NewInt64(ctx, (int64_t)written);
  call_settle(ctx, resolve, value);
  JS_FreeValue(ctx, resolve);
  update_watch(handle);
}

static void fail_write(net_handle_t *handle, int error) {
  JSContext *ctx = jsrt_context_js(handle->context);
  handle->write_pending = false;
  JSValue reject = handle->write_reject;
  handle->write_reject = JS_UNDEFINED;
  JS_FreeValue(ctx, handle->write_resolve);
  handle->write_resolve = JS_UNDEFINED;
  free(handle->write_data);
  handle->write_data = NULL;
  handle->write_len = 0;
  handle->write_done = 0;
  JSValue value = create_error(ctx, error, "write", NULL, 0);
  call_settle(ctx, reject, value);
  JS_FreeValue(ctx, reject);
  update_watch(handle);
}

static void settle_control(net_handle_t *handle, JSValue value) {
  JSContext *ctx = jsrt_context_js(handle->context);
  handle->control = kControlNone;
  JSValue resolve = handle->control_resolve;
  handle->control_resolve = JS_UNDEFINED;
  JS_FreeValue(ctx, handle->control_reject);
  handle->control_reject = JS_UNDEFINED;
  call_settle(ctx, resolve, value);
  JS_FreeValue(ctx, resolve);
  update_watch(handle);
}

static void fail_control(net_handle_t *handle, int error, const char *syscall) {
  JSContext *ctx = jsrt_context_js(handle->context);
  handle->control = kControlNone;
  JSValue reject = handle->control_reject;
  handle->control_reject = JS_UNDEFINED;
  JS_FreeValue(ctx, handle->control_resolve);
  handle->control_resolve = JS_UNDEFINED;
  JSValue value = create_error(ctx, error, syscall, NULL, 0);
  call_settle(ctx, reject, value);
  JS_FreeValue(ctx, reject);
  update_watch(handle);
}

static JSValue make_promise(JSContext *ctx, JSValue *resolve, JSValue *reject) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    return promise;
  }
  *resolve = funcs[0];
  *reject = funcs[1];
  return promise;
}

/* ------------------------------------------------------------------------- */
/* Readiness dispatch                                                        */
/* ------------------------------------------------------------------------- */

static void do_accept(net_handle_t *handle, int fd) {
  struct sockaddr_storage peer;
  socklen_t peer_length = sizeof(peer);
  int client = accept4(fd, (struct sockaddr *)&peer, &peer_length,
                       SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (client < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      return;
    }
    fail_control(handle, errno, "accept");
    return;
  }
  net_handle_t *accepted = calloc(1, sizeof(*accepted));
  if (accepted == NULL) {
    close(client);
    fail_control(handle, ENOMEM, "accept");
    return;
  }
  accepted->id = ++next_handle_id;
  accepted->fd = client;
  accepted->context = handle->context;
  accepted->control = kControlNone;
  accepted->control_resolve = JS_UNDEFINED;
  accepted->control_reject = JS_UNDEFINED;
  accepted->read_resolve = JS_UNDEFINED;
  accepted->read_reject = JS_UNDEFINED;
  accepted->write_resolve = JS_UNDEFINED;
  accepted->write_reject = JS_UNDEFINED;
  if (handle_count == handle_cap) {
    size_t cap = handle_cap != 0 ? handle_cap * 2 : 16;
    net_handle_t **grown = realloc(handles, cap * sizeof(*grown));
    if (grown == NULL) {
      close(client);
      free(accepted);
      fail_control(handle, ENOMEM, "accept");
      return;
    }
    handles = grown;
    handle_cap = cap;
  }
  handles[handle_count++] = accepted;
  JSContext *ctx = jsrt_context_js(handle->context);
  settle_control(handle, JS_NewInt64(ctx, (int64_t)accepted->id));
}

static void do_connect(net_handle_t *handle, int fd) {
  int error = 0;
  socklen_t length = sizeof(error);
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
    error = errno;
  }
  if (error != 0) {
    fail_control(handle, error, "connect");
    return;
  }
  settle_control(handle, JS_UNDEFINED);
}

static void do_read(net_handle_t *handle, int fd) {
  size_t size = handle->read_size != 0 ? handle->read_size : 65536;
  unsigned char *buffer = malloc(size);
  if (buffer == NULL) {
    fail_read(handle, ENOMEM);
    return;
  }
  ssize_t n = read(fd, buffer, size);
  if (n < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      free(buffer);
      return;
    }
    int error = errno;
    free(buffer);
    fail_read(handle, error);
    return;
  }
  if (n == 0) {
    free(buffer);
    settle_read(handle, JS_NULL);
    return;
  }
  JSContext *ctx = jsrt_context_js(handle->context);
  JSValue chunk = JS_NewArrayBufferCopy(ctx, buffer, (size_t)n);
  free(buffer);
  settle_read(handle, chunk);
}

static void do_write(net_handle_t *handle, int fd) {
  while (handle->write_done < handle->write_len) {
    ssize_t n = write(fd, handle->write_data + handle->write_done,
                      handle->write_len - handle->write_done);
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        return;
      }
      fail_write(handle, errno);
      return;
    }
    handle->write_done += (size_t)n;
  }
  settle_write(handle, handle->write_total);
}

static void do_recv_from(net_handle_t *handle, int fd) {
  size_t size = handle->read_size != 0 ? handle->read_size : 65536;
  unsigned char *buffer = malloc(size);
  if (buffer == NULL) {
    fail_control(handle, ENOMEM, "recvfrom");
    return;
  }
  struct sockaddr_storage peer;
  socklen_t peer_length = sizeof(peer);
  ssize_t n = recvfrom(fd, buffer, size, 0, (struct sockaddr *)&peer,
                       &peer_length);
  if (n < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      free(buffer);
      return;
    }
    int error = errno;
    free(buffer);
    fail_control(handle, error, "recvfrom");
    return;
  }
  JSContext *ctx = jsrt_context_js(handle->context);
  JSValue result = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, result, "data",
                    JS_NewArrayBufferCopy(ctx, buffer, (size_t)n));
  free(buffer);
  JS_SetPropertyStr(ctx, result, "address", address_object(ctx, &peer));
  settle_control(handle, result);
}

static void on_ready(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  net_handle_t *handle = arg;
  const bool ready_read = (events & JSRT_IO_READ) != 0;
  const bool ready_write = (events & JSRT_IO_WRITE) != 0;
  const bool failed = (events & (JSRT_IO_ERROR | JSRT_IO_HANGUP)) != 0;

  if (handle->control == kControlAccept && ready_read) {
    do_accept(handle, fd);
  } else if (handle->control == kControlConnect && (ready_write || failed)) {
    do_connect(handle, fd);
  } else if (handle->control == kControlRecvFrom && ready_read) {
    do_recv_from(handle, fd);
  }

  if (handle->read_pending && (ready_read || failed)) {
    do_read(handle, fd);
  }
  if (handle->write_pending && (ready_write || failed)) {
    do_write(handle, fd);
  }
}

static void net_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  for (size_t i = handle_count; i > 0; i--) {
    net_handle_t *handle = handles[i - 1];
    if (handle->context != context) {
      continue;
    }
    if (handle->watching) {
      (void)jsrt_loop_remove_fd(jsrt_context_loop(context), handle->fd);
    }
    if (handle->fd >= 0) {
      close(handle->fd);
      handle->fd = -1;
    }
    if (handle->write_data != NULL) {
      free(handle->write_data);
      handle->write_data = NULL;
    }
    JSContext *ctx = jsrt_context_js(context);
    JS_FreeValue(ctx, handle->control_resolve);
    JS_FreeValue(ctx, handle->control_reject);
    JS_FreeValue(ctx, handle->read_resolve);
    JS_FreeValue(ctx, handle->read_reject);
    JS_FreeValue(ctx, handle->write_resolve);
    JS_FreeValue(ctx, handle->write_reject);
    remove_handle(handle);
    free(handle);
  }
}

/* ------------------------------------------------------------------------- */
/* Native functions                                                          */
/* ------------------------------------------------------------------------- */

static net_handle_t *handle_from(JSContext *ctx, JSValueConst value) {
  int64_t id = 0;
  if (JS_ToInt64(ctx, &id, value) < 0) {
    return NULL;
  }
  return find_handle((uint64_t)id);
}

static JSValue native_create(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  int32_t family = 4;
  int32_t type = SOCK_STREAM;
  if (argc >= 1) {
    JS_ToInt32(ctx, &family, argv[0]);
  }
  if (argc >= 2) {
    JS_ToInt32(ctx, &type, argv[1]);
  }
  int fd = socket(family == 6 ? AF_INET6 : AF_INET, type, 0);
  if (fd < 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "socket", NULL, 0));
  }
  set_socket_options(fd);
  net_handle_t *handle = calloc(1, sizeof(*handle));
  if (handle == NULL) {
    close(fd);
    return JS_ThrowOutOfMemory(ctx);
  }
  handle->id = ++next_handle_id;
  handle->fd = fd;
  handle->context = jsrt_context_owner(ctx);
  handle->control = kControlNone;
  handle->control_resolve = JS_UNDEFINED;
  handle->control_reject = JS_UNDEFINED;
  handle->read_resolve = JS_UNDEFINED;
  handle->read_reject = JS_UNDEFINED;
  handle->write_resolve = JS_UNDEFINED;
  handle->write_reject = JS_UNDEFINED;
  if (handle_count == handle_cap) {
    size_t cap = handle_cap != 0 ? handle_cap * 2 : 16;
    net_handle_t **grown = realloc(handles, cap * sizeof(*grown));
    if (grown == NULL) {
      close(fd);
      free(handle);
      return JS_ThrowOutOfMemory(ctx);
    }
    handles = grown;
    handle_cap = cap;
  }
  handles[handle_count++] = handle;
  return JS_NewInt64(ctx, (int64_t)handle->id);
}

static JSValue native_bind(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  const char *address =
      argc >= 2 && JS_IsString(argv[1]) ? JS_ToCString(ctx, argv[1]) : NULL;
  int32_t port = 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &port, argv[2]);
  }
  struct sockaddr_storage storage;
  socklen_t length = 0;
  int ok = make_sockaddr(address, port, &storage, &length);
  if (address != NULL) {
    JS_FreeCString(ctx, address);
  }
  if (ok != 0) {
    return JS_Throw(ctx, create_error(ctx, EINVAL, "bind", NULL, port));
  }
  if (bind(handle->fd, (struct sockaddr *)&storage, length) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "bind", NULL, port));
  }
  return JS_UNDEFINED;
}

static JSValue native_listen(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int32_t backlog = 511;
  if (argc >= 2) {
    JS_ToInt32(ctx, &backlog, argv[1]);
  }
  if (listen(handle->fd, backlog) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "listen", NULL, 0));
  }
  handle->listening = true;
  return JS_UNDEFINED;
}

static JSValue native_accept(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  if (handle->control != kControlNone) {
    return JS_Throw(ctx, create_error(ctx, EAGAIN, "accept", NULL, 0));
  }
  JSValue resolve;
  JSValue reject;
  JSValue promise = make_promise(ctx, &resolve, &reject);
  if (JS_IsException(promise)) {
    return promise;
  }
  handle->control_resolve = resolve;
  handle->control_reject = reject;
  handle->control = kControlAccept;
  update_watch(handle);
  return promise;
}

static JSValue native_connect(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  const char *address = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  int32_t port = 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &port, argv[2]);
  }
  struct sockaddr_storage storage;
  socklen_t length = 0;
  int ok = make_sockaddr(address, port, &storage, &length);
  if (address != NULL) {
    JS_FreeCString(ctx, address);
  }
  if (ok != 0) {
    return JS_Throw(ctx, create_error(ctx, EINVAL, "connect", NULL, port));
  }
  if (handle->control != kControlNone) {
    return JS_Throw(ctx, create_error(ctx, EAGAIN, "connect", NULL, port));
  }
  JSValue resolve;
  JSValue reject;
  JSValue promise = make_promise(ctx, &resolve, &reject);
  if (JS_IsException(promise)) {
    return promise;
  }
  handle->control_resolve = resolve;
  handle->control_reject = reject;
  int rc = connect(handle->fd, (struct sockaddr *)&storage, length);
  if (rc == 0) {
    JSContext *context = ctx;
    handle->control = kControlNone;
    JSValue resolved = JS_Call(context, resolve, JS_UNDEFINED, 0, NULL);
    JS_FreeValue(context, resolved);
    JS_FreeValue(context, resolve);
    JS_FreeValue(context, reject);
    return promise;
  }
  if (errno != EINPROGRESS) {
    handle->control = kControlNone;
    JSValue value = create_error(ctx, errno, "connect", NULL, port);
    JSValue rejected = JS_Call(ctx, reject, JS_UNDEFINED, 1, &value);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, value);
    JS_FreeValue(ctx, resolve);
    JS_FreeValue(ctx, reject);
    return promise;
  }
  handle->control = kControlConnect;
  update_watch(handle);
  return promise;
}

static JSValue native_read(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  if (handle->read_pending) {
    return JS_Throw(ctx, create_error(ctx, EAGAIN, "read", NULL, 0));
  }
  int32_t size = 65536;
  if (argc >= 2) {
    JS_ToInt32(ctx, &size, argv[1]);
  }
  handle->read_size = size > 0 ? (size_t)size : 65536;
  JSValue resolve;
  JSValue reject;
  JSValue promise = make_promise(ctx, &resolve, &reject);
  if (JS_IsException(promise)) {
    return promise;
  }
  handle->read_resolve = resolve;
  handle->read_reject = reject;
  handle->read_pending = true;
  update_watch(handle);
  return promise;
}

static JSValue native_write(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  if (handle->write_pending) {
    return JS_Throw(ctx, create_error(ctx, EAGAIN, "write", NULL, 0));
  }
  size_t byte_offset = 0;
  size_t byte_length = 0;
  size_t bytes_per_element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, argv[1], &byte_offset, &byte_length,
                                        &bytes_per_element);
  if (JS_IsException(view)) {
    JS_FreeValue(ctx, view);
    return JS_ThrowTypeError(ctx, "write requires a Buffer/Uint8Array");
  }
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
  JS_FreeValue(ctx, view);
  if (base == NULL) {
    return JS_ThrowTypeError(ctx, "write requires a Buffer/Uint8Array");
  }
  unsigned char *copy = malloc(byte_length + 1);
  if (copy == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  memcpy(copy, base + byte_offset, byte_length);
  handle->write_data = copy;
  handle->write_len = byte_length;
  handle->write_done = 0;
  handle->write_total = byte_length;
  JSValue resolve;
  JSValue reject;
  JSValue promise = make_promise(ctx, &resolve, &reject);
  if (JS_IsException(promise)) {
    free(copy);
    handle->write_data = NULL;
    return promise;
  }
  handle->write_resolve = resolve;
  handle->write_reject = reject;
  ssize_t n = write(handle->fd, handle->write_data, handle->write_len);
  if (n >= 0 && (size_t)n == handle->write_len) {
    settle_write(handle, handle->write_total);
    return promise;
  }
  if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
    fail_write(handle, errno);
    return promise;
  }
  if (n > 0) {
    handle->write_done = (size_t)n;
  }
  handle->write_pending = true;
  update_watch(handle);
  return promise;
}

static JSValue native_shutdown(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int32_t how = SHUT_WR;
  if (argc >= 2) {
    JS_ToInt32(ctx, &how, argv[1]);
  }
  if (shutdown(handle->fd, how) != 0 && errno != ENOTCONN) {
    return JS_Throw(ctx, create_error(ctx, errno, "shutdown", NULL, 0));
  }
  return JS_UNDEFINED;
}

static JSValue native_close(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_UNDEFINED;
  }
  if (handle->watching) {
    (void)jsrt_loop_remove_fd(jsrt_context_loop(handle->context), handle->fd);
    handle->watching = false;
  }
  if (handle->control != kControlNone) {
    fail_control(handle, EBADF, "close");
  }
  if (handle->read_pending) {
    fail_read(handle, EBADF);
  }
  if (handle->write_pending) {
    fail_write(handle, EBADF);
  }
  if (handle->fd >= 0) {
    close(handle->fd);
    handle->fd = -1;
  }
  JS_FreeValue(ctx, handle->control_resolve);
  JS_FreeValue(ctx, handle->control_reject);
  JS_FreeValue(ctx, handle->read_resolve);
  JS_FreeValue(ctx, handle->read_reject);
  JS_FreeValue(ctx, handle->write_resolve);
  JS_FreeValue(ctx, handle->write_reject);
  remove_handle(handle);
  free(handle);
  return JS_UNDEFINED;
}

static JSValue native_set_socket_bool(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv, int level,
                                     int option) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int value = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0 ? 1 : 0;
  if (setsockopt(handle->fd, level, option, &value, sizeof(value)) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "setsockopt", NULL, 0));
  }
  return JS_UNDEFINED;
}

static JSValue native_set_socket_int(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv, int level,
                                     int option) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int32_t value = 0;
  if (argc >= 2) {
    JS_ToInt32(ctx, &value, argv[1]);
  }
  if (setsockopt(handle->fd, level, option, &value, sizeof(value)) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "setsockopt", NULL, 0));
  }
  return JS_UNDEFINED;
}

static JSValue native_get_socket_int(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv, int level,
                                     int option) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int value = 0;
  socklen_t length = sizeof(value);
  if (getsockopt(handle->fd, level, option, &value, &length) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "getsockopt", NULL, 0));
  }
  return JS_NewInt32(ctx, value);
}

#define SOCKET_BOOL_NATIVE(name, level, option)                              \
  static JSValue name(JSContext *ctx, JSValueConst this_val, int argc,       \
                      JSValueConst *argv) {                                  \
    return native_set_socket_bool(ctx, this_val, argc, argv, level, option); \
  }

#define SOCKET_INT_NATIVE(name, level, option)                              \
  static JSValue name(JSContext *ctx, JSValueConst this_val, int argc,      \
                      JSValueConst *argv) {                                 \
    return native_set_socket_int(ctx, this_val, argc, argv, level, option); \
  }

SOCKET_BOOL_NATIVE(native_set_broadcast, SOL_SOCKET, SO_BROADCAST)
SOCKET_INT_NATIVE(native_set_ttl, IPPROTO_IP, IP_TTL)
SOCKET_INT_NATIVE(native_set_multicast_ttl, IPPROTO_IP, IP_MULTICAST_TTL)
SOCKET_BOOL_NATIVE(native_set_multicast_loopback, IPPROTO_IP, IP_MULTICAST_LOOP)
SOCKET_INT_NATIVE(native_set_recv_buffer, SOL_SOCKET, SO_RCVBUF)
SOCKET_INT_NATIVE(native_set_send_buffer, SOL_SOCKET, SO_SNDBUF)

static JSValue native_get_recv_buffer(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  return native_get_socket_int(ctx, this_val, argc, argv, SOL_SOCKET, SO_RCVBUF);
}

static JSValue native_get_send_buffer(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  return native_get_socket_int(ctx, this_val, argc, argv, SOL_SOCKET, SO_SNDBUF);
}

static JSValue native_set_multicast_interface(JSContext *ctx,
                                              JSValueConst this_val, int argc,
                                              JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  const char *address = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  struct in_addr interface_address;
  interface_address.s_addr = htonl(INADDR_ANY);
  if (address != NULL && address[0] != '\0' &&
      inet_pton(AF_INET, address, &interface_address) != 1) {
    if (address != NULL) JS_FreeCString(ctx, address);
    return JS_ThrowTypeError(ctx, "invalid multicast interface address");
  }
  if (address != NULL) JS_FreeCString(ctx, address);
  if (setsockopt(handle->fd, IPPROTO_IP, IP_MULTICAST_IF, &interface_address,
                 sizeof(interface_address)) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "setsockopt", NULL, 0));
  }
  return JS_UNDEFINED;
}

static JSValue native_membership(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv, int option) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  const char *multicast = argc >= 2 ? JS_ToCString(ctx, argv[1]) : NULL;
  if (multicast == NULL) {
    return JS_ThrowTypeError(ctx, "multicast address is required");
  }
  struct ip_mreq request;
  memset(&request, 0, sizeof(request));
  int parsed = inet_pton(AF_INET, multicast, &request.imr_multiaddr);
  JS_FreeCString(ctx, multicast);
  if (parsed != 1) {
    return JS_ThrowTypeError(ctx, "invalid multicast address");
  }
  request.imr_interface.s_addr = htonl(INADDR_ANY);
  if (argc >= 3 && !JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2])) {
    const char *interface_address = JS_ToCString(ctx, argv[2]);
    if (interface_address != NULL) {
      if (interface_address[0] != '\0') {
        inet_pton(AF_INET, interface_address, &request.imr_interface);
      }
      JS_FreeCString(ctx, interface_address);
    }
  }
  if (setsockopt(handle->fd, IPPROTO_IP, option, &request, sizeof(request)) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "setsockopt", NULL, 0));
  }
  return JS_UNDEFINED;
}

static JSValue native_add_membership(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  return native_membership(ctx, this_val, argc, argv, IP_ADD_MEMBERSHIP);
}

static JSValue native_drop_membership(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  return native_membership(ctx, this_val, argc, argv, IP_DROP_MEMBERSHIP);
}

static JSValue native_getsockname(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  struct sockaddr_storage storage;
  socklen_t length = sizeof(storage);
  if (getsockname(handle->fd, (struct sockaddr *)&storage, &length) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "getsockname", NULL, 0));
  }
  return address_object(ctx, &storage);
}

static JSValue native_disconnect(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  struct sockaddr sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_family = AF_UNSPEC;
  if (connect(handle->fd, &sa, sizeof(sa)) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "disconnect", NULL, 0));
  }
  return JS_UNDEFINED;
}

static JSValue native_getpeername(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  struct sockaddr_storage storage;
  socklen_t length = sizeof(storage);
  if (getpeername(handle->fd, (struct sockaddr *)&storage, &length) != 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "getpeername", NULL, 0));
  }
  return address_object(ctx, &storage);
}

static JSValue native_set_no_delay(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int enabled = argc >= 2 ? JS_ToBool(ctx, argv[1]) : 1;
  setsockopt(handle->fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
  return JS_UNDEFINED;
}

static JSValue native_reset(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  struct linger linger = {1, 0};
  setsockopt(handle->fd, SOL_SOCKET, SO_LINGER, &linger, sizeof(linger));
  return JS_UNDEFINED;
}

static JSValue native_set_keep_alive(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  int enabled = argc >= 2 ? JS_ToBool(ctx, argv[1]) : 1;
  setsockopt(handle->fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof(enabled));
  return JS_UNDEFINED;
}

static JSValue native_recv_from(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  if (handle->control != kControlNone) {
    return JS_Throw(ctx, create_error(ctx, EAGAIN, "recvfrom", NULL, 0));
  }
  int32_t size = 65536;
  if (argc >= 2) {
    JS_ToInt32(ctx, &size, argv[1]);
  }
  handle->read_size = size > 0 ? (size_t)size : 65536;
  JSValue resolve;
  JSValue reject;
  JSValue promise = make_promise(ctx, &resolve, &reject);
  if (JS_IsException(promise)) {
    return promise;
  }
  handle->control_resolve = resolve;
  handle->control_reject = reject;
  handle->control = kControlRecvFrom;
  update_watch(handle);
  return promise;
}

static JSValue native_send_to(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  net_handle_t *handle = argc >= 1 ? handle_from(ctx, argv[0]) : NULL;
  if (handle == NULL) {
    return JS_ThrowTypeError(ctx, "invalid socket handle");
  }
  size_t byte_offset = 0;
  size_t byte_length = 0;
  size_t bytes_per_element = 0;
  JSValue view = JS_GetTypedArrayBuffer(ctx, argv[1], &byte_offset, &byte_length,
                                        &bytes_per_element);
  if (JS_IsException(view)) {
    JS_FreeValue(ctx, view);
    return JS_ThrowTypeError(ctx, "send requires a Buffer/Uint8Array");
  }
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, view);
  JS_FreeValue(ctx, view);
  if (base == NULL) {
    return JS_ThrowTypeError(ctx, "send requires a Buffer/Uint8Array");
  }
  const char *address = argc >= 3 ? JS_ToCString(ctx, argv[2]) : NULL;
  int32_t port = 0;
  if (argc >= 4) {
    JS_ToInt32(ctx, &port, argv[3]);
  }
  struct sockaddr_storage storage;
  socklen_t length = 0;
  int ok = make_sockaddr(address, port, &storage, &length);
  if (address != NULL) {
    JS_FreeCString(ctx, address);
  }
  if (ok != 0) {
    return JS_Throw(ctx, create_error(ctx, EINVAL, "send", NULL, port));
  }
  ssize_t n = sendto(handle->fd, base + byte_offset, byte_length, 0,
                     (struct sockaddr *)&storage, length);
  if (n < 0) {
    return JS_Throw(ctx, create_error(ctx, errno, "send", NULL, port));
  }
  return JS_NewInt64(ctx, (int64_t)n);
}

int jsrt_net_install(jsrt_context_t *context) {
  jsrt_context_add_cleanup(context, net_cleanup, context);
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
  DEFINE("create", native_create, 2);
  DEFINE("bind", native_bind, 3);
  DEFINE("listen", native_listen, 2);
  DEFINE("accept", native_accept, 1);
  DEFINE("connect", native_connect, 3);
  DEFINE("read", native_read, 2);
  DEFINE("write", native_write, 2);
  DEFINE("shutdown", native_shutdown, 2);
  DEFINE("close", native_close, 1);
  DEFINE("getsockname", native_getsockname, 1);
  DEFINE("setBroadcast", native_set_broadcast, 2);
  DEFINE("setTTL", native_set_ttl, 2);
  DEFINE("setMulticastTTL", native_set_multicast_ttl, 2);
  DEFINE("setMulticastLoopback", native_set_multicast_loopback, 2);
  DEFINE("setMulticastInterface", native_set_multicast_interface, 2);
  DEFINE("addMembership", native_add_membership, 3);
  DEFINE("dropMembership", native_drop_membership, 3);
  DEFINE("setRecvBufferSize", native_set_recv_buffer, 2);
  DEFINE("getRecvBufferSize", native_get_recv_buffer, 1);
  DEFINE("setSendBufferSize", native_set_send_buffer, 2);
  DEFINE("getSendBufferSize", native_get_send_buffer, 1);
  DEFINE("getpeername", native_getpeername, 1);
  DEFINE("disconnect", native_disconnect, 1);
  DEFINE("setNoDelay", native_set_no_delay, 2);
  DEFINE("reset", native_reset, 1);
  DEFINE("setKeepAlive", native_set_keep_alive, 2);
  DEFINE("recvFrom", native_recv_from, 2);
  DEFINE("sendTo", native_send_to, 4);
#undef DEFINE
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_net", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);

  return jsrt_builtin_module_register(context, "node:net", jsrt_net_qbc,
                                      jsrt_net_qbc_size);
}
