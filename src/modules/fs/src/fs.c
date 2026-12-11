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
#include "fs/internal/fs_watch.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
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
  kOpOpen,
  kOpClose,
  kOpRead,
  kOpWrite,
  kOpFstat,
  kOpFsync,
  kOpCopyFile,
  kOpChmod,
  kOpTruncate,
  kOpMkdtemp,
  kOpSymlink,
  kOpReadlink,
  kOpLink,
  kOpUtimes,
  kOpLutimes,
  kOpChown,
  kOpLchown,
  kOpFchown,
  kOpFchmod,
  kOpFtruncate,
  kOpStatfs,
  kOpFutimes,
  kOpRm,
  kOpRmdir,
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
  int fd;
  int64_t position;
  double atime;
  double mtime;
  int uid;
  int gid;
  struct statfs fs_stats;
  JSValue buffer;
  size_t offset;
  size_t length;
  ssize_t result_size;
  int result_fd;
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
    case kOpOpen:
      return "open";
    case kOpClose:
      return "close";
    case kOpRead:
      return "read";
    case kOpWrite:
      return "write";
    case kOpFstat:
      return "fstat";
    case kOpFsync:
      return "fsync";
    case kOpCopyFile:
      return "copyfile";
    case kOpChmod:
      return "chmod";
    case kOpTruncate:
      return "truncate";
    case kOpMkdtemp:
      return "mkdtemp";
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
      case DT_FIFO:
        return 3;
      case DT_SOCK:
        return 4;
      case DT_CHR:
        return 5;
      case DT_BLK:
        return 6;
      default:
        return 7;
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
  if (S_ISFIFO(info.st_mode)) return 3;
  if (S_ISSOCK(info.st_mode)) return 4;
  if (S_ISCHR(info.st_mode)) return 5;
  if (S_ISBLK(info.st_mode)) return 6;
  return 7;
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

static int remove_tree(const char *path, bool recursive, bool force) {
  struct stat info;
  if (lstat(path, &info) != 0) {
    return force && errno == ENOENT ? 0 : -1;
  }
  if (S_ISDIR(info.st_mode) && !S_ISLNK(info.st_mode)) {
    if (!recursive) {
      errno = EISDIR;
      return -1;
    }
    DIR *directory = opendir(path);
    if (directory == NULL) {
      return force && errno == ENOENT ? 0 : -1;
    }
    struct dirent *entry;
    int result = 0;
    while ((entry = readdir(directory)) != NULL) {
      if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
        continue;
      }
      size_t length = strlen(path) + strlen(entry->d_name) + 2;
      char *child = malloc(length);
      if (child == NULL) {
        errno = ENOMEM;
        result = -1;
        break;
      }
      snprintf(child, length, "%s/%s", path, entry->d_name);
      int child_result = remove_tree(child, recursive, force);
      free(child);
      if (child_result != 0) {
        result = -1;
        break;
      }
    }
    closedir(directory);
    if (result != 0) {
      return -1;
    }
    if (rmdir(path) != 0) {
      return force && errno == ENOENT ? 0 : -1;
    }
    return 0;
  }
  if (unlink(path) != 0) {
    return force && errno == ENOENT ? 0 : -1;
  }
  return 0;
}

static void run_rmdir(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (rmdir(task->path) != 0) {
    base->error = errno;
  }
}

