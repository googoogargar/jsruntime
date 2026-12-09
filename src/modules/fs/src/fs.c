/*
 * node:fs C side: POSIX file operations, synchronous and asynchronous.
 *
 * Asynchronous operations run on the fs subproject's dedicated 8-thread I/O
 * pool (never the general pool). Results are delivered on the loop thread and
 * settle a promise created by the native function; the JS layer adds Node's
 * callback/promises shapes, encodings, Stats/Dirent objects and error mapping.
 */
#define _GNU_SOURCE
#include "fs/module.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "context.h"
#include "internal/builtin_module.h"
#include "internal/fs_pool.h"
#include "jsrt/loop.h"
#include "quickjs.h"

extern const uint8_t jsrt_fs_qbc[];
extern const uint32_t jsrt_fs_qbc_size;

typedef enum {
  kOpReadFile,
  kOpWriteFile,
  kOpStat,
  kOpMkdir,
  kOpReaddir,
  kOpUnlink,
  kOpRename,
  kOpAccess,
  kOpRealpath,
} fs_op_t;

typedef struct {
  jsrt_fs_task_t base;
  fs_op_t op;
  JSValue resolve;
  JSValue reject;
  char *path;
  char *path2;
  unsigned char *data;
  size_t data_len;
  int flags; /* append / recursive / lstat / mode */
  mode_t mode;
  /* results */
  unsigned char *out;
  size_t out_len;
  char *out_str;
  struct stat st;
  bool has_stat;
  char **names;
  unsigned char *types;
  size_t name_count;
} fs_task_t;

static const char *error_code(int error) {
  switch (error) {
    case ENOENT:
      return "ENOENT";
    case EACCES:
    case EPERM:
      return "EACCES";
    case EEXIST:
      return "EEXIST";
    case ENOTDIR:
      return "ENOTDIR";
    case EISDIR:
      return "EISDIR";
    case ENOTEMPTY:
      return "ENOTEMPTY";
    case EINVAL:
      return "EINVAL";
    case EMFILE:
    case ENFILE:
      return "EMFILE";
    case ENOSPC:
      return "ENOSPC";
    case EROFS:
      return "EROFS";
    case ELOOP:
      return "ELOOP";
    case ENAMETOOLONG:
      return "ENAMETOOLONG";
    default:
      return "EIO";
  }
}

static const char *op_syscall(fs_op_t op) {
  switch (op) {
    case kOpReadFile:
      return "open";
    case kOpWriteFile:
      return "open";
    case kOpStat:
      return "stat";
    case kOpMkdir:
      return "mkdir";
    case kOpReaddir:
      return "scandir";
    case kOpUnlink:
      return "unlink";
    case kOpRename:
      return "rename";
    case kOpAccess:
      return "access";
    case kOpRealpath:
      return "realpath";
  }
  return "fs";
}

