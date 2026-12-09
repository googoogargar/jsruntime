#define _GNU_SOURCE
/*
 * Event loop: epoll + timer heap + nextTick queue + QuickJS microtasks.
 *
 * The loop is single threaded. Cross-thread producers (the general thread pool,
 * fs I/O pool, signals, process reaper) communicate through
 * jsrt_loop_post_threadsafe(), which appends to a mutex-protected queue and
 * writes one byte to a self-pipe that is permanently registered with epoll.
 *
 * See include/jsrt/loop.h for the public contract.
 */
#include "jsrt/loop.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <time.h>
#include <unistd.h>

#include "quickjs.h"

#define JSRT_MAX_EPOLL_EVENTS 64
#define JSRT_INITIAL_FD_CAPACITY 64u
#define JSRT_MAX_FD_CAPACITY (1u << 20)
#define JSRT_INITIAL_TIMER_CAPACITY 8u
#define JSRT_WAKE_DRAIN_SIZE 128
/* Compact the timer heap once this many cancelled entries accumulated and they
 * make up at least half of the heap. */
#define JSRT_TIMER_COMPACT_MIN 16

int64_t jsrt_loop_now_ms(const jsrt_loop_t *loop);

typedef struct jsrt_loop_task {
  struct jsrt_loop_task *next;
  jsrt_task_cb cb;
  void *arg;
} jsrt_loop_task_t;

typedef struct jsrt_loop_timer {
  int64_t deadline_ms; /* absolute monotonic time */
  int64_t interval_ms; /* 0 for one-shot timers */
  uint64_t id;
  uint64_t seq; /* stable ordering for identical deadlines */
  jsrt_timer_cb cb;
  void *arg;
  bool active;     /* false after cancellation */
  bool keep_alive; /* Timeout#unref() clears this */
  bool counts_alive;
} jsrt_loop_timer_t;

typedef struct jsrt_loop_fd {
  jsrt_fd_cb cb;
  void *arg;
  unsigned events;
  bool keep_alive;
  bool counts_alive; /* currently contributing to alive_fd_count */
  bool in_use;
} jsrt_loop_fd_t;

struct jsrt_loop {
  JSRuntime *rt;
  JSContext *ctx;
  int epfd;
  int wake_fds[2]; /* [0] read end registered with epoll, [1] write end */
  bool mutex_ready;
  bool in_run;
  atomic_bool stop_requested;

  /* nextTick queue (loop thread only) */
  jsrt_loop_task_t *tick_head;
  jsrt_loop_task_t *tick_tail;

  /* cross-thread queue (protected by ts_lock) */
  pthread_mutex_t ts_lock;
  jsrt_loop_task_t *ts_head;
  jsrt_loop_task_t *ts_tail;
  atomic_size_t ts_pending; /* fast, lock-free "is there work?" check */

  /* timers, binary min-heap ordered by (deadline, seq) */
  jsrt_loop_timer_t **timers;
  size_t timer_len;
  size_t timer_cap;
  size_t cancelled_timers;
  size_t active_timers;
  size_t alive_timers; /* active timers that keep the loop alive */
  uint64_t next_timer_id;
  uint64_t timer_seq;

  /* fd registrations indexed by file descriptor */
  jsrt_loop_fd_t *fds;
  size_t fd_cap;
  size_t fd_count;      /* registered descriptors (epoll slots) */
  size_t alive_fd_count; /* descriptors that keep the loop alive */
  size_t ref_count;     /* outstanding asynchronous requests */
};

/* ------------------------------------------------------------------------- */
/* Task queues                                                                */
/* ------------------------------------------------------------------------- */