static void run_rm(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (remove_tree(task->path, (task->flags & 1) != 0,
                  (task->flags & 2) != 0) != 0) {
    base->error = errno;
  }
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


static void run_symlink(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (symlink(task->path, task->path2) != 0) {
    base->error = errno;
  }
}

static void run_readlink(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  char buffer[4096];
  ssize_t length = readlink(task->path, buffer, sizeof(buffer) - 1);
  if (length < 0) {
    base->error = errno;
    return;
  }
  buffer[length] = '\0';
  task->out_str = strdup(buffer);
}

static void run_link(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (link(task->path, task->path2) != 0) {
    base->error = errno;
  }
}

static void fill_times(const fs_task_t *task, struct timespec times[2]) {
  times[0].tv_sec = (time_t)task->atime;
  times[0].tv_nsec = (long)((task->atime - (double)times[0].tv_sec) * 1e9);
  times[1].tv_sec = (time_t)task->mtime;
  times[1].tv_nsec = (long)((task->mtime - (double)times[1].tv_sec) * 1e9);
}

static void run_utimes(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  struct timespec times[2];
  fill_times(task, times);
  if (utimensat(AT_FDCWD, task->path, times, 0) != 0) {
    base->error = errno;
  }
}

static void run_lutimes(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  struct timespec times[2];
  fill_times(task, times);
  if (utimensat(AT_FDCWD, task->path, times, AT_SYMLINK_NOFOLLOW) != 0) {
    base->error = errno;
  }
}

static void run_chown(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (chown(task->path, (uid_t)task->uid, (gid_t)task->gid) != 0) {
    base->error = errno;
  }
}

static void run_lchown(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (lchown(task->path, (uid_t)task->uid, (gid_t)task->gid) != 0) {
    base->error = errno;
  }
}

static void run_fchown(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (fchown(task->fd, (uid_t)task->uid, (gid_t)task->gid) != 0) {
    base->error = errno;
  }
}

static void run_fchmod(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (fchmod(task->fd, task->mode) != 0) {
    base->error = errno;
  }
}

static void run_futimes(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  struct timespec times[2];
  fill_times(task, times);
  if (futimens(task->fd, times) != 0) {
    base->error = errno;
  }
}

static void run_statfs(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (statfs(task->path, &task->fs_stats) != 0) {
    base->error = errno;
  }
}

static void run_ftruncate(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (ftruncate(task->fd, (off_t)task->length) != 0) {
    base->error = errno;
  }
}

/* ------------------------------------------------------------------------- */
/* Result construction (loop thread)                                         */
/* ------------------------------------------------------------------------- */

static JSValue stat_to_object(JSContext *ctx, const struct stat *st) {
  JSValue stats = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, stats, "dev", JS_NewFloat64(ctx, (double)st->st_dev));
  JS_SetPropertyStr(ctx, stats, "mode", JS_NewInt32(ctx, (int)st->st_mode));
  JS_SetPropertyStr(ctx, stats, "nlink", JS_NewFloat64(ctx, (double)st->st_nlink));
  JS_SetPropertyStr(ctx, stats, "uid", JS_NewInt32(ctx, (int)st->st_uid));
  JS_SetPropertyStr(ctx, stats, "gid", JS_NewInt32(ctx, (int)st->st_gid));
  JS_SetPropertyStr(ctx, stats, "rdev", JS_NewFloat64(ctx, (double)st->st_rdev));
  JS_SetPropertyStr(ctx, stats, "ino", JS_NewFloat64(ctx, (double)st->st_ino));
  JS_SetPropertyStr(ctx, stats, "size", JS_NewFloat64(ctx, (double)st->st_size));
  JS_SetPropertyStr(ctx, stats, "blksize", JS_NewFloat64(ctx, (double)st->st_blksize));
  JS_SetPropertyStr(ctx, stats, "blocks", JS_NewFloat64(ctx, (double)st->st_blocks));
  JS_SetPropertyStr(ctx, stats, "atimeMs", JS_NewFloat64(ctx, (double)st->st_atim.tv_sec * 1000.0 + st->st_atim.tv_nsec / 1000000.0));
  JS_SetPropertyStr(ctx, stats, "mtimeMs", JS_NewFloat64(ctx, (double)st->st_mtim.tv_sec * 1000.0 + st->st_mtim.tv_nsec / 1000000.0));
  JS_SetPropertyStr(ctx, stats, "ctimeMs", JS_NewFloat64(ctx, (double)st->st_ctim.tv_sec * 1000.0 + st->st_ctim.tv_nsec / 1000000.0));
  JS_SetPropertyStr(ctx, stats, "birthtimeMs", JS_NewFloat64(ctx, (double)st->st_ctim.tv_sec * 1000.0 + st->st_ctim.tv_nsec / 1000000.0));
  return stats;
}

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
    case kOpStat:
    case kOpFstat:
      return stat_to_object(ctx, &task->st);
    case kOpOpen:
      return JS_NewInt32(ctx, task->result_fd);
    case kOpClose:
    case kOpFsync:
    case kOpCopyFile:
    case kOpChmod:
    case kOpTruncate:
      return JS_UNDEFINED;
    case kOpRead: {
      size_t byte_offset = 0;
      size_t byte_length = 0;
      size_t bytes_per_element = 0;
      JSValue buffer = JS_GetTypedArrayBuffer(ctx, task->buffer, &byte_offset,
                                              &byte_length, &bytes_per_element);
      if (JS_IsException(buffer)) {
        JS_FreeValue(ctx, buffer);
        return JS_ThrowTypeError(ctx, "read buffer must be a typed array");
      }
      size_t total = 0;
      uint8_t *base = JS_GetArrayBuffer(ctx, &total, buffer);
      JS_FreeValue(ctx, buffer);
      if (base != NULL && task->out != NULL && task->result_size > 0) {
        size_t available = byte_length > task->offset ? byte_length - task->offset : 0;
        size_t count = (size_t)task->result_size < available ? (size_t)task->result_size : available;
        memcpy(base + byte_offset + task->offset, task->out, count);
      }
      return JS_NewInt64(ctx, (int64_t)task->result_size);
    }
    case kOpWrite:
      return JS_NewInt64(ctx, (int64_t)task->result_size);
    case kOpStatfs: {
      JSValue stats = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, stats, "type", JS_NewFloat64(ctx, (double)task->fs_stats.f_type));
      JS_SetPropertyStr(ctx, stats, "bsize", JS_NewFloat64(ctx, (double)task->fs_stats.f_bsize));
      JS_SetPropertyStr(ctx, stats, "blocks", JS_NewFloat64(ctx, (double)task->fs_stats.f_blocks));
      JS_SetPropertyStr(ctx, stats, "bfree", JS_NewFloat64(ctx, (double)task->fs_stats.f_bfree));
      JS_SetPropertyStr(ctx, stats, "bavail", JS_NewFloat64(ctx, (double)task->fs_stats.f_bavail));
      JS_SetPropertyStr(ctx, stats, "files", JS_NewFloat64(ctx, (double)task->fs_stats.f_files));
      JS_SetPropertyStr(ctx, stats, "ffree", JS_NewFloat64(ctx, (double)task->fs_stats.f_ffree));
      return stats;
    }
    case kOpMkdtemp:
    case kOpReadlink:
      return JS_NewString(ctx, task->out_str != NULL ? task->out_str : "");
    case kOpSymlink:
    case kOpLink:
    case kOpUtimes:
    case kOpLutimes:
    case kOpChown:
    case kOpLchown:
    case kOpFchown:
    case kOpFchmod:
    case kOpFtruncate:
    case kOpFutimes:
      return JS_UNDEFINED;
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