static JSValue create_fs_error(JSContext *ctx, fs_task_t *task) {
  char message[1024];
  snprintf(message, sizeof(message), "%s: %s, %s '%s'", error_code(task->base.error),
           strerror(task->base.error), op_syscall(task->op),
           task->path != NULL ? task->path : "");
  JSValue error = JS_NewError(ctx);
  if (JS_IsException(error)) {
    return error;
  }
  JS_DefinePropertyValueStr(ctx, error, "message", JS_NewString(ctx, message),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "code",
                            JS_NewString(ctx, error_code(task->base.error)),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "errno",
                            JS_NewInt32(ctx, task->base.error),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, error, "syscall",
                            JS_NewString(ctx, op_syscall(task->op)),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  if (task->path != NULL) {
    JS_DefinePropertyValueStr(ctx, error, "path",
                              JS_NewString(ctx, task->path),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  }
  return error;
}

/* ------------------------------------------------------------------------- */
/* Worker-side operations                                                    */
/* ------------------------------------------------------------------------- */

static int read_all(int fd, unsigned char **out, size_t *out_len) {
  struct stat info;
  if (fstat(fd, &info) != 0) {
    return errno;
  }
  size_t size = info.st_size > 0 ? (size_t)info.st_size : 0;
  unsigned char *data = malloc(size + 1);
  if (data == NULL) {
    return ENOMEM;
  }
  size_t done = 0;
  for (;;) {
    if (done == size) {
      /* Growable fallback for files that change size while reading. */
      unsigned char *grown = realloc(data, size * 2 + 64);
      if (grown == NULL) {
        free(data);
        return ENOMEM;
      }
      data = grown;
      size = size * 2 + 64;
    }
    ssize_t n = read(fd, data + done, size - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      int error = errno;
      free(data);
      return error;
    }
    if (n == 0) {
      break;
    }
    done += (size_t)n;
    if (done < size) {
      /* most files are read in one or two passes; continue reading */
    }
    if (done < (size_t)info.st_size && done == size) {
      continue;
    }
    if (done >= (size_t)info.st_size) {
      break;
    }
  }
  *out = data;
  *out_len = done;
  return 0;
}

static void run_read_file(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  int fd = open(task->path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    base->error = errno;
    return;
  }
  base->error = read_all(fd, &task->out, &task->out_len);
  close(fd);
}

static void run_write_file(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  int flags = O_WRONLY | O_CREAT | O_CLOEXEC;
  flags |= task->flags != 0 ? O_APPEND : O_TRUNC;
  int fd = open(task->path, flags, task->mode != 0 ? task->mode : 0666);
  if (fd < 0) {
    base->error = errno;
    return;
  }
  size_t done = 0;
  while (done < task->data_len) {
    ssize_t n = write(fd, task->data + done, task->data_len - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      base->error = errno;
      break;
    }
    done += (size_t)n;
  }
  close(fd);
}

static void run_stat(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  int rc = task->flags != 0 ? lstat(task->path, &task->st) : stat(task->path, &task->st);
  if (rc != 0) {
    base->error = errno;
    return;
  }
  task->has_stat = true;
}

static int make_path_recursive(char *path, mode_t mode) {
  char buffer[4096];
  size_t length = strlen(path);
  if (length >= sizeof(buffer)) {
    return ENAMETOOLONG;
  }
  memcpy(buffer, path, length + 1);
  for (char *cursor = buffer + 1; *cursor != '\0'; cursor++) {
    if (*cursor != '/') {
      continue;
    }
    *cursor = '\0';
    if (mkdir(buffer, mode) != 0 && errno != EEXIST) {
      return errno;
    }
    *cursor = '/';
  }
  if (mkdir(buffer, mode) != 0 && errno != EEXIST) {
    return errno;
  }
  struct stat info;
  if (stat(buffer, &info) == 0 && !S_ISDIR(info.st_mode)) {
    return EEXIST;
  }
  return 0;
}

static void run_mkdir(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (task->flags != 0) {
    base->error = make_path_recursive(task->path, task->mode != 0 ? task->mode : 0777);
    return;
  }
  if (mkdir(task->path, task->mode != 0 ? task->mode : 0777) != 0) {
    base->error = errno;
  }
}

static unsigned char dirent_type(const struct dirent *entry, const char *directory) {
  if (entry->d_type != DT_UNKNOWN) {
    switch (entry->d_type) {
      case DT_REG:
        return 0;
      case DT_DIR:
        return 1;
      case DT_LNK:
        return 2;
      default:
        return 3;
    }
  }
  char full[4096];
  snprintf(full, sizeof(full), "%s/%s", directory, entry->d_name);
  struct stat info;
  if (lstat(full, &info) != 0) {
    return 3;
  }
  if (S_ISREG(info.st_mode)) return 0;
  if (S_ISDIR(info.st_mode)) return 1;
  if (S_ISLNK(info.st_mode)) return 2;
  return 3;
}

static void run_readdir(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  DIR *directory = opendir(task->path);
  if (directory == NULL) {
    base->error = errno;
    return;
  }
  size_t capacity = 16;
  task->names = calloc(capacity, sizeof(char *));
  task->types = calloc(capacity, sizeof(unsigned char));
  if (task->names == NULL || task->types == NULL) {
    closedir(directory);
    base->error = ENOMEM;
    return;
  }
  for (;;) {
    errno = 0;
    struct dirent *entry = readdir(directory);
    if (entry == NULL) {
      if (errno != 0) {
        base->error = errno;
      }
      break;
    }
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
      continue;
    }
    if (task->name_count == capacity) {
      capacity *= 2;
      char **grown_names = realloc(task->names, capacity * sizeof(char *));
      unsigned char *grown_types = realloc(task->types, capacity);
      if (grown_names == NULL || grown_types == NULL) {
        task->names = grown_names != NULL ? grown_names : task->names;
        task->types = grown_types != NULL ? grown_types : task->types;
        base->error = ENOMEM;
        break;
      }
      task->names = grown_names;
      task->types = grown_types;
    }
    task->names[task->name_count] = strdup(entry->d_name);
    if (task->names[task->name_count] == NULL) {
      base->error = ENOMEM;
      break;
    }
    task->types[task->name_count] = dirent_type(entry, task->path);
    task->name_count++;
  }
  closedir(directory);
}

static void run_unlink(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (unlink(task->path) != 0) {
    base->error = errno;
  }
}

static void run_rename(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (rename(task->path, task->path2) != 0) {
    base->error = errno;
  }
}

static void run_access(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (access(task->path, task->flags) != 0) {
    base->error = errno;
  }
}

static void run_realpath(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  char *resolved = realpath(task->path, NULL);
  if (resolved == NULL) {
    base->error = errno;
    return;
  }
  task->out_str = resolved;
}

/* ------------------------------------------------------------------------- */
/* Result construction (loop thread)                                         */
/* ------------------------------------------------------------------------- */

static JSValue build_result(JSContext *ctx, fs_task_t *task) {
  switch (task->op) {
    case kOpReadFile: {
      JSValue buffer = JS_NewArrayBufferCopy(ctx, task->out, task->out_len);
      return buffer;
    }
    case kOpWriteFile:
    case kOpMkdir:
    case kOpUnlink:
    case kOpRename:
    case kOpAccess:
      return JS_UNDEFINED;
    case kOpStat: {
      JSValue stats = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, stats, "dev", JS_NewFloat64(ctx, (double)task->st.st_dev));
      JS_SetPropertyStr(ctx, stats, "mode", JS_NewInt32(ctx, (int)task->st.st_mode));
      JS_SetPropertyStr(ctx, stats, "nlink", JS_NewFloat64(ctx, (double)task->st.st_nlink));
      JS_SetPropertyStr(ctx, stats, "uid", JS_NewInt32(ctx, (int)task->st.st_uid));
      JS_SetPropertyStr(ctx, stats, "gid", JS_NewInt32(ctx, (int)task->st.st_gid));
      JS_SetPropertyStr(ctx, stats, "rdev", JS_NewFloat64(ctx, (double)task->st.st_rdev));
      JS_SetPropertyStr(ctx, stats, "ino", JS_NewFloat64(ctx, (double)task->st.st_ino));
      JS_SetPropertyStr(ctx, stats, "size", JS_NewFloat64(ctx, (double)task->st.st_size));
      JS_SetPropertyStr(ctx, stats, "blksize", JS_NewFloat64(ctx, (double)task->st.st_blksize));
      JS_SetPropertyStr(ctx, stats, "blocks", JS_NewFloat64(ctx, (double)task->st.st_blocks));
      JS_SetPropertyStr(ctx, stats, "atimeMs", JS_NewFloat64(ctx, (double)task->st.st_atim.tv_sec * 1000.0 + task->st.st_atim.tv_nsec / 1000000.0));
      JS_SetPropertyStr(ctx, stats, "mtimeMs", JS_NewFloat64(ctx, (double)task->st.st_mtim.tv_sec * 1000.0 + task->st.st_mtim.tv_nsec / 1000000.0));
      JS_SetPropertyStr(ctx, stats, "ctimeMs", JS_NewFloat64(ctx, (double)task->st.st_ctim.tv_sec * 1000.0 + task->st.st_ctim.tv_nsec / 1000000.0));
      JS_SetPropertyStr(ctx, stats, "birthtimeMs", JS_NewFloat64(ctx, (double)task->st.st_ctim.tv_sec * 1000.0 + task->st.st_ctim.tv_nsec / 1000000.0));
      return stats;
    }
    case kOpReaddir: {
      JSValue entries = JS_NewArray(ctx);
      for (size_t i = 0; i < task->name_count; i++) {
        JSValue entry = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, entry, "name", JS_NewString(ctx, task->names[i]));
        JS_SetPropertyStr(ctx, entry, "type", JS_NewInt32(ctx, task->types[i]));
        JS_SetPropertyUint32(ctx, entries, (uint32_t)i, entry);
      }
      return entries;
    }
    case kOpRealpath:
      return JS_NewString(ctx, task->out_str != NULL ? task->out_str : "");
  }
  return JS_UNDEFINED;
}