static int task_push(jsrt_loop_task_t **head, jsrt_loop_task_t **tail,
                     jsrt_task_cb cb, void *arg) {
  jsrt_loop_task_t *task = malloc(sizeof(*task));
  if (task == NULL) {
    return JSRT_ERR_NOMEM;
  }
  task->next = NULL;
  task->cb = cb;
  task->arg = arg;
  if (*tail != NULL) {
    (*tail)->next = task;
  } else {
    *head = task;
  }
  *tail = task;
  return JSRT_OK;
}

static jsrt_loop_task_t *task_take_all(jsrt_loop_task_t **head,
                                       jsrt_loop_task_t **tail) {
  jsrt_loop_task_t *list = *head;
  *head = NULL;
  *tail = NULL;
  return list;
}

static void task_list_free(jsrt_loop_task_t *list) {
  while (list != NULL) {
    jsrt_loop_task_t *next = list->next;
    free(list);
    list = next;
  }
}

/* ------------------------------------------------------------------------- */
/* Timer heap                                                                 */
/* ------------------------------------------------------------------------- */

static bool timer_before(const jsrt_loop_timer_t *a, const jsrt_loop_timer_t *b) {
  if (a->deadline_ms != b->deadline_ms) {
    return a->deadline_ms < b->deadline_ms;
  }
  return a->seq < b->seq;
}

static void timer_swap(jsrt_loop_timer_t **a, jsrt_loop_timer_t **b) {
  jsrt_loop_timer_t *tmp = *a;
  *a = *b;
  *b = tmp;
}

static int timer_reserve(jsrt_loop_t *loop, size_t need) {
  if (need <= loop->timer_cap) {
    return JSRT_OK;
  }
  size_t cap = loop->timer_cap != 0 ? loop->timer_cap : JSRT_INITIAL_TIMER_CAPACITY;
  while (cap < need) {
    cap *= 2;
  }
  jsrt_loop_timer_t **items = realloc(loop->timers, cap * sizeof(*items));
  if (items == NULL) {
    return JSRT_ERR_NOMEM;
  }
  loop->timers = items;
  loop->timer_cap = cap;
  return JSRT_OK;
}

static void timer_sift_up(jsrt_loop_t *loop, size_t index) {
  while (index > 0) {
    size_t parent = (index - 1) / 2;
    if (!timer_before(loop->timers[index], loop->timers[parent])) {
      break;
    }
    timer_swap(&loop->timers[index], &loop->timers[parent]);
    index = parent;
  }
}

static void timer_sift_down(jsrt_loop_t *loop, size_t index) {
  for (;;) {
    size_t left = index * 2 + 1;
    size_t right = left + 1;
    size_t best = index;
    if (left < loop->timer_len &&
        timer_before(loop->timers[left], loop->timers[best])) {
      best = left;
    }
    if (right < loop->timer_len &&
        timer_before(loop->timers[right], loop->timers[best])) {
      best = right;
    }
    if (best == index) {
      break;
    }
    timer_swap(&loop->timers[index], &loop->timers[best]);
    index = best;
  }
}

/* Push an already heap-ordered-invariant-compatible timer. */
static int timer_push(jsrt_loop_t *loop, jsrt_loop_timer_t *timer) {
  int rc = timer_reserve(loop, loop->timer_len + 1);
  if (rc != JSRT_OK) {
    return rc;
  }
  loop->timers[loop->timer_len] = timer;
  timer_sift_up(loop, loop->timer_len);
  loop->timer_len++;
  if (timer->active) {
    loop->active_timers++;
    if (timer->keep_alive) {
      timer->counts_alive = true;
      loop->alive_timers++;
    }
  }
  return JSRT_OK;
}

static jsrt_loop_timer_t *timer_pop(jsrt_loop_t *loop) {
  if (loop->timer_len == 0) {
    return NULL;
  }
  jsrt_loop_timer_t *timer = loop->timers[0];
  loop->timer_len--;
  if (loop->timer_len > 0) {
    loop->timers[0] = loop->timers[loop->timer_len];
    timer_sift_down(loop, 0);
  }
  if (timer->active) {
    loop->active_timers--;
    if (timer->counts_alive) {
      timer->counts_alive = false;
      loop->alive_timers--;
    }
  }
  return timer;
}