static void free_task(JSContext *ctx, fs_task_t *task) {
  if (!JS_IsUndefined(task->buffer)) {
    JS_FreeValue(ctx, task->buffer);
  }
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
  free_task(ctx, task);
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
  task->buffer = JS_UNDEFINED;
  return task;
}

static JSValue run_sync(JSContext *ctx, fs_task_t *task) {
  task->base.run(&task->base);
  if (task->base.error != 0) {
    JSValue error = create_fs_error(ctx, task);
    free_task(ctx, task);
    return JS_Throw(ctx, error);
  }
  JSValue result = build_result(ctx, task);
  free_task(ctx, task);
  return result;
}

static JSValue start_async(JSContext *ctx, fs_task_t *task) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    free_task(ctx, task);
    return promise;
  }
  task->resolve = funcs[0];
  task->reject = funcs[1];
  task->base.complete = async_complete;
  if (jsrt_fs_pool_submit(task->base.context, &task->base) != 0) {
    JS_FreeValue(ctx, task->resolve);
    JS_FreeValue(ctx, task->reject);
    free_task(ctx, task);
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
    free_task(ctx, task);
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
    free_task(ctx, task);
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

static JSValue native_rmdir_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "rmdirSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRmdir);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_rmdir;
  return run_sync(ctx, task);
}

static JSValue native_rmdir(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "rmdir requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRmdir);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_rmdir;
  return start_async(ctx, task);
}

static JSValue native_rm_sync(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "rmSync requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRm);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = 0;
  if (argc >= 2 && JS_ToBool(ctx, argv[1]) != 0) task->flags |= 1;
  if (argc >= 3 && JS_ToBool(ctx, argv[2]) != 0) task->flags |= 2;
  task->base.run = run_rm;
  return run_sync(ctx, task);
}