static void free_task(fs_task_t *task) {
  free(task->path);
  free(task->path2);
  free(task->data);
  free(task->out);
  free(task->out_str);
  if (task->names != NULL) {
    for (size_t i = 0; i < task->name_count; i++) {
      free(task->names[i]);
    }
    free(task->names);
  }
  free(task->types);
  free(task);
}

static void async_complete(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  JSContext *ctx = jsrt_context_js(task->base.context);
  if (task->base.error != 0) {
    JSValue error = create_fs_error(ctx, task);
    JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &error);
    JS_FreeValue(ctx, rejected);
    JS_FreeValue(ctx, error);
  } else {
    JSValue result = build_result(ctx, task);
    if (JS_IsException(result)) {
      JSValue exception = JS_GetException(ctx);
      JSValue rejected = JS_Call(ctx, task->reject, JS_UNDEFINED, 1, &exception);
      JS_FreeValue(ctx, rejected);
      JS_FreeValue(ctx, exception);
    } else {
      JSValue resolved = JS_Call(ctx, task->resolve, JS_UNDEFINED, 1, &result);
      JS_FreeValue(ctx, resolved);
      JS_FreeValue(ctx, result);
    }
  }
  JS_FreeValue(ctx, task->resolve);
  JS_FreeValue(ctx, task->reject);
  free_task(task);
}

