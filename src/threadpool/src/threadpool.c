/*
 * General purpose thread pool: two workers, a mutex-protected work queue, a
 * completion queue and a non-blocking self-pipe that is registered with the
 * event loop's epoll. See internal/threadpool.h for the contract.
 */
#define _GNU_SOURCE
#include "internal/threadpool.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(JSRT_HAVE_JNI)
#include <jni.h>
typedef JNIEnv jsrt_jnienv_t;
typedef JavaVM jsrt_javavm_t;
#else
typedef struct JNIEnv_ jsrt_jnienv_t;
typedef struct JavaVM_ jsrt_javavm_t;
#endif

typedef struct jsrt_threadpool_task {
  struct jsrt_threadpool_task *next;
  jsrt_threadpool_work_cb work;
  jsrt_threadpool_after_cb after;
  void *arg;
} jsrt_threadpool_task_t;

typedef struct {
  jsrt_threadpool_t *pool;
  size_t index;
  pthread_t thread;
  jsrt_jnienv_t *env;
} jsrt_threadpool_worker_t;

struct jsrt_threadpool {
  jsrt_loop_t *loop;
  int pipe_fds[2]; /* [0] watched by epoll, [1] written by workers */
  bool fd_registered;

  pthread_mutex_t lock; /* work queue, completion queue, state, JVM */
  pthread_cond_t work_cond;
  jsrt_threadpool_task_t *work_head;
  jsrt_threadpool_task_t *work_tail;
  size_t work_count;

  jsrt_threadpool_task_t *done_head;
  jsrt_threadpool_task_t *done_tail;

  /* Work items queued, running or completed-but-not-yet-delivered. While it is
   * non-zero the loop holds a reference so it cannot exit before the after
   * callback runs (loop-thread only bookkeeping). */
  size_t outstanding;

  jsrt_threadpool_worker_t workers[JSRT_THREADPOOL_SIZE];
  bool shutdown;
  jsrt_javavm_t *vm;
};

/* ------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* ------------------------------------------------------------------------- */