static JSValue native_rm(JSContext *ctx, JSValueConst this_val, int argc,
                         JSValueConst *argv) {
  (void)this_val;
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "rm requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRm);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->flags = 0;
  if (argc >= 2 && JS_ToBool(ctx, argv[1]) != 0) task->flags |= 1;
  if (argc >= 3 && JS_ToBool(ctx, argv[2]) != 0) task->flags |= 2;
  task->base.run = run_rm;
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


/* ------------------------------------------------------------------------- */
/* Descriptor, copy, metadata and temp-directory operations                  */
/* ------------------------------------------------------------------------- */

static void run_open(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  int fd = open(task->path, task->flags, task->mode != 0 ? task->mode : 0666);
  if (fd < 0) {
    base->error = errno;
    return;
  }
  task->result_fd = fd;
}

static void run_close(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (close(task->fd) != 0) {
    base->error = errno;
  }
}

static void run_read(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  unsigned char *buffer = malloc(task->length != 0 ? task->length : 1);
  if (buffer == NULL) {
    base->error = ENOMEM;
    return;
  }
  ssize_t n;
  if (task->position >= 0) {
    n = pread(task->fd, buffer, task->length, (off_t)task->position);
  } else {
    n = read(task->fd, buffer, task->length);
  }
  if (n < 0) {
    base->error = errno;
    free(buffer);
    return;
  }
  task->out = buffer;
  task->out_len = (size_t)n;
  task->result_size = n;
}

static void run_write(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  ssize_t written;
  if (task->position >= 0) {
    written = pwrite(task->fd, task->data, task->data_len, (off_t)task->position);
  } else {
    written = write(task->fd, task->data, task->data_len);
  }
  if (written < 0) {
    base->error = errno;
    return;
  }
  task->result_size = written;
}

static void run_fstat(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (fstat(task->fd, &task->st) != 0) {
    base->error = errno;
    return;
  }
  task->has_stat = true;
}

static void run_fsync(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (fsync(task->fd) != 0) {
    base->error = errno;
  }
}

static void run_copy_file(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  int source = open(task->path, O_RDONLY | O_CLOEXEC);
  if (source < 0) {
    base->error = errno;
    return;
  }
  int flags = O_WRONLY | O_CREAT | O_CLOEXEC | O_TRUNC;
  if ((task->flags & 1) != 0) {
    flags |= O_EXCL;
  }
  int destination = open(task->path2, flags, 0666);
  if (destination < 0) {
    base->error = errno;
    close(source);
    return;
  }
  unsigned char buffer[65536];
  for (;;) {
    ssize_t n = read(source, buffer, sizeof(buffer));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      base->error = errno;
      break;
    }
    if (n == 0) {
      break;
    }
    size_t done = 0;
    while (done < (size_t)n) {
      ssize_t written = write(destination, buffer + done, (size_t)n - done);
      if (written < 0) {
        if (errno == EINTR) {
          continue;
        }
        base->error = errno;
        break;
      }
      done += (size_t)written;
    }
    if (base->error != 0) {
      break;
    }
  }
  close(source);
  close(destination);
}

static void run_chmod(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (chmod(task->path, task->mode) != 0) {
    base->error = errno;
  }
}

static void run_truncate(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  if (truncate(task->path, (off_t)task->length) != 0) {
    base->error = errno;
  }
}

static void run_mkdtemp(jsrt_fs_task_t *base) {
  fs_task_t *task = (fs_task_t *)base;
  size_t length = strlen(task->path) + 8;
  char *template = malloc(length);
  if (template == NULL) {
    base->error = ENOMEM;
    return;
  }
  snprintf(template, length, "%sXXXXXX", task->path);
  char *created = mkdtemp(template);
  if (created == NULL) {
    base->error = errno;
    free(template);
    return;
  }
  task->out_str = strdup(created);
  free(template);
}

/* ------------------------------------------------------------------------- */
/* Native functions for the descriptor/copy/metadata operations              */
/* ------------------------------------------------------------------------- */

