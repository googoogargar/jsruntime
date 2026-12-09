/*
 * JSRuntime event loop interface.
 *
 * This is the only public header added by the runtime on top of the QuickJS
 * API. Subprojects (thread pool, net, fs, http, ...) use it to integrate with
 * the single-threaded event loop that owns epoll, timers and the nextTick /
 * microtask queues.
 *
 * Thread affinity: every function may be called from the loop thread. The only
 * functions that are safe to call from another thread are
 * jsrt_loop_post_threadsafe() and jsrt_loop_stop_from_thread(); they wake the
 * loop through a self-pipe registered with epoll.
 *
 * Callback execution order inside one loop iteration:
 *   1. nextTick queue (FIFO, drained completely)
 *   2. microtask queue (QuickJS jobs, e.g. promise reactions)
 *   3. due timers (deadline order)
 *   I/O callbacks are dispatched between (1)/(2) and (3), and the nextTick and
 *   microtask queues are flushed after every callback so that JavaScript never
 *   observes a partially drained queue.
 */
#ifndef JSRT_LOOP_H
#define JSRT_LOOP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Public API visibility: libruntime is built with hidden visibility, so the
 * exported surface is declared explicitly. */
#if defined(_WIN32)
#  define JSRT_API
#elif defined(__GNUC__) || defined(__clang__)
#  define JSRT_API __attribute__((visibility("default")))
#else
#  define JSRT_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct JSContext JSContext;
typedef struct JSRuntime JSRuntime;
typedef struct jsrt_loop jsrt_loop_t;

/* I/O events passed to jsrt_fd_cb. */
#define JSRT_IO_READ 0x01u
#define JSRT_IO_WRITE 0x02u
#define JSRT_IO_ERROR 0x04u
#define JSRT_IO_HANGUP 0x08u

/* Registration flag: the fd keeps the loop alive (default for add_fd). */
#define JSRT_FD_KEEP_ALIVE 0x01u

typedef enum jsrt_status {
  JSRT_OK = 0,
  JSRT_ERR_INVALID = -1,  /* invalid argument */
  JSRT_ERR_NOMEM = -2,    /* allocation failure */
  JSRT_ERR_IO = -3,       /* epoll/pipe/socket failure */
  JSRT_ERR_STATE = -4,    /* loop already running or re-entered */
  JSRT_ERR_NOT_FOUND = -5 /* unknown handle */
} jsrt_status;

/* How long jsrt_loop_run() keeps running. */
typedef enum jsrt_run_mode {
  JSRT_RUN_DEFAULT = 0, /* until the loop has no pending work or is stopped */
  JSRT_RUN_ONCE = 1,    /* run exactly one iteration */
  JSRT_RUN_NOWAIT = 2   /* one iteration without blocking in epoll */
} jsrt_run_mode;

/* A nextTick-style task. Always runs before microtasks and I/O. */
typedef void (*jsrt_task_cb)(void *arg);

/* An I/O readiness callback. */
typedef void (*jsrt_fd_cb)(jsrt_loop_t *loop, int fd, unsigned events, void *arg);

/* A timer callback. Repeat timers re-arm before the callback runs, so they can
 * be cancelled from inside the callback. */
typedef void (*jsrt_timer_cb)(jsrt_loop_t *loop, void *arg);

/* ------------------------------------------------------------------------- */
/* Lifetime                                                                   */
/* ------------------------------------------------------------------------- */

/* Create a loop bound to a QuickJS runtime/context. JSContext may be NULL if
 * the caller never uses microtasks (tests of the raw loop), but the runtime is
 * required. Returns NULL on failure. */
JSRT_API jsrt_loop_t *jsrt_loop_new(JSRuntime *rt, JSContext *ctx);
JSRT_API void jsrt_loop_free(jsrt_loop_t *loop);

JSRT_API JSContext *jsrt_loop_context(const jsrt_loop_t *loop);

/* Run the loop. Returns JSRT_OK on normal termination, a negative
 * jsrt_status on error (for example an uncaught JavaScript exception raised by
 * a microtask; the exception remains set on the context). */
JSRT_API int jsrt_loop_run(jsrt_loop_t *loop, jsrt_run_mode mode);

/* Ask the loop to return as soon as the current callback completes. Safe to
 * call from a callback and from other threads. */