/* Drop cancelled entries. Called only when the loop is idle between
 * iterations, so no callback can observe the heap during the rebuild. */
static void timer_compact(jsrt_loop_t *loop) {
  if (loop->cancelled_timers < JSRT_TIMER_COMPACT_MIN ||
      loop->cancelled_timers * 2 < loop->timer_len) {
    return;
  }
  size_t write = 0;
  for (size_t read = 0; read < loop->timer_len; read++) {
    jsrt_loop_timer_t *timer = loop->timers[read];
    if (!timer->active) {
      free(timer);
      continue;
    }
    loop->timers[write++] = timer;
  }
  loop->timer_len = write;
  loop->cancelled_timers = 0;
  for (size_t i = loop->timer_len / 2; i > 0; i--) {
    timer_sift_down(loop, i - 1);
  }
}

/* ------------------------------------------------------------------------- */
/* fd table                                                                   */
/* ------------------------------------------------------------------------- */

static int fd_ensure_capacity(jsrt_loop_t *loop, int fd) {
  if (fd < 0) {
    return JSRT_ERR_INVALID;
  }
  if ((size_t)fd < loop->fd_cap) {
    return JSRT_OK;
  }
  size_t cap = loop->fd_cap != 0 ? loop->fd_cap : JSRT_INITIAL_FD_CAPACITY;
  while (cap <= (size_t)fd) {
    cap *= 2;
    if (cap > JSRT_MAX_FD_CAPACITY) {
      return JSRT_ERR_INVALID;
    }
  }
  jsrt_loop_fd_t *fds = realloc(loop->fds, cap * sizeof(*fds));
  if (fds == NULL) {
    return JSRT_ERR_NOMEM;
  }
  memset(fds + loop->fd_cap, 0, (cap - loop->fd_cap) * sizeof(*fds));
  loop->fds = fds;
  loop->fd_cap = cap;
  return JSRT_OK;
}

static uint32_t epoll_mask(unsigned events) {
  uint32_t mask = 0;
  if ((events & JSRT_IO_READ) != 0) {
    mask |= EPOLLIN | EPOLLRDHUP;
  }
  if ((events & JSRT_IO_WRITE) != 0) {
    mask |= EPOLLOUT;
  }
  return mask;
}

static unsigned io_events(uint32_t epoll_events) {
  unsigned events = 0;
  if ((epoll_events & (EPOLLIN | EPOLLPRI)) != 0) {
    events |= JSRT_IO_READ;
  }
  if ((epoll_events & EPOLLOUT) != 0) {
    events |= JSRT_IO_WRITE;
  }
  if ((epoll_events & EPOLLERR) != 0) {
    events |= JSRT_IO_ERROR;
  }
  if ((epoll_events & (EPOLLHUP | EPOLLRDHUP)) != 0) {
    events |= JSRT_IO_HANGUP;
  }
  return events;
}

/* ------------------------------------------------------------------------- */
/* Wakeup self-pipe                                                           */
/* ------------------------------------------------------------------------- */

static void loop_wake(jsrt_loop_t *loop) {
  const uint8_t byte = 1;
  ssize_t written;
  do {
    written = write(loop->wake_fds[1], &byte, 1);
  } while (written < 0 && errno == EINTR);
  /* EAGAIN means the pipe is full, i.e. the loop is already awake. */
  (void)written;
}