static int dup_region(JSContext *ctx, JSValueConst value, size_t offset,
                      size_t length, unsigned char **out, size_t *out_len) {
  size_t byte_offset = 0;
  size_t byte_length = 0;
  size_t bytes_per_element = 0;
  JSValue buffer = JS_GetTypedArrayBuffer(ctx, value, &byte_offset, &byte_length,
                                          &bytes_per_element);
  if (JS_IsException(buffer)) {
    JS_FreeValue(ctx, buffer);
    return -1;
  }
  size_t total = 0;
  uint8_t *base = JS_GetArrayBuffer(ctx, &total, buffer);
  JS_FreeValue(ctx, buffer);
  if (base == NULL) {
    return -1;
  }
  if (offset > byte_length) {
    offset = byte_length;
  }
  size_t available = byte_length - offset;
  size_t count = length < available ? length : available;
  unsigned char *copy = malloc(count + 1);
  if (copy == NULL) {
    return -1;
  }
  memcpy(copy, base + byte_offset + offset, count);
  *out = copy;
  *out_len = count;
  return 0;
}

static JSValue open_common(JSContext *ctx, int argc, JSValueConst *argv,
                           bool async_mode) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "open requires a path");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpOpen);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  int32_t flags = O_RDONLY;
  if (argc >= 2) {
    JS_ToInt32(ctx, &flags, argv[1]);
  }
  task->flags = flags;
  int32_t mode = 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &mode, argv[2]);
  }
  task->mode = (mode_t)mode;
  task->base.run = run_open;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue close_common(JSContext *ctx, int argc, JSValueConst *argv,
                            bool async_mode) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "close requires a file descriptor");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpClose);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  int32_t fd = -1;
  JS_ToInt32(ctx, &fd, argv[0]);
  task->fd = fd;
  task->base.run = run_close;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue read_common(JSContext *ctx, int argc, JSValueConst *argv,
                           bool async_mode) {
  if (argc < 5) {
    return JS_ThrowTypeError(ctx, "read requires (fd, buffer, offset, length, position)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpRead);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  int32_t fd = -1;
  JS_ToInt32(ctx, &fd, argv[0]);
  task->fd = fd;
  task->buffer = JS_DupValue(ctx, argv[1]);
  int32_t offset = 0;
  JS_ToInt32(ctx, &offset, argv[2]);
  task->offset = (size_t)(offset < 0 ? 0 : offset);
  int32_t length = 0;
  JS_ToInt32(ctx, &length, argv[3]);
  task->length = (size_t)(length < 0 ? 0 : length);
  int64_t position = -1;
  if (!JS_IsNull(argv[4]) && !JS_IsUndefined(argv[4])) {
    JS_ToInt64(ctx, &position, argv[4]);
  }
  task->position = position;
  task->base.run = run_read;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue write_common(JSContext *ctx, int argc, JSValueConst *argv,
                            bool async_mode) {
  if (argc < 5) {
    return JS_ThrowTypeError(ctx, "write requires (fd, buffer, offset, length, position)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpWrite);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  int32_t fd = -1;
  JS_ToInt32(ctx, &fd, argv[0]);
  task->fd = fd;
  int32_t offset = 0;
  JS_ToInt32(ctx, &offset, argv[2]);
  int32_t length = 0;
  JS_ToInt32(ctx, &length, argv[3]);
  if (dup_region(ctx, argv[1], (size_t)(offset < 0 ? 0 : offset),
                 (size_t)(length < 0 ? 0 : length), &task->data,
                 &task->data_len) != 0) {
    free_task(ctx, task);
    return JS_ThrowTypeError(ctx, "write buffer must be a typed array");
  }
  int64_t position = -1;
  if (!JS_IsNull(argv[4]) && !JS_IsUndefined(argv[4])) {
    JS_ToInt64(ctx, &position, argv[4]);
  }
  task->position = position;
  task->base.run = run_write;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue fstat_common(JSContext *ctx, int argc, JSValueConst *argv,
                            bool async_mode) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "fstat requires a file descriptor");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFstat);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  int32_t fd = -1;
  JS_ToInt32(ctx, &fd, argv[0]);
  task->fd = fd;
  task->base.run = run_fstat;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue fsync_common(JSContext *ctx, int argc, JSValueConst *argv,
                            bool async_mode) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "fsync requires a file descriptor");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFsync);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  int32_t fd = -1;
  JS_ToInt32(ctx, &fd, argv[0]);
  task->fd = fd;
  task->base.run = run_fsync;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue copy_file_common(JSContext *ctx, int argc, JSValueConst *argv,
                                bool async_mode) {
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "copyFile requires (src, dest)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpCopyFile);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  int32_t flags = 0;
  if (argc >= 3) {
    JS_ToInt32(ctx, &flags, argv[2]);
  }
  task->flags = flags;
  task->base.run = run_copy_file;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue chmod_common(JSContext *ctx, int argc, JSValueConst *argv,
                            bool async_mode) {
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "chmod requires (path, mode)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpChmod);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  int32_t mode = 0;
  JS_ToInt32(ctx, &mode, argv[1]);
  task->mode = (mode_t)mode;
  task->base.run = run_chmod;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue truncate_common(JSContext *ctx, int argc, JSValueConst *argv,
                               bool async_mode) {
  if (argc < 2) {
    return JS_ThrowTypeError(ctx, "truncate requires (path, length)");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpTruncate);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  int64_t length = 0;
  JS_ToInt64(ctx, &length, argv[1]);
  task->length = (size_t)(length < 0 ? 0 : length);
  task->base.run = run_truncate;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

static JSValue mkdtemp_common(JSContext *ctx, int argc, JSValueConst *argv,
                              bool async_mode) {
  if (argc < 1) {
    return JS_ThrowTypeError(ctx, "mkdtemp requires a prefix");
  }
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpMkdtemp);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_mkdtemp;
  return async_mode ? start_async(ctx, task) : run_sync(ctx, task);
}

#define DEFINE_PAIR(name, common)                                            \
  static JSValue native_##name##_sync(JSContext *ctx, JSValueConst this_val, \
                                      int argc, JSValueConst *argv) {        \
    (void)this_val;                                                          \
    return common(ctx, argc, argv, false);                                   \
  }                                                                          \
  static JSValue native_##name(JSContext *ctx, JSValueConst this_val,        \
                               int argc, JSValueConst *argv) {               \
    (void)this_val;                                                          \
    return common(ctx, argc, argv, true);                                    \
  }

DEFINE_PAIR(open, open_common)
DEFINE_PAIR(close, close_common)
DEFINE_PAIR(read, read_common)
DEFINE_PAIR(write, write_common)
DEFINE_PAIR(fstat, fstat_common)
DEFINE_PAIR(fsync, fsync_common)
DEFINE_PAIR(copy_file, copy_file_common)
DEFINE_PAIR(chmod, chmod_common)
DEFINE_PAIR(truncate, truncate_common)
DEFINE_PAIR(mkdtemp, mkdtemp_common)

static void define_native(JSContext *ctx, JSValueConst native, const char *name,
                          JSCFunction *function, int length) {
  JS_DefinePropertyValueStr(ctx, native, name,
                            JS_NewCFunction(ctx, function, name, length),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}


static double js_time_seconds(JSContext *ctx, JSValueConst value) {
  if (JS_IsNumber(value)) {
    double number = 0;
    JS_ToFloat64(ctx, &number, value);
    return number;
  }
  JSValue getter = JS_GetPropertyStr(ctx, value, "getTime");
  if (JS_IsFunction(ctx, getter)) {
    JSValue result = JS_Call(ctx, getter, value, 0, NULL);
    JS_FreeValue(ctx, getter);
    double ms = 0;
    JS_ToFloat64(ctx, &ms, result);
    JS_FreeValue(ctx, result);
    return ms / 1000.0;
  }
  JS_FreeValue(ctx, getter);
  return 0;
}

static JSValue native_symlink_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpSymlink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  task->base.run = run_symlink;
  return run_sync(ctx, task);
}

static JSValue native_symlink(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpSymlink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  task->base.run = run_symlink;
  return start_async(ctx, task);
}

static JSValue native_futimes_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFutimes);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  task->atime = js_time_seconds(ctx, argv[1]);
  task->mtime = js_time_seconds(ctx, argv[2]);
  task->base.run = run_futimes;
  return run_sync(ctx, task);
}

