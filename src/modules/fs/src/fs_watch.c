/*
 * fs.watch: inotify watches driven by the runtime's epoll loop.
 *
 * A watcher owns an inotify fd registered with the loop. Recursive watches add
 * one inotify watch per directory and attach new directories as they appear;
 * events are delivered (with paths relative to the watched root) on the loop
 * thread.
 */
#define _GNU_SOURCE
#include "fs/internal/fs_watch.h"

#include <dirent.h>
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

#define WATCH_MASK (IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE | IN_CREATE | \
                    IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)

typedef struct {
  int wd;
  char *path;
} fs_watch_dir_t;

typedef struct {
  uint64_t id;
  int fd;
  char *root;
  bool is_directory;
  bool recursive;
  fs_watch_dir_t *dirs;
  size_t dir_count;
  size_t dir_cap;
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

static char *join_path(const char *left, const char *right) {
  size_t needed = strlen(left) + 1 + strlen(right) + 1;
  char *result = malloc(needed);
  if (result != NULL) {
    snprintf(result, needed, "%s/%s", left, right);
  }
  return result;
}

static fs_watch_dir_t *find_dir(fs_watch_t *watch, int wd) {
  for (size_t i = 0; i < watch->dir_count; i++) {
    if (watch->dirs[i].wd == wd) {
      return &watch->dirs[i];
    }
  }
  return NULL;
}

static int add_dir_watch(fs_watch_t *watch, const char *path) {
  if (watch->dir_count == watch->dir_cap) {
    size_t cap = watch->dir_cap != 0 ? watch->dir_cap * 2 : 4;
    fs_watch_dir_t *grown = realloc(watch->dirs, cap * sizeof(*grown));
    if (grown == NULL) {
      return -1;
    }
    watch->dirs = grown;
    watch->dir_cap = cap;
  }
  int wd = inotify_add_watch(watch->fd, path, WATCH_MASK);
  if (wd < 0) {
    return -1;
  }
  watch->dirs[watch->dir_count].wd = wd;
  watch->dirs[watch->dir_count].path = strdup(path);
  watch->dir_count++;
  return 0;
}

static void walk_directories(fs_watch_t *watch, const char *path) {
  DIR *directory = opendir(path);
  if (directory == NULL) {
    return;
  }
  struct dirent *entry;
  while ((entry = readdir(directory)) != NULL) {
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    if (entry->d_type != DT_DIR) {
      continue;
    }
    char *child = join_path(path, entry->d_name);
    if (child == NULL) {
      continue;
    }
    if (add_dir_watch(watch, child) == 0) {
      walk_directories(watch, child);
    }
    free(child);
  }
  closedir(directory);
}

static void emit_event(fs_watch_t *watch, const char *event_type,
                       const char *filename) {
  if (!JS_IsFunction(watch->ctx, watch->callback)) {
    return;
  }
  JSValue arguments[2];
  arguments[0] = JS_NewString(watch->ctx, event_type);
  arguments[1] = JS_NewString(watch->ctx, filename);
  JSValue callback = JS_DupValue(watch->ctx, watch->callback);
  JSValue result = JS_Call(watch->ctx, callback, JS_UNDEFINED, 2, arguments);
  JS_FreeValue(watch->ctx, callback);
  JS_FreeValue(watch->ctx, arguments[0]);
  JS_FreeValue(watch->ctx, arguments[1]);
  if (JS_IsException(result)) {
    JS_FreeValue(watch->ctx, JS_GetException(watch->ctx));
  }
  JS_FreeValue(watch->ctx, result);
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
      fs_watch_dir_t *directory = find_dir(watch, event->wd);
      if (directory == NULL) {
        continue;
      }
      const char *event_type = NULL;
      if ((event->mask & (IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE)) != 0) {
        event_type = "change";
      } else if ((event->mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO)) != 0) {
        event_type = "rename";
      }
      if (event_type == NULL) {
        continue;
      }
      char *full_path = NULL;
      if (watch->is_directory) {
        if (event->len > 0 && event->name[0] != '\0') {
          full_path = join_path(directory->path, event->name);
        } else {
          full_path = strdup(directory->path);
        }
      } else {
        const char *base = strrchr(watch->root, '/');
        full_path = strdup(base != NULL ? base + 1 : watch->root);
      }
      if (full_path == NULL) {
        continue;
      }
      if (watch->recursive && watch->is_directory &&
          (event->mask & IN_ISDIR) != 0 && (event->mask & IN_CREATE) != 0) {
        if (add_dir_watch(watch, full_path) == 0) {
          walk_directories(watch, full_path);
        }
      }
      const char *reported = full_path;
      if (watch->is_directory && watch->recursive) {
        size_t root_length = strlen(watch->root);
        if (strncmp(full_path, watch->root, root_length) == 0) {
          reported = full_path + root_length;
          while (*reported == '/') {
            reported++;
          }
        }
      }
      emit_event(watch, event_type, reported);
      free(full_path);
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
  bool recursive = argc >= 3 && JS_ToBool(ctx, argv[2]) != 0;
  struct stat info;
  bool is_directory = stat(path, &info) == 0 && S_ISDIR(info.st_mode);
  int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (fd < 0) {
    JS_FreeCString(ctx, path);
    return JS_ThrowInternalError(ctx, "inotify_init1 failed");
  }
  fs_watch_t *watch = calloc(1, sizeof(*watch));
  if (watch == NULL) {
    close(fd);
    JS_FreeCString(ctx, path);
    return JS_ThrowOutOfMemory(ctx);
  }
  watch->id = ++next_watch_id;
  watch->fd = fd;
  watch->root = strdup(path);
  watch->is_directory = is_directory;
  watch->recursive = recursive;
  watch->context = jsrt_context_owner(ctx);
  watch->ctx = ctx;
  watch->callback = JS_DupValue(ctx, argv[1]);
  JS_FreeCString(ctx, path);
  if (add_dir_watch(watch, watch->root) != 0) {
    close(fd);
    free(watch->root);
    JS_FreeValue(ctx, watch->callback);
    free(watch);
    return JS_ThrowInternalError(ctx, "unable to watch path");
  }
  if (recursive && is_directory) {
    walk_directories(watch, watch->root);
  }
  if (watch_count == watch_cap) {
    size_t cap = watch_cap != 0 ? watch_cap * 2 : 8;
    fs_watch_t **grown = realloc(watches, cap * sizeof(*grown));
    if (grown == NULL) {
      close(fd);
      free(watch->root);
      free(watch->dirs);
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
    free(watch->root);
    free(watch->dirs);
    JS_FreeValue(ctx, watch->callback);
    free(watch);
    return JS_ThrowInternalError(ctx, "unable to register the watch with epoll");
  }
  return JS_NewInt64(ctx, (int64_t)watch->id);
}

static void close_watch(fs_watch_t *watch, bool unlink_loop) {
  if (unlink_loop) {
    (void)jsrt_loop_remove_fd(jsrt_context_loop(watch->context), watch->fd);
  }
  for (size_t i = 0; i < watch->dir_count; i++) {
    inotify_rm_watch(watch->fd, watch->dirs[i].wd);
    free(watch->dirs[i].path);
  }
  close(watch->fd);
  free(watch->dirs);
  JS_FreeValue(watch->ctx, watch->callback);
  free(watch->root);
  remove_watch(watch);
  free(watch);
}

static JSValue native_watch_close(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  (void)ctx;
  int64_t id = 0;
  if (argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) {
    return JS_UNDEFINED;
  }
  fs_watch_t *watch = find_watch((uint64_t)id);
  if (watch != NULL) {
    close_watch(watch, true);
  }
  return JS_UNDEFINED;
}

static void close_all(jsrt_context_t *context) {
  for (size_t i = watch_count; i > 0; i--) {
    fs_watch_t *watch = watches[i - 1];
    if (watch->context == context) {
      close_watch(watch, true);
    }
  }
}

void jsrt_fs_watch_install(jsrt_context_t *context, JSContext *ctx,
                           JSValueConst native) {
  jsrt_context_add_cleanup(context, (void (*)(void *))close_all, context);
  JS_DefinePropertyValueStr(ctx, native, "watchStart",
                            JS_NewCFunction(ctx, native_watch_start, "watchStart", 3),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, native, "watchClose",
                            JS_NewCFunction(ctx, native_watch_close, "watchClose", 1),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}
