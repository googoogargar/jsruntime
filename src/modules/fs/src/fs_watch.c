/*
 * fs.watch: inotify watches driven by the runtime's epoll loop.
 *
 * A watcher owns an inotify fd registered with the loop; events are delivered
 * to the JS callback on the loop thread. Recursive watching is not supported
 * by inotify and is rejected by the JS layer.
 */
#define _GNU_SOURCE
#include "fs/internal/fs_watch.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include "context.h"
#include "jsrt/loop.h"
#include "quickjs.h"

typedef struct {
  uint64_t id;
  int fd;
  int watch_descriptor;
  char *path;
  bool is_directory;
  jsrt_context_t *context;
  JSValue callback;
  JSContext *ctx;
} fs_watch_t;

static fs_watch_t **watches;
static size_t watch_count;
static size_t watch_cap;
static uint64_t next_watch_id;

static fs_watch_t *find_watch(uint64_t id) {
  for (size_t i = 0; i < watch_count; i++) {
    if (watches[i]->id == id) {
      return watches[i];
    }
  }
  return NULL;
}

static void remove_watch(fs_watch_t *watch) {
  for (size_t i = 0; i < watch_count; i++) {
    if (watches[i] == watch) {
      watches[i] = watches[--watch_count];
      return;
    }
  }
}

static void on_inotify_event(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  (void)fd;
  (void)events;
  fs_watch_t *watch = arg;
  char buffer[4096];
  for (;;) {
    ssize_t length = read(watch->fd, buffer, sizeof(buffer));
    if (length <= 0) {
      return;
    }
    for (ssize_t offset = 0; offset < length;) {
      struct inotify_event *event = (struct inotify_event *)(buffer + offset);
      offset += (ssize_t)(sizeof(struct inotify_event) + event->len);
      const char *event_type = NULL;
      if ((event->mask & (IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE)) != 0) {
        event_type = "change";
      } else if ((event->mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)) != 0) {
        event_type = "rename";
      }
      if (event_type == NULL) {
        continue;
      }
      char *filename;
      if (watch->is_directory && event->len > 0 && event->name[0] != '\0') {
        size_t needed = strlen(watch->path) + 1 + strlen(event->name) + 1;
        filename = malloc(needed);
        if (filename != NULL) {
          snprintf(filename, needed, "%s/%s", watch->path, event->name);
        }
      } else {
        const char *base = strrchr(watch->path, '/');
        filename = strdup(base != NULL ? base + 1 : watch->path);
      }
      if (filename == NULL) {
        continue;
      }
      if (JS_IsFunction(watch->ctx, watch->callback)) {
        JSValue arguments[2];
        arguments[0] = JS_NewString(watch->ctx, event_type);
        arguments[1] = JS_NewString(watch->ctx, filename);
        JSValue result = JS_Call(watch->ctx, watch->callback, JS_UNDEFINED, 2, arguments);
        JS_FreeValue(watch->ctx, arguments[0]);
        JS_FreeValue(watch->ctx, arguments[1]);
        if (JS_IsException(result)) {
          JS_FreeValue(watch->ctx, JS_GetException(watch->ctx));
        }
        JS_FreeValue(watch->ctx, result);
      }
      free(filename);
    }
  }
}

static JSValue native_watch_start(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 2 || !JS_IsFunction(ctx, argv[1])) {
    return JS_ThrowTypeError(ctx, "watchStart requires (path, callback)");
  }
  const char *path = JS_ToCString(ctx, argv[0]);
  if (path == NULL) {
    return JS_EXCEPTION;
  }
  int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (fd < 0) {
    JS_FreeCString(ctx, path);
    return JS_ThrowInternalError(ctx, "inotify_init1 failed");
  }
  uint32_t mask = IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE |
                  IN_MOVED_FROM | IN_MOVED_TO;
  int descriptor = inotify_add_watch(fd, path, mask);
  if (descriptor < 0) {
    close(fd);
    JS_FreeCString(ctx, path);
    return JS_ThrowInternalError(ctx, "unable to watch path");
  }
  fs_watch_t *watch = calloc(1, sizeof(*watch));
  if (watch == NULL) {
    close(fd);
    JS_FreeCString(ctx, path);
    return JS_ThrowOutOfMemory(ctx);
  }
  watch->id = ++next_watch_id;
  watch->fd = fd;
  watch->watch_descriptor = descriptor;
  watch->path = strdup(path);
  watch->is_directory = false;
  watch->context = jsrt_context_owner(ctx);
  watch->ctx = ctx;
  watch->callback = JS_DupValue(ctx, argv[1]);
  struct stat info;
  if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) {
    watch->is_directory = true;
  }
  JS_FreeCString(ctx, path);
  if (watch_count == watch_cap) {
    size_t cap = watch_cap != 0 ? watch_cap * 2 : 8;
    fs_watch_t **grown = realloc(watches, cap * sizeof(*grown));
    if (grown == NULL) {
      close(fd);
      free(watch->path);
      JS_FreeValue(ctx, watch->callback);
      free(watch);
      return JS_ThrowOutOfMemory(ctx);
    }
    watches = grown;
    watch_cap = cap;
  }
  watches[watch_count++] = watch;
  if (jsrt_loop_add_fd(jsrt_context_loop(watch->context), fd, JSRT_IO_READ,
                       on_inotify_event, watch) != JSRT_OK) {
    remove_watch(watch);
    close(fd);
    JS_FreeValue(ctx, watch->callback);
    free(watch->path);
    free(watch);
    return JS_ThrowInternalError(ctx, "unable to register the watch with epoll");
  }
  return JS_NewInt64(ctx, (int64_t)watch->id);
}

static JSValue native_watch_close(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_UNDEFINED;
  }
  fs_watch_t *watch = find_watch((uint64_t)id);
  if (watch == NULL) {
    return JS_UNDEFINED;
  }
  (void)jsrt_loop_remove_fd(jsrt_context_loop(watch->context), watch->fd);
  inotify_rm_watch(watch->fd, watch->watch_descriptor);
  close(watch->fd);
  JS_FreeValue(ctx, watch->callback);
  free(watch->path);
  remove_watch(watch);
  free(watch);
  return JS_UNDEFINED;
}

static void close_all(jsrt_context_t *context) {
  for (size_t i = watch_count; i > 0; i--) {
    fs_watch_t *watch = watches[i - 1];
    if (watch->context != context) {
      continue;
    }
    (void)jsrt_loop_remove_fd(jsrt_context_loop(context), watch->fd);
    inotify_rm_watch(watch->fd, watch->watch_descriptor);
    close(watch->fd);
    JS_FreeValue(watch->ctx, watch->callback);
    free(watch->path);
    remove_watch(watch);
    free(watch);
  }
}

void jsrt_fs_watch_install(jsrt_context_t *context, JSContext *ctx,
                           JSValueConst native) {
  jsrt_context_add_cleanup(context, (void (*)(void *))close_all, context);
  JS_DefinePropertyValueStr(ctx, native, "watchStart",
                            JS_NewCFunction(ctx, native_watch_start, "watchStart", 2),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, native, "watchClose",
                            JS_NewCFunction(ctx, native_watch_close, "watchClose", 1),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}