static JSValue native_futimes(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFutimes);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  task->atime = js_time_seconds(ctx, argv[1]);
  task->mtime = js_time_seconds(ctx, argv[2]);
  task->base.run = run_futimes;
  return start_async(ctx, task);
}

static JSValue native_statfs_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpStatfs);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_statfs;
  return run_sync(ctx, task);
}

static JSValue native_statfs(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpStatfs);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_statfs;
  return start_async(ctx, task);
}

static JSValue native_readlink_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpReadlink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_readlink;
  return run_sync(ctx, task);
}

static JSValue native_readlink(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpReadlink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->base.run = run_readlink;
  return start_async(ctx, task);
}

static JSValue native_link_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpLink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  task->base.run = run_link;
  return run_sync(ctx, task);
}

static JSValue native_link(JSContext *ctx, JSValueConst this_val, int argc,
                           JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpLink);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  task->path2 = dup_string(ctx, argv[1]);
  task->base.run = run_link;
  return start_async(ctx, task);
}

static void fill_time_fields(JSContext *ctx, fs_task_t *task, JSValueConst *argv,
                             int offset) {
  task->atime = js_time_seconds(ctx, argv[offset]);
  task->mtime = js_time_seconds(ctx, argv[offset + 1]);
}

static JSValue native_utimes_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpUtimes);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  fill_time_fields(ctx, task, argv, 1);
  task->base.run = run_utimes;
  return run_sync(ctx, task);
}