/* ------------------------------------------------------------------------- */
/* Argument helpers                                                          */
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

static int dup_bytes(JSContext *ctx, JSValueConst value, unsigned char **out,
                     size_t *out_len) {
  size_t byte_offset = 0;
  size_t byte_length = 0;
  size_t bytes_per_element = 0;
  JSValue buffer = JS_GetTypedArrayBuffer(ctx, value, &byte_offset, &byte_length,
                                          &bytes_per_element);
  const uint8_t *base = NULL;
  size_t total = 0;
  if (JS_IsException(buffer)) {
    JS_FreeValue(ctx, buffer);
    base = JS_GetArrayBuffer(ctx, &total, value);
    if (base == NULL) {
      return -1;
    }
    unsigned char *copy = malloc(total + 1);
    if (copy == NULL) {
      return -1;
    }
    memcpy(copy, base, total);
    *out = copy;
    *out_len = total;
    return 0;
  }
  base = JS_GetArrayBuffer(ctx, &total, buffer);
  JS_FreeValue(ctx, buffer);
  if (base == NULL) {
    return -1;
  }
  unsigned char *copy = malloc(byte_length + 1);
  if (copy == NULL) {
    return -1;
  }
  memcpy(copy, base + byte_offset, byte_length);
  *out = copy;
  *out_len = byte_length;
  return 0;
}

static fs_task_t *new_task(jsrt_context_t *context, fs_op_t op) {
  fs_task_t *task = calloc(1, sizeof(*task));
  if (task == NULL) {
    return NULL;
  }
  task->base.context = context;
  task->op = op;
  return task;
}

static JSValue run_sync(JSContext *ctx, fs_task_t *task) {
  task->base.run(&task->base);
  if (task->base.error != 0) {
    JSValue error = create_fs_error(ctx, task);
    free_task(task);
    return JS_Throw(ctx, error);
  }
  JSValue result = build_result(ctx, task);
  free_task(task);
  return result;
}

static JSValue start_async(JSContext *ctx, fs_task_t *task) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free_task(task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  task->base.complete = async_complete;
  if (jsrt_fs_pool_submit(task->base.context, &task->base) != 0) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    free_task(task);
    return JS_ThrowInternalError(ctx, "fs I/O pool is not available");
  }
  return promise;
}

/* ------------------------------------------------------------------------- */
/* Native functions                                                          */
/* ------------------------------------------------------------------------- */

static JSValue native_read_file_sync(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "readFileSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpReadFile);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_read_file;
  return run_sync(ctx, task);
}

static JSValue native_read_file(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "readFile requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpReadFile);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_read_file;
  return start_async(ctx, task);
}

static JSValue native_write_file_sync(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "writeFileSync requires (path, data)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpWriteFile);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = argc >= 3 && JS_ToBool(ctx, argv[2]) != 0;
  task->base.run = run_write_file;
  if (dup_bytes(ctx, argv[1], &task->data, &task->data_len) != 0) {
    free_task(task);
    return JS_ThrowTypeError(ctx, "writeFileSync data must be a Buffer");
  }
  return run_sync(ctx, task);
}

static JSValue native_write_file(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "writeFile requires (path, data)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpWriteFile);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = argc >= 3 && JS_ToBool(ctx, argv[2]) != 0;
  task->base.run = run_write_file;
  if (dup_bytes(ctx, argv[1], &task->data, &task->data_len) != 0) {
    free_task(task);
    return JS_ThrowTypeError(ctx, "writeFile data must be a Buffer");
  }
  return start_async(ctx, task);
}