static void wake_loop(jsrt_threadpool_t *pool) {
  const uint8_t byte = 1;
  ssize_t written;
  do {
    written = write(pool->pipe_fds[1], &byte, 1);
  } while (written < 0 && errno == EINTR);
  /* EAGAIN: the pipe already contains a wakeup byte. */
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

static void worker_attach(jsrt_threadpool_worker_t *worker) {
  jsrt_threadpool_t *pool = worker->pool;
  pthread_mutex_lock(&pool->lock);
  jsrt_javavm_t *vm = pool->vm;
  pthread_mutex_unlock(&pool->lock);
  if (vm == NULL || worker->env != NULL) {
    return;
  }
#if defined(JSRT_HAVE_JNI)
  jsrt_jnienv_t *env = NULL;
  if ((*vm)->AttachCurrentThread(vm, (void **)&env, NULL) != JNI_OK) {
    return;
  }
  pthread_mutex_lock(&pool->lock);
  worker->env = env;
  pthread_mutex_unlock(&pool->lock);
#else
  (void)worker;
#endif
}

static void worker_detach(jsrt_threadpool_worker_t *worker) {
  jsrt_threadpool_t *pool = worker->pool;
  pthread_mutex_lock(&pool->lock);
  jsrt_jnienv_t *env = worker->env;
  jsrt_javavm_t *vm = pool->vm;
  worker->env = NULL;
  pthread_mutex_unlock(&pool->lock);
#if defined(JSRT_HAVE_JNI)
  if (env != NULL && vm != NULL) {
    (*vm)->DetachCurrentThread(vm);
  }
#else
  (void)env;
  (void)vm;
#endif
}

/* ------------------------------------------------------------------------- */
/* Worker loop                                                                */
/* ------------------------------------------------------------------------- */

static void *worker_main(void *opaque) {
  jsrt_threadpool_worker_t *worker = opaque;
  jsrt_threadpool_t *pool = worker->pool;

  worker_attach(worker);
  for (;;) {
    pthread_mutex_lock(&pool->lock);
    while (pool->work_head == NULL && !pool->shutdown) {
      pthread_cond_wait(&pool->work_cond, &pool->lock);
    }
    if (pool->work_head == NULL) {
      /* shutdown requested and nothing left to do */
      pthread_mutex_unlock(&pool->lock);
      break;
    }
    jsrt_threadpool_task_t *task = pool->work_head;
    pool->work_head = task->next;
    if (pool->work_head == NULL) {
      pool->work_tail = NULL;
    }
    pool->work_count--;
    pthread_mutex_unlock(&pool->lock);

    if (worker->env == NULL) {
      worker_attach(worker); /* VM registered after the worker started */
    }
    task->work(task->arg);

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
  worker_detach(worker);
  return NULL;
}

/* ------------------------------------------------------------------------- */
/* Completion dispatch (loop thread)                                          */
/* ------------------------------------------------------------------------- */

static void on_completions(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  (void)loop;
  (void)events;
  jsrt_threadpool_t *pool = arg;
  drain_pipe(fd);

  pthread_mutex_lock(&pool->lock);
  jsrt_threadpool_task_t *list = pool->done_head;
  pool->done_head = NULL;
  pool->done_tail = NULL;
  pthread_mutex_unlock(&pool->lock);

  while (list != NULL) {
    jsrt_threadpool_task_t *next = list->next;
    if (--pool->outstanding == 0) {
      jsrt_loop_unref(pool->loop);
    }
    if (list->after != NULL) {
      list->after(list->arg, JSRT_THREADPOOL_OK);
    }
    free(list);
    list = next;
  }
}

/* ------------------------------------------------------------------------- */
/* Lifecycle                                                                  */
/* ------------------------------------------------------------------------- */

size_t jsrt_threadpool_size(void) { return JSRT_THREADPOOL_SIZE; }

jsrt_threadpool_t *jsrt_threadpool_new(jsrt_loop_t *loop) {
  if (loop == NULL) {
    return NULL;
  }
  jsrt_threadpool_t *pool = calloc(1, sizeof(*pool));
  if (pool == NULL) {
    return NULL;
  }
  pool->loop = loop;
  pool->pipe_fds[0] = -1;
  pool->pipe_fds[1] = -1;
  if (pipe2(pool->pipe_fds, O_NONBLOCK | O_CLOEXEC) != 0) {
    free(pool);
    return NULL;
  }
  if (pthread_mutex_init(&pool->lock, NULL) != 0) {
    close(pool->pipe_fds[0]);
    close(pool->pipe_fds[1]);
    free(pool);
    return NULL;
  }
  if (pthread_cond_init(&pool->work_cond, NULL) != 0) {
    pthread_mutex_destroy(&pool->lock);
    close(pool->pipe_fds[0]);
    close(pool->pipe_fds[1]);
    free(pool);
    return NULL;
  }

  if (jsrt_loop_add_fd_ex(loop, pool->pipe_fds[0], JSRT_IO_READ, 0,
                          on_completions, pool) != JSRT_OK) {
    pthread_cond_destroy(&pool->work_cond);
    pthread_mutex_destroy(&pool->lock);
    close(pool->pipe_fds[0]);
    close(pool->pipe_fds[1]);
    free(pool);
    return NULL;
  }
  pool->fd_registered = true;

  for (size_t i = 0; i < JSRT_THREADPOOL_SIZE; i++) {
    pool->workers[i].pool = pool;
    pool->workers[i].index = i;
    if (pthread_create(&pool->workers[i].thread, NULL, worker_main,
                       &pool->workers[i]) != 0) {
      /* Shut down the workers that did start and release everything. */
      pthread_mutex_lock(&pool->lock);
      pool->shutdown = true;
      pthread_cond_broadcast(&pool->work_cond);
      pthread_mutex_unlock(&pool->lock);
      for (size_t j = 0; j < i; j++) {
        pthread_join(pool->workers[j].thread, NULL);
      }
      jsrt_loop_remove_fd(loop, pool->pipe_fds[0]);
      pthread_cond_destroy(&pool->work_cond);
      pthread_mutex_destroy(&pool->lock);
      close(pool->pipe_fds[0]);
      close(pool->pipe_fds[1]);
      free(pool);
      return NULL;
    }
  }
  return pool;
}

void jsrt_threadpool_free(jsrt_threadpool_t *pool) {
  if (pool == NULL) {
    return;
  }
  if (pool->fd_registered) {
    (void)jsrt_loop_remove_fd(pool->loop, pool->pipe_fds[0]);
    pool->fd_registered = false;
  }
  pthread_mutex_lock(&pool->lock);
  pool->shutdown = true;
  pthread_cond_broadcast(&pool->work_cond);
  pthread_mutex_unlock(&pool->lock);

  for (size_t i = 0; i < JSRT_THREADPOOL_SIZE; i++) {
    if (pool->workers[i].thread != 0) {
      pthread_join(pool->workers[i].thread, NULL);
    }
  }

  /* Drop queued work and undelivered completions. Callers must not free the
   * pool while the loop (or JavaScript) still expects after callbacks. */
  size_t dropped = 0;
  jsrt_threadpool_task_t *task = pool->work_head;
  while (task != NULL) {
    jsrt_threadpool_task_t *next = task->next;
    free(task);
    dropped++;
    task = next;
  }
  task = pool->done_head;
  while (task != NULL) {
    jsrt_threadpool_task_t *next = task->next;
    free(task);
    dropped++;
    task = next;
  }
  if (dropped > 0) {
    size_t accounted = dropped < pool->outstanding ? dropped : pool->outstanding;
    pool->outstanding -= accounted;
    if (pool->outstanding == 0) {
      jsrt_loop_unref(pool->loop);
    }
  }

  pthread_cond_destroy(&pool->work_cond);
  pthread_mutex_destroy(&pool->lock);
  close(pool->pipe_fds[0]);
  close(pool->pipe_fds[1]);
  free(pool);
}

/* ------------------------------------------------------------------------- */
/* Submission                                                                 */
/* ------------------------------------------------------------------------- */

int jsrt_threadpool_submit(jsrt_threadpool_t *pool, jsrt_threadpool_work_cb work,
                           jsrt_threadpool_after_cb after, void *arg) {
  if (pool == NULL || work == NULL) {
    return JSRT_ERR_INVALID;
  }
  jsrt_threadpool_task_t *task = malloc(sizeof(*task));
  if (task == NULL) {
    return JSRT_ERR_NOMEM;
  }
  task->next = NULL;
  task->work = work;
  task->after = after;
  task->arg = arg;

  pthread_mutex_lock(&pool->lock);
  if (pool->shutdown) {
    pthread_mutex_unlock(&pool->lock);
    free(task);
    return JSRT_ERR_STATE;
  }
  if (pool->work_tail != NULL) {
    pool->work_tail->next = task;
  } else {
    pool->work_head = task;
  }
  pool->work_tail = task;
  pool->work_count++;
  if (pool->outstanding++ == 0) {
    /* Keep the loop alive until the completion callback has been delivered. */
    jsrt_loop_ref(pool->loop);
  }
  pthread_cond_signal(&pool->work_cond);
  pthread_mutex_unlock(&pool->lock);
  return JSRT_OK;
}

size_t jsrt_threadpool_pending(const jsrt_threadpool_t *pool) {
  if (pool == NULL) {
    return 0;
  }
  jsrt_threadpool_t *mutable_pool = (jsrt_threadpool_t *)pool;
  pthread_mutex_lock(&mutable_pool->lock);
  size_t count = mutable_pool->work_count;
  pthread_mutex_unlock(&mutable_pool->lock);
  return count;
}

/* ------------------------------------------------------------------------- */
/* JNI                                                                        */
/* ------------------------------------------------------------------------- */

int jsrt_threadpool_set_java_vm(jsrt_threadpool_t *pool, void *java_vm) {
  if (pool == NULL) {
    return JSRT_ERR_INVALID;
  }
  pthread_mutex_lock(&pool->lock);
  pool->vm = (jsrt_javavm_t *)java_vm;
  pthread_mutex_unlock(&pool->lock);
  return JSRT_OK;
}

void *jsrt_threadpool_worker_env(jsrt_threadpool_t *pool, size_t index) {
  if (pool == NULL || index >= JSRT_THREADPOOL_SIZE) {
    return NULL;
  }
  pthread_mutex_lock(&pool->lock);
  jsrt_jnienv_t *env = pool->workers[index].env;
  pthread_mutex_unlock(&pool->lock);
  return env;
}