static void loop_drain_wake(jsrt_loop_t *loop) {
  uint8_t buffer[JSRT_WAKE_DRAIN_SIZE];
  for (;;) {
    ssize_t n = read(loop->wake_fds[0], buffer, sizeof(buffer));
    if (n > 0) {
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break; /* EAGAIN: drained */
  }
}

/* ------------------------------------------------------------------------- */
/* JavaScript queues                                                          */
/* ------------------------------------------------------------------------- */

static int flush_microtasks_internal(jsrt_loop_t *loop) {
  if (loop->ctx == NULL) {
    return JSRT_OK;
  }
  for (;;) {
    JSContext *job_ctx = NULL;
    int rc = JS_ExecutePendingJob(loop->rt, &job_ctx);
    if (rc < 0) {
      /* The exception is left set on the context: the embedder decides how to
       * report it (the runtime reports and terminates like Node.js). */
      return JSRT_ERR_STATE;
    }
    if (rc == 0) {
      return JSRT_OK;
    }
  }
}

static void drain_next_ticks(jsrt_loop_t *loop) {
  for (;;) {
    jsrt_loop_task_t *list = task_take_all(&loop->tick_head, &loop->tick_tail);
    if (list == NULL) {
      return;
    }
    while (list != NULL) {
      jsrt_loop_task_t *next = list->next;
      list->cb(list->arg);
      free(list);
      list = next;
      if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
        task_list_free(list);
        return;
      }
    }
  }
}

/* Drain nextTicks and microtasks until both are empty. */
static int flush_pending_js(jsrt_loop_t *loop) {
  for (;;) {
    drain_next_ticks(loop);
    if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
      return JSRT_OK;
    }
    int rc = flush_microtasks_internal(loop);
    if (rc != JSRT_OK) {
      return rc;
    }
    if (loop->tick_head == NULL) {
      return JSRT_OK;
    }
  }
}

/* Run tasks posted by other threads. Executed while dispatching the wakeup
 * pipe, i.e. in the poll phase. */
static int run_threadsafe_tasks(jsrt_loop_t *loop) {
  pthread_mutex_lock(&loop->ts_lock);
  jsrt_loop_task_t *list = loop->ts_head;
  loop->ts_head = NULL;
  loop->ts_tail = NULL;
  atomic_store_explicit(&loop->ts_pending, 0, memory_order_relaxed);
  pthread_mutex_unlock(&loop->ts_lock);

  while (list != NULL) {
    jsrt_loop_task_t *next = list->next;
    list->cb(list->arg);
    free(list);
    list = next;
    int rc = flush_pending_js(loop);
    if (rc != JSRT_OK) {
      task_list_free(list);
      return rc;
    }
    if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
      task_list_free(list);
      return JSRT_OK;
    }
  }
  return JSRT_OK;
}

/* ------------------------------------------------------------------------- */
/* Iteration                                                                  */
/* ------------------------------------------------------------------------- */

static int run_due_timers(jsrt_loop_t *loop) {
  for (;;) {
    if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
      return JSRT_OK;
    }
    jsrt_loop_timer_t *timer = loop->timer_len != 0 ? loop->timers[0] : NULL;
    if (timer == NULL || timer->deadline_ms > jsrt_loop_now_ms(loop)) {
      return JSRT_OK;
    }
    timer = timer_pop(loop);
    if (!timer->active) {
      free(timer);
      continue;
    }
    bool repeat = timer->interval_ms > 0;
    if (repeat) {
      timer->deadline_ms = jsrt_loop_now_ms(loop) + timer->interval_ms;
      int rc = timer_push(loop, timer);
      if (rc != JSRT_OK) {
        free(timer);
        return rc;
      }
    }
    timer->cb(loop, timer->arg);
    if (!repeat) {
      free(timer);
    }
    int rc = flush_pending_js(loop);
    if (rc != JSRT_OK) {
      return rc;
    }
  }
}