JSRT_API void jsrt_loop_stop(jsrt_loop_t *loop);

/* True when the loop still has tasks, timers, keep-alive file descriptors,
 * pending microtasks or outstanding references. */
JSRT_API bool jsrt_loop_is_alive(const jsrt_loop_t *loop);

/* Reference counting for asynchronous requests that do not own a keep-alive
 * fd (thread pool work, in-flight DNS lookups, ...). While the count is above
 * zero the loop keeps running. Both calls must be made from the loop thread. */
JSRT_API void jsrt_loop_ref(jsrt_loop_t *loop);
JSRT_API void jsrt_loop_unref(jsrt_loop_t *loop);

/* Monotonic clock used for timers, in milliseconds. */
JSRT_API int64_t jsrt_loop_now_ms(const jsrt_loop_t *loop);

/* ------------------------------------------------------------------------- */
/* Tasks and microtasks                                                       */
/* ------------------------------------------------------------------------- */

/* Queue a nextTick task on the loop thread. */
JSRT_API int jsrt_loop_next_tick(jsrt_loop_t *loop, jsrt_task_cb cb, void *arg);

/* Queue a task from another thread. Takes the loop lock, appends the task and
 * wakes epoll through the loop self-pipe. */
JSRT_API int jsrt_loop_post_threadsafe(jsrt_loop_t *loop, jsrt_task_cb cb, void *arg);

/* Run pending QuickJS jobs (promise reactions etc.). Normally called by
 * jsrt_loop_run(); exposed for embedders that drive the context manually. */
JSRT_API int jsrt_loop_flush_microtasks(jsrt_loop_t *loop);

/* ------------------------------------------------------------------------- */
/* File descriptors                                                           */
/* ------------------------------------------------------------------------- */

/* Register fd for level-triggered readiness. The loop does not own fd and will
 * not close it. Returns JSRT_OK or a negative jsrt_status. */
JSRT_API int jsrt_loop_add_fd(jsrt_loop_t *loop, int fd, unsigned events, jsrt_fd_cb cb,
                     void *arg);

/* Like jsrt_loop_add_fd(), with explicit flags (JSRT_FD_KEEP_ALIVE). Internal
 * plumbing such as the thread pool completion pipe registers without the flag
 * so it cannot keep the process alive. */
JSRT_API int jsrt_loop_add_fd_ex(jsrt_loop_t *loop, int fd, unsigned events,
                        unsigned flags, jsrt_fd_cb cb, void *arg);

/* Change the event mask of a registered fd. events may be 0 to temporarily
 * disable readiness notification without removing the registration. */
JSRT_API int jsrt_loop_update_fd(jsrt_loop_t *loop, int fd, unsigned events);

/* Unregister fd. */
JSRT_API int jsrt_loop_remove_fd(jsrt_loop_t *loop, int fd);

/* ------------------------------------------------------------------------- */
/* Timers                                                                     */
/* ------------------------------------------------------------------------- */

/* Add a timer. delay_ms is relative to now. repeat_ms > 0 makes the timer
 * periodic; the next deadline is computed when the callback runs. Returns a
 * non-zero timer id, or 0 on failure. */
JSRT_API uint64_t jsrt_loop_add_timer(jsrt_loop_t *loop, int64_t delay_ms, int64_t repeat_ms,
                             jsrt_timer_cb cb, void *arg);

/* Like jsrt_loop_add_timer(), with an explicit keep-alive flag. Unref'd timers
 * still fire while the loop runs for other work, but never keep it alive
 * (Node.js Timeout#unref semantics). */
JSRT_API uint64_t jsrt_loop_add_timer_ex(jsrt_loop_t *loop, int64_t delay_ms,
                                int64_t repeat_ms, bool keep_alive,
                                jsrt_timer_cb cb, void *arg);

/* Change whether an active timer keeps the loop alive (Timeout#ref/unref). */
JSRT_API int jsrt_loop_timer_set_ref(jsrt_loop_t *loop, uint64_t timer_id,
                            bool keep_alive);

/* Cancel a timer. Cancelling an already-fired or unknown id returns
 * JSRT_ERR_NOT_FOUND. */
JSRT_API int jsrt_loop_cancel_timer(jsrt_loop_t *loop, uint64_t timer_id);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* JSRT_LOOP_H */