static JSValue native_utimes(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpUtimes);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  fill_time_fields(ctx, task, argv, 1);
  task->base.run = run_utimes;
  return start_async(ctx, task);
}

static JSValue native_lutimes_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpLutimes);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  fill_time_fields(ctx, task, argv, 1);
  task->base.run = run_lutimes;
  return run_sync(ctx, task);
}

static JSValue native_lutimes(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpLutimes);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  fill_time_fields(ctx, task, argv, 1);
  task->base.run = run_lutimes;
  return start_async(ctx, task);
}

static JSValue native_chown_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpChown);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  JS_ToInt32(ctx, &task->uid, argv[1]);
  JS_ToInt32(ctx, &task->gid, argv[2]);
  task->base.run = run_chown;
  return run_sync(ctx, task);
}

static JSValue native_chown(JSContext *ctx, JSValueConst this_val, int argc,
                            JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpChown);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  JS_ToInt32(ctx, &task->uid, argv[1]);
  JS_ToInt32(ctx, &task->gid, argv[2]);
  task->base.run = run_chown;
  return start_async(ctx, task);
}

static JSValue native_lchown_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpLchown);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  JS_ToInt32(ctx, &task->uid, argv[1]);
  JS_ToInt32(ctx, &task->gid, argv[2]);
  task->base.run = run_lchown;
  return run_sync(ctx, task);
}

static JSValue native_lchown(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpLchown);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  task->path = dup_string(ctx, argv[0]);
  JS_ToInt32(ctx, &task->uid, argv[1]);
  JS_ToInt32(ctx, &task->gid, argv[2]);
  task->base.run = run_lchown;
  return start_async(ctx, task);
}

static JSValue native_fchown_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFchown);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  JS_ToInt32(ctx, &task->uid, argv[1]);
  JS_ToInt32(ctx, &task->gid, argv[2]);
  task->base.run = run_fchown;
  return run_sync(ctx, task);
}

static JSValue native_fchown(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFchown);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  JS_ToInt32(ctx, &task->uid, argv[1]);
  JS_ToInt32(ctx, &task->gid, argv[2]);
  task->base.run = run_fchown;
  return start_async(ctx, task);
}

static JSValue native_fchmod_sync(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFchmod);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  JS_ToInt32(ctx, &task->mode, argv[1]);
  task->base.run = run_fchmod;
  return run_sync(ctx, task);
}

static JSValue native_fchmod(JSContext *ctx, JSValueConst this_val, int argc,
                             JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFchmod);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  JS_ToInt32(ctx, &task->mode, argv[1]);
  task->base.run = run_fchmod;
  return start_async(ctx, task);
}

static JSValue native_ftruncate_sync(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFtruncate);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  int64_t length = 0;
  JS_ToInt64(ctx, &length, argv[1]);
  task->length = (size_t)length;
  task->base.run = run_ftruncate;
  return run_sync(ctx, task);
}