static int dispatch_epoll_events(jsrt_loop_t *loop, struct epoll_event *events,
                                 int count) {
  for (int i = 0; i < count; i++) {
    if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
      return JSRT_OK;
    }
    const int fd = events[i].data.fd;
    const uint32_t raw = events[i].events;
    if (fd == loop->wake_fds[0]) {
      loop_drain_wake(loop);
      int rc = run_threadsafe_tasks(loop);
      if (rc != JSRT_OK) {
        return rc;
      }
      continue;
    }
    if (fd < 0 || (size_t)fd >= loop->fd_cap) {
      continue;
    }
    jsrt_loop_fd_t *registration = &loop->fds[fd];
    if (!registration->in_use) {
      continue;
    }
    const unsigned user_events = io_events(raw);
    if (user_events == 0) {
      continue;
    }
    jsrt_fd_cb cb = registration->cb;
    void *arg = registration->arg;
    cb(loop, fd, user_events, arg);
    int rc = flush_pending_js(loop);
    if (rc != JSRT_OK) {
      return rc;
    }
  }
  return JSRT_OK;
}

static int next_timeout_ms(jsrt_loop_t *loop) {
  if (loop->timer_len == 0) {
    /* No timers: block indefinitely while there are fds, otherwise return so
     * that the run loop can observe "nothing left to do". */
    return loop->fd_count > 0 ? -1 : 0;
  }
  int64_t delta = loop->timers[0]->deadline_ms - jsrt_loop_now_ms(loop);
  if (delta <= 0) {
    return 0;
  }
  if (delta > INT_MAX) {
    return INT_MAX;
  }
  return (int)delta;
}

static int loop_iterate(jsrt_loop_t *loop, jsrt_run_mode mode) {
  int rc = flush_pending_js(loop);
  if (rc != JSRT_OK) {
    return rc;
  }
  if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
    return JSRT_OK;
  }
  /* Nothing keeps the loop alive (internal pipes are not keep-alive fds):
   * return instead of blocking in epoll. */
  if (mode == JSRT_RUN_DEFAULT && !jsrt_loop_is_alive(loop)) {
    return JSRT_OK;
  }

  struct epoll_event events[JSRT_MAX_EPOLL_EVENTS];
  const int timeout = (mode == JSRT_RUN_NOWAIT) ? 0 : next_timeout_ms(loop);
  int count = epoll_wait(loop->epfd, events, JSRT_MAX_EPOLL_EVENTS, timeout);
  if (count < 0) {
    if (errno == EINTR) {
      return JSRT_OK;
    }
    return JSRT_ERR_IO;
  }
  if (count > 0) {
    rc = dispatch_epoll_events(loop, events, count);
    if (rc != JSRT_OK) {
      return rc;
    }
  }
  rc = run_due_timers(loop);
  if (rc != JSRT_OK) {
    return rc;
  }
  timer_compact(loop);
  return flush_pending_js(loop);
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

