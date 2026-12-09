/*
 * fs I/O pool: 8 workers, work queue, completion pipe registered with the
 * event loop, and loop references while work is outstanding.
 */
#define _GNU_SOURCE
#include "internal/fs_pool.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "jsrt/loop.h"

typedef struct {
  jsrt_context_t *context;
  int pipe_fds[2];
  bool fd_registered;
  pthread_mutex_t lock;
  pthread_cond_t work_cond;
  jsrt_fs_task_t *work_head;
  jsrt_fs_task_t *work_tail;
  jsrt_fs_task_t *done_head;
  jsrt_fs_task_t *done_tail;
  size_t outstanding;
  size_t pending;
  bool shutdown;
  pthread_t threads[JSRT_FS_POOL_SIZE];
  bool threads_started;
} fs_pool_t;

static fs_pool_t *pools;
static size_t pool_count;

static fs_pool_t *find_pool(jsrt_context_t *context) {
  for (size_t i = 0; i < pool_count; i++) {
    if (pools[i].context == context) {
      return &pools[i];
    }
  }
  return NULL;
}

static void wake_loop(fs_pool_t *pool) {
  const uint8_t byte = 1;
  ssize_t written;
  do {
    written = write(pool->pipe_fds[1], &byte, 1);
  } while (written < 0 && errno == EINTR);
  (void)written;
}