static JSValue native_ftruncate(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv) {
  (void)this_val;
  fs_task_t *task = new_task(jsrt_context_owner(ctx), kOpFtruncate);
  if (task == NULL) {
    return JS_ThrowOutOfMemory(ctx);
  }
  JS_ToInt32(ctx, &task->fd, argv[0]);
  int64_t length = 0;
  JS_ToInt64(ctx, &length, argv[1]);
  task->length = (size_t)length;
  task->base.run = run_ftruncate;
  return start_async(ctx, task);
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
  define_native(ctx, native, "rmdirSync", native_rmdir_sync, 1);
  define_native(ctx, native, "rmdir", native_rmdir, 1);
  define_native(ctx, native, "rmSync", native_rm_sync, 3);
  define_native(ctx, native, "rm", native_rm, 3);
  define_native(ctx, native, "unlinkSync", native_unlink_sync, 1);
  define_native(ctx, native, "unlink", native_unlink, 1);
  define_native(ctx, native, "renameSync", native_rename_sync, 2);
  define_native(ctx, native, "rename", native_rename, 2);
  define_native(ctx, native, "accessSync", native_access_sync, 2);
  define_native(ctx, native, "access", native_access, 2);
  define_native(ctx, native, "realpathSync", native_realpath_sync, 1);
  define_native(ctx, native, "realpath", native_realpath, 1);
  define_native(ctx, native, "openSync", native_open_sync, 3);
  define_native(ctx, native, "open", native_open, 3);
  define_native(ctx, native, "closeSync", native_close_sync, 1);
  define_native(ctx, native, "close", native_close, 1);
  define_native(ctx, native, "readSync", native_read_sync, 5);
  define_native(ctx, native, "read", native_read, 5);
  define_native(ctx, native, "writeSync", native_write_sync, 5);
  define_native(ctx, native, "write", native_write, 5);
  define_native(ctx, native, "fstatSync", native_fstat_sync, 1);
  define_native(ctx, native, "fstat", native_fstat, 1);
  define_native(ctx, native, "fsyncSync", native_fsync_sync, 1);
  define_native(ctx, native, "fsync", native_fsync, 1);
  define_native(ctx, native, "copyFileSync", native_copy_file_sync, 3);
  define_native(ctx, native, "copyFile", native_copy_file, 3);
  define_native(ctx, native, "chmodSync", native_chmod_sync, 2);
  define_native(ctx, native, "chmod", native_chmod, 2);
  define_native(ctx, native, "truncateSync", native_truncate_sync, 2);
  define_native(ctx, native, "truncate", native_truncate, 2);
  define_native(ctx, native, "mkdtempSync", native_mkdtemp_sync, 1);
  define_native(ctx, native, "mkdtemp", native_mkdtemp, 1);
  define_native(ctx, native, "symlinkSync", native_symlink_sync, 3);
  define_native(ctx, native, "symlink", native_symlink, 3);
  define_native(ctx, native, "futimesSync", native_futimes_sync, 3);
  define_native(ctx, native, "futimes", native_futimes, 4);
  define_native(ctx, native, "statfsSync", native_statfs_sync, 1);
  define_native(ctx, native, "statfs", native_statfs, 1);
  define_native(ctx, native, "readlinkSync", native_readlink_sync, 2);
  define_native(ctx, native, "readlink", native_readlink, 2);
  define_native(ctx, native, "linkSync", native_link_sync, 2);
  define_native(ctx, native, "link", native_link, 2);
  define_native(ctx, native, "utimesSync", native_utimes_sync, 3);
  define_native(ctx, native, "utimes", native_utimes, 4);
  define_native(ctx, native, "lutimesSync", native_lutimes_sync, 3);
  define_native(ctx, native, "lutimes", native_lutimes, 4);
  define_native(ctx, native, "chownSync", native_chown_sync, 3);
  define_native(ctx, native, "chown", native_chown, 4);
  define_native(ctx, native, "lchownSync", native_lchown_sync, 3);
  define_native(ctx, native, "lchown", native_lchown, 4);
  define_native(ctx, native, "fchownSync", native_fchown_sync, 3);
  define_native(ctx, native, "fchown", native_fchown, 4);
  define_native(ctx, native, "fchmodSync", native_fchmod_sync, 2);
  define_native(ctx, native, "fchmod", native_fchmod, 3);
  define_native(ctx, native, "ftruncateSync", native_ftruncate_sync, 2);
  define_native(ctx, native, "ftruncate", native_ftruncate, 3);
  jsrt_fs_watch_install(context, ctx, native);

  JS_DefinePropertyValueStr(ctx, global, "__jsrt_fs", native,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, global);

  return jsrt_builtin_module_register(context, "node:fs", jsrt_fs_qbc,
                                      jsrt_fs_qbc_size);
}
