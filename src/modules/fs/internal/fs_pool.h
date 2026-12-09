/*
 * fs I/O pool (internal).
 *
 * File I/O must not consume the general thread pool: the fs subproject owns a
 * dedicated pool of 8 workers, mounted on the event loop through its own
 * self-pipe. Tasks run on a worker and complete on the loop thread, where the
 * stored promise resolvers are called.
 */
#ifndef JSRT_MODULES_FS_POOL_H
#define JSRT_MODULES_FS_POOL_H

#include <stddef.h>
#include <stdint.h>

#include "context.h"

#define JSRT_FS_POOL_SIZE 8

typedef struct jsrt_fs_task jsrt_fs_task_t;

struct jsrt_fs_task {
  struct jsrt_fs_task *next;
  /* Runs on a pool thread. Must not touch JavaScript or the loop. */
  void (*run)(jsrt_fs_task_t *task);
  /* Runs on the loop thread: builds the JS result/error and frees the task. */
  void (*complete)(jsrt_fs_task_t *task);
  int error; /* errno value, 0 on success */
  jsrt_context_t *context;
  void *data;
};

/* Install the pool for a context (idempotent). Returns 0 on success. */
int jsrt_fs_pool_install(jsrt_context_t *context);

/* Queue a task. Takes ownership of the task. Returns 0 on success. */
int jsrt_fs_pool_submit(jsrt_context_t *context, jsrt_fs_task_t *task);

/* Number of queued/running tasks (for tests). */
size_t jsrt_fs_pool_pending(jsrt_context_t *context);

#endif /* JSRT_MODULES_FS_POOL_H */