static void drain_pipe(int fd) {
  uint8_t buffer[64];
  for (;;) {
    ssize_t n = read(fd, buffer, sizeof(buffer));
    if (n > 0) {
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
}

static void *worker_main(void *opaque) {
  fs_pool_t *pool = opaque;
  for (;;) {
    pthread_mutex_lock(&pool->lock);
    while (pool->work_head == NULL && !pool->shutdown) {
      pthread_cond_wait(&pool->work_cond, &pool->lock);
    }
    if (pool->work_head == NULL) {
      pthread_mutex_unlock(&pool->lock);
      break;
    }
    jsrt_fs_task_t *task = pool->work_head;
    pool->work_head = task->next;
    if (pool->work_head == NULL) {
      pool->work_tail = NULL;
    }
    pool->pending--;
    pthread_mutex_unlock(&pool->lock);

    task->run(task);

    pthread_mutex_lock(&pool->lock);
    task->next = NULL;
    if (pool->done_tail != NULL) {
      pool->done_tail->next = task;
    } else {
      pool->done_head = task;
    }
    pool->done_tail = task;
    pthread_mutex_unlock(&pool->lock);
    wake_loop(pool);
  }
  return NULL;
}

static void on_completion(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  (void)events;
  fs_pool_t *pool = arg;
  drain_pipe(fd);
  pthread_mutex_lock(&pool->lock);
  jsrt_fs_task_t *list = pool->done_head;
  pool->done_head = NULL;
  pool->done_tail = NULL;
  pthread_mutex_unlock(&pool->lock);

  while (list != NULL) {
    jsrt_fs_task_t *next = list->next;
    list->next = NULL;
    if (pool->outstanding > 0) {
      pool->outstanding--;
    }
    if (list->complete != NULL) {
      list->complete(list);
    }
    if (pool->outstanding == 0) {
      jsrt_loop_unref(jsrt_context_loop(pool->context));
    }
    list = next;
  }
}

static void pool_cleanup(void *arg) {
  jsrt_context_t *context = arg;
  fs_pool_t *pool = find_pool(context);
  if (pool == NULL) {
    return;
  }
  if (pool->fd_registered) {
    (void)jsrt_loop_remove_fd(jsrt_context_loop(context), pool->pipe_fds[0]);
    pool->fd_registered = false;
  }
  pthread_mutex_lock(&pool->lock);
  pool->shutdown = true;
  pthread_cond_broadcast(&pool->work_cond);
  pthread_mutex_unlock(&pool->lock);
  if (pool->threads_started) {
    for (size_t i = 0; i < JSRT_FS_POOL_SIZE; i++) {
      pthread_join(pool->threads[i], NULL);
    }
    pool->threads_started = false;
  }
  /* Release queued and completed tasks without running them. */
  jsrt_fs_task_t *list = pool->work_head;
  while (list != NULL) {
    jsrt_fs_task_t *next = list->next;
    list->next = NULL;
    list->error = ECANCELED;
    if (list->complete != NULL) {
      list->complete(list);
    }
    list = next;
  }
  list = pool->done_head;
  while (list != NULL) {
    jsrt_fs_task_t *next = list->next;
    list->next = NULL;
    if (list->complete != NULL) {
      list->complete(list);
    }
    list = next;
  }
  pthread_cond_destroy(&pool->work_cond);
  pthread_mutex_destroy(&pool->lock);
  close(pool->pipe_fds[0]);
  close(pool->pipe_fds[1]);
  for (size_t i = 0; i < pool_count; i++) {
    if (&pools[i] == pool) {
      pools[i] = pools[--pool_count];
      break;
    }
  }
  if (pool_count == 0) {
    free(pools);
    pools = NULL;
  }
}

static fs_pool_t *create_pool(jsrt_context_t *context) {
  fs_pool_t *grown = realloc(pools, (pool_count + 1) * sizeof(*grown));
  if (grown == NULL) {
    return NULL;
  }
  pools = grown;
  fs_pool_t *pool = &pools[pool_count++];
  memset(pool, 0, sizeof(*pool));
  pool->context = context;
  pool->pipe_fds[0] = -1;
  pool->pipe_fds[1] = -1;
  if (pipe2(pool->pipe_fds, O_NONBLOCK | O_CLOEXEC) != 0) {
    pool_count--;
    return NULL;
  }
  if (pthread_mutex_init(&pool->lock, NULL) != 0) {
    close(pool->pipe_fds[0]);
    close(pool->pipe_fds[1]);
    pool_count--;
    return NULL;
  }
  if (pthread_cond_init(&pool->work_cond, NULL) != 0) {
    pthread_mutex_destroy(&pool->lock);
    close(pool->pipe_fds[0]);
    close(pool->pipe_fds[1]);
    pool_count--;
    return NULL;
  }
  if (jsrt_loop_add_fd_ex(jsrt_context_loop(context), pool->pipe_fds[0],
                          JSRT_IO_READ, 0, on_completion, pool) != JSRT_OK) {
    pthread_cond_destroy(&pool->work_cond);
    pthread_mutex_destroy(&pool->lock);
    close(pool->pipe_fds[0]);
    close(pool->pipe_fds[1]);
    pool_count--;
    return NULL;
  }
  pool->fd_registered = true;
  for (size_t i = 0; i < JSRT_FS_POOL_SIZE; i++) {
    if (pthread_create(&pool->threads[i], NULL, worker_main, pool) != 0) {
      pool_cleanup(context);
      return NULL;
    }
  }
  pool->threads_started = true;
  return pool;
}

int jsrt_fs_pool_install(jsrt_context_t *context) {
  if (context == NULL) {
    return -1;
  }
  if (find_pool(context) != NULL) {
    return 0;
  }
  if (create_pool(context) == NULL) {
    return -1;
  }
  jsrt_context_add_cleanup(context, pool_cleanup, context);
  return 0;
}

int jsrt_fs_pool_submit(jsrt_context_t *context, jsrt_fs_task_t *task) {
  fs_pool_t *pool = find_pool(context);
  if (pool == NULL || task == NULL) {
    return -1;
  }
  pthread_mutex_lock(&pool->lock);
  if (pool->shutdown) {
    pthread_mutex_unlock(&pool->lock);
    return -1;
  }
  if (pool->work_tail != NULL) {
    pool->work_tail->next = task;
  } else {
    pool->work_head = task;
  }
  pool->work_tail = task;
  pool->pending++;
  if (pool->outstanding++ == 0) {
    jsrt_loop_ref(jsrt_context_loop(context));
  }
  pthread_cond_signal(&pool->work_cond);
  pthread_mutex_unlock(&pool->lock);
  return 0;
}

size_t jsrt_fs_pool_pending(jsrt_context_t *context) {
  fs_pool_t *pool = find_pool(context);
  if (pool == NULL) {
    return 0;
  }
  pthread_mutex_lock(&pool->lock);
  size_t pending = pool->pending;
  pthread_mutex_unlock(&pool->lock);
  return pending;
}