static JSValue native_stat_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "statSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpStat);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;
  task->base.run = run_stat;
  return run_sync(ctx, task);
}

static JSValue native_stat(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "stat requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpStat);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;
  task->base.run = run_stat;
  return start_async(ctx, task);
}

static JSValue native_mkdir_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "mkdirSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpMkdir);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;
  task->base.run = run_mkdir;
  return run_sync(ctx, task);
}

static JSValue native_mkdir(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "mkdir requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpMkdir);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = argc >= 2 && JS_ToBool(ctx, argv[1]) != 0;
  task->base.run = run_mkdir;
  return start_async(ctx, task);
}

static JSValue native_readdir_sync(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "readdirSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpReaddir);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_readdir;
  return run_sync(ctx, task);
}

static JSValue native_readdir(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "readdir requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpReaddir);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_readdir;
  return start_async(ctx, task);
}

static JSValue native_unlink_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "unlinkSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpUnlink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_unlink;
  return run_sync(ctx, task);
}

static JSValue native_unlink(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "unlink requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpUnlink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_unlink;
  return start_async(ctx, task);
}

static JSValue native_rename_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "renameSync requires (oldPath, newPath)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRename);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  task->base.run = run_rename;
  return run_sync(ctx, task);
}

static JSValue native_rename(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "rename requires (oldPath, newPath)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRename);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  task->base.run = run_rename;
  return start_async(ctx, task);
}

static JSValue native_access_sync(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "accessSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpAccess);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  int32_t mode = F_OK;
  if (argc >= 2) {
    JS_ToInt32(ctx, &mode, argv[1]);
  }
  task->flags = mode;
  task->base.run = run_access;
  return run_sync(ctx, task);
}

static JSValue native_access(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "access requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpAccess);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  int32_t mode = F_OK;
  if (argc >= 2) {
    JS_ToInt32(ctx, &mode, argv[1]);
  }
  task->flags = mode;
  task->base.run = run_access;
  return start_async(ctx, task);
}

static JSValue native_realpath_sync(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "realpathSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRealpath);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_realpath;
  return run_sync(ctx, task);
}

static JSValue native_realpath(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "realpath requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRealpath);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_realpath;
  return start_async(ctx, task);
}

static void define_native(JSContext *ctx, JSValueConst native, const char *name,
                          JSCFunction *function, int length) {
  JS_DefinePropertyValueStr(ctx, native, name,
                            JS_NewCFunction(ctx, function, name, length),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

int jsrt_fs_install(jsrt_context_t *context) {
  if (jsrt_fs_pool_install(context) != 0) {
    return -1;
  }
  JSContext *ctx = jsrt_context_js(context);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue native = JS_NewObject(ctx);
  if (JS_IsException(native)) {
    JS_FreeValue(ctx, global);
    return -1;
  }
  define_native(ctx, native, "readFileSync", native_read_file_sync, 1);
  define_native(ctx, native, "readFile", native_read_file, 1);
  define_native(ctx, native, "writeFileSync", native_write_file_sync, 3);
  define_native(ctx, native, "writeFile", native_write_file, 3);
  define_native(ctx, native, "statSync", native_stat_sync, 2);
  define_native(ctx, native, "stat", native_stat, 2);
  define_native(ctx, native, "mkdirSync", native_mkdir_sync, 2);
  define_native(ctx, native, "mkdir", native_mkdir, 2);
  define_native(ctx, native, "readdirSync", native_readdir_sync, 1);
  define_native(ctx, native, "readdir", native_readdir, 1);
  define_native(ctx, native, "unlinkSync", native_unlink_sync, 1);
  define_native(ctx, native, "unlink", native_unlink, 1);
  define_native(ctx, native, "renameSync", native_rename_sync, 2);
  define_native(ctx, native, "rename", native_rename, 2);
  define_native(ctx, native, "accessSync", native_access_sync, 2);
  define_native(ctx, native, "access", native_access, 2);
  define_native(ctx, native, "realpathSync", native_realpath_sync, 1);
  define_native(ctx, native, "realpath", native_realpath, 1);
  JS_DefinePropertyValueStr(ctx, global, "__jsrt_fs", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);

  return jsrt_builtin_module_register(context, "node:fs", jsrt_fs_qbc,
                                      jsrt_fs_qbc_size);
}