int64_t jsrt_loop_now_ms(const jsrt_loop_t *loop) {
  (void)loop;
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

jsrt_loop_t *jsrt_loop_new(JSRuntime *rt, JSContext *ctx) {
  if (rt == NULL) {
    return NULL;
  }
  jsrt_loop_t *loop = calloc(1, sizeof(*loop));
  if (loop == NULL) {
    return NULL;
  }
  loop->rt = rt;
  loop->ctx = ctx;
  loop->epfd = -1;
  loop->wake_fds[0] = -1;
  loop->wake_fds[1] = -1;
  atomic_init(&loop->stop_requested, false);
  atomic_init(&loop->ts_pending, 0);

  loop->epfd = epoll_create1(EPOLL_CLOEXEC);
  if (loop->epfd < 0) {
    goto fail;
  }
  if (pipe2(loop->wake_fds, O_NONBLOCK | O_CLOEXEC) != 0) {
    goto fail;
  }
  struct epoll_event wake_event;
  memset(&wake_event, 0, sizeof(wake_event));
  wake_event.events = EPOLLIN;
  wake_event.data.fd = loop->wake_fds[0];
  if (epoll_ctl(loop->epfd, EPOLL_CTL_ADD, loop->wake_fds[0], &wake_event) != 0) {
    goto fail;
  }
  if (pthread_mutex_init(&loop->ts_lock, NULL) != 0) {
    goto fail;
  }
  loop->mutex_ready = true;
  return loop;

fail:
  if (loop->mutex_ready) {
    pthread_mutex_destroy(&loop->ts_lock);
  }
  if (loop->wake_fds[0] >= 0) {
    close(loop->wake_fds[0]);
  }
  if (loop->wake_fds[1] >= 0) {
    close(loop->wake_fds[1]);
  }
  if (loop->epfd >= 0) {
    close(loop->epfd);
  }
  free(loop);
  return NULL;
}

void jsrt_loop_free(jsrt_loop_t *loop) {
  if (loop == NULL) {
    return;
  }
  task_list_free(loop->tick_head);
  pthread_mutex_lock(&loop->ts_lock);
  task_list_free(loop->ts_head);
  loop->ts_head = NULL;
  loop->ts_tail = NULL;
  pthread_mutex_unlock(&loop->ts_lock);
  for (size_t i = 0; i < loop->timer_len; i++) {
    free(loop->timers[i]);
  }
  free(loop->timers);
  free(loop->fds);
  if (loop->mutex_ready) {
    pthread_mutex_destroy(&loop->ts_lock);
  }
  if (loop->wake_fds[0] >= 0) {
    close(loop->wake_fds[0]);
  }
  if (loop->wake_fds[1] >= 0) {
    close(loop->wake_fds[1]);
  }
  if (loop->epfd >= 0) {
    close(loop->epfd);
  }
  free(loop);
}

JSContext *jsrt_loop_context(const jsrt_loop_t *loop) {
  return loop != NULL ? loop->ctx : NULL;
}

int jsrt_loop_run(jsrt_loop_t *loop, jsrt_run_mode mode) {
  if (loop == NULL || loop->in_run) {
    return JSRT_ERR_STATE;
  }
  if (mode != JSRT_RUN_DEFAULT && mode != JSRT_RUN_ONCE &&
      mode != JSRT_RUN_NOWAIT) {
    return JSRT_ERR_INVALID;
  }
  loop->in_run = true;
  atomic_store_explicit(&loop->stop_requested, false, memory_order_relaxed);

  int rc = JSRT_OK;
  for (;;) {
    rc = loop_iterate(loop, mode);
    if (rc != JSRT_OK) {
      break;
    }
    if (mode != JSRT_RUN_DEFAULT) {
      break;
    }
    if (atomic_load_explicit(&loop->stop_requested, memory_order_relaxed)) {
      break;
    }
    if (!jsrt_loop_is_alive(loop)) {
      break;
    }
  }
  loop->in_run = false;
  return rc;
}

void jsrt_loop_ref(jsrt_loop_t *loop) {
  if (loop != NULL) {
    loop->ref_count++;
  }
}

void jsrt_loop_unref(jsrt_loop_t *loop) {
  if (loop != NULL && loop->ref_count > 0) {
    loop->ref_count--;
  }
}

void jsrt_loop_stop(jsrt_loop_t *loop) {
  if (loop == NULL) {
    return;
  }
  atomic_store_explicit(&loop->stop_requested, true, memory_order_relaxed);
  loop_wake(loop);
}

bool jsrt_loop_is_alive(const jsrt_loop_t *loop) {
  if (loop == NULL) {
    return false;
  }
  if (loop->tick_head != NULL ||
      atomic_load_explicit(&loop->ts_pending, memory_order_relaxed) != 0) {
    return true;
  }
  if (loop->alive_timers > 0 || loop->alive_fd_count > 0 ||
      loop->ref_count > 0) {
    return true;
  }
  if (loop->ctx != NULL && JS_IsJobPending(loop->rt)) {
    return true;
  }
  return false;
}

int jsrt_loop_next_tick(jsrt_loop_t *loop, jsrt_task_cb cb, void *arg) {
  if (loop == NULL || cb == NULL) {
    return JSRT_ERR_INVALID;
  }
  return task_push(&loop->tick_head, &loop->tick_tail, cb, arg);
}

int jsrt_loop_post_threadsafe(jsrt_loop_t *loop, jsrt_task_cb cb, void *arg) {
  if (loop == NULL || cb == NULL) {
    return JSRT_ERR_INVALID;
  }
  pthread_mutex_lock(&loop->ts_lock);
  int rc = task_push(&loop->ts_head, &loop->ts_tail, cb, arg);
  if (rc == JSRT_OK) {
    atomic_fetch_add_explicit(&loop->ts_pending, 1, memory_order_relaxed);
  }
  pthread_mutex_unlock(&loop->ts_lock);
  if (rc == JSRT_OK) {
    loop_wake(loop);
  }
  return rc;
}

int jsrt_loop_flush_microtasks(jsrt_loop_t *loop) {
  if (loop == NULL) {
    return JSRT_ERR_INVALID;
  }
  return flush_microtasks_internal(loop);
}

int jsrt_loop_add_fd(jsrt_loop_t *loop, int fd, unsigned events, jsrt_fd_cb cb,
                     void *arg) {
  return jsrt_loop_add_fd_ex(loop, fd, events, JSRT_FD_KEEP_ALIVE, cb, arg);
}

int jsrt_loop_add_fd_ex(jsrt_loop_t *loop, int fd, unsigned events,
                        unsigned flags, jsrt_fd_cb cb, void *arg) {
  if (loop == NULL || cb == NULL || events == 0) {
    return JSRT_ERR_INVALID;
  }
  int rc = fd_ensure_capacity(loop, fd);
  if (rc != JSRT_OK) {
    return rc;
  }
  if (loop->fds[fd].in_use) {
    return JSRT_ERR_INVALID;
  }
  struct epoll_event event;
  memset(&event, 0, sizeof(event));
  event.events = epoll_mask(events);
  event.data.fd = fd;
  if (epoll_ctl(loop->epfd, EPOLL_CTL_ADD, fd, &event) != 0) {
    return JSRT_ERR_IO;
  }
  loop->fds[fd].cb = cb;
  loop->fds[fd].arg = arg;
  loop->fds[fd].events = events;
  loop->fds[fd].keep_alive = (flags & JSRT_FD_KEEP_ALIVE) != 0;
  loop->fds[fd].counts_alive = loop->fds[fd].keep_alive;
  loop->fds[fd].in_use = true;
  loop->fd_count++;
  if (loop->fds[fd].counts_alive) {
    loop->alive_fd_count++;
  }
  return JSRT_OK;
}

int jsrt_loop_update_fd(jsrt_loop_t *loop, int fd, unsigned events) {
  if (loop == NULL || fd < 0 || (size_t)fd >= loop->fd_cap) {
    return JSRT_ERR_INVALID;
  }
  jsrt_loop_fd_t *registration = &loop->fds[fd];
  if (!registration->in_use) {
    return JSRT_ERR_NOT_FOUND;
  }
  struct epoll_event event;
  memset(&event, 0, sizeof(event));
  if (events == 0) {
    /* Temporarily disable without losing the registration; a disabled fd must
     * not keep the loop alive. */
    if (epoll_ctl(loop->epfd, EPOLL_CTL_DEL, fd, NULL) != 0) {
      return JSRT_ERR_IO;
    }
    if (registration->counts_alive) {
      registration->counts_alive = false;
      loop->alive_fd_count--;
    }
    registration->events = 0;
    return JSRT_OK;
  }
  event.events = epoll_mask(events);
  event.data.fd = fd;
  const int op = registration->events == 0 ? EPOLL_CTL_ADD : EPOLL_CTL_MOD;
  if (epoll_ctl(loop->epfd, op, fd, &event) != 0) {
    return JSRT_ERR_IO;
  }
  if (!registration->counts_alive && registration->keep_alive) {
    registration->counts_alive = true;
    loop->alive_fd_count++;
  }
  registration->events = events;
  return JSRT_OK;
}

int jsrt_loop_remove_fd(jsrt_loop_t *loop, int fd) {
  if (loop == NULL || fd < 0 || (size_t)fd >= loop->fd_cap) {
    return JSRT_ERR_INVALID;
  }
  jsrt_loop_fd_t *registration = &loop->fds[fd];
  if (!registration->in_use) {
    return JSRT_ERR_NOT_FOUND;
  }
  if (registration->events != 0 &&
      epoll_ctl(loop->epfd, EPOLL_CTL_DEL, fd, NULL) != 0) {
    return JSRT_ERR_IO;
  }
  if (registration->counts_alive) {
    loop->alive_fd_count--;
  }
  memset(registration, 0, sizeof(*registration));
  loop->fd_count--;
  return JSRT_OK;
}

uint64_t jsrt_loop_add_timer(jsrt_loop_t *loop, int64_t delay_ms, int64_t repeat_ms,
                             jsrt_timer_cb cb, void *arg) {
  return jsrt_loop_add_timer_ex(loop, delay_ms, repeat_ms, true, cb, arg);
}

uint64_t jsrt_loop_add_timer_ex(jsrt_loop_t *loop, int64_t delay_ms,
                                int64_t repeat_ms, bool keep_alive,
                                jsrt_timer_cb cb, void *arg) {
  if (loop == NULL || cb == NULL || delay_ms < 0 || repeat_ms < 0) {
    return 0;
  }
  jsrt_loop_timer_t *timer = calloc(1, sizeof(*timer));
  if (timer == NULL) {
    return 0;
  }
  timer->deadline_ms = jsrt_loop_now_ms(loop) + delay_ms;
  timer->interval_ms = repeat_ms;
  timer->id = ++loop->next_timer_id;
  timer->seq = ++loop->timer_seq;
  timer->cb = cb;
  timer->arg = arg;
  timer->active = true;
  timer->keep_alive = keep_alive;
  if (timer_push(loop, timer) != JSRT_OK) {
    free(timer);
    return 0;
  }
  return timer->id;
}

int jsrt_loop_cancel_timer(jsrt_loop_t *loop, uint64_t timer_id) {
  if (loop == NULL || timer_id == 0) {
    return JSRT_ERR_INVALID;
  }
  for (size_t i = 0; i < loop->timer_len; i++) {
    jsrt_loop_timer_t *timer = loop->timers[i];
    if (timer->id == timer_id) {
      if (!timer->active) {
        return JSRT_ERR_NOT_FOUND;
      }
      timer->active = false;
      loop->active_timers--;
      if (timer->counts_alive) {
        timer->counts_alive = false;
        loop->alive_timers--;
      }
      loop->cancelled_timers++;
      return JSRT_OK;
    }
  }
  return JSRT_ERR_NOT_FOUND;
}

int jsrt_loop_timer_set_ref(jsrt_loop_t *loop, uint64_t timer_id,
                            bool keep_alive) {
  if (loop == NULL || timer_id == 0) {
    return JSRT_ERR_INVALID;
  }
  for (size_t i = 0; i < loop->timer_len; i++) {
    jsrt_loop_timer_t *timer = loop->timers[i];
    if (timer->id != timer_id) {
      continue;
    }
    if (!timer->active) {
      return JSRT_ERR_NOT_FOUND;
    }
    timer->keep_alive = keep_alive;
    if (keep_alive && !timer->counts_alive) {
      timer->counts_alive = true;
      loop->alive_timers++;
    } else if (!keep_alive && timer->counts_alive) {
      timer->counts_alive = false;
      loop->alive_timers--;
    }
    return JSRT_OK;
  }
  return JSRT_ERR_NOT_FOUND;
}
