/*
 * Event loop semantics tests.
 *
 * These run on the Linux host build and cover the contracts that every module
 * depends on: nextTick/microtask/timer ordering, periodic timers, epoll fd
 * readiness, cross-thread wakeups and uncaught microtask exceptions.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "context.h"
#include "jsrt/loop.h"
#include "quickjs.h"

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    printf("ok - %s\n", what);
  } else {
    printf("not ok - %s\n", what);
    failures++;
  }
}

static char *eval_cstring(jsrt_context_t *context, const char *source) {
  JSContext *ctx = jsrt_context_js(context);
  JSValue value = jsrt_context_eval_value(context, "test.js", source);
  if (JS_IsException(value) || !JS_IsString(value)) {
    JS_FreeValue(ctx, value);
    return NULL;
  }
  const char *cstr = JS_ToCString(ctx, value);
  char *copy = cstr != NULL ? strdup(cstr) : NULL;
  if (cstr != NULL) {
    JS_FreeCString(ctx, cstr);
  }
  JS_FreeValue(ctx, value);
  return copy;
}

/* ------------------------------------------------------------------------- */

static void mark_next_tick(void *arg) {
  jsrt_context_t *context = arg;
  (void)jsrt_context_eval(context, "tick.js", "globalThis.__mark('tick-1')");
}

static void mark_timer(jsrt_loop_t *loop, void *arg) {
  (void)loop;
  jsrt_context_t *context = arg;
  (void)jsrt_context_eval(context, "timer.js", "globalThis.__mark('timer-1')");
}

static void test_ordering(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);

  char *version = eval_cstring(context, "globalThis.__jsrt_version__");
  check(version != NULL && strcmp(version, "0.1.0") == 0,
        "bootstrap installed the version marker");
  free(version);

  check(jsrt_context_eval(context, "setup.js",
                          "globalThis.__order = [];"
                          "globalThis.__mark = (s) => __order.push(s);"
                          "Promise.resolve().then(() => __mark('microtask-1'));"
                          "queueMicrotask(() => __mark('microtask-2'));") == 0,
        "promise and queueMicrotask callbacks scheduled");

  check(jsrt_loop_next_tick(loop, mark_next_tick, context) == JSRT_OK,
        "nextTick queued");
  check(jsrt_loop_add_timer(loop, 0, 0, mark_timer, context) != 0, "timer queued");

  check(jsrt_context_run(context) == 0, "loop drained all work");
  char *order = eval_cstring(context, "__order.join(',')");
  check(order != NULL && strcmp(order, "tick-1,microtask-1,microtask-2,timer-1") == 0,
        "nextTick runs before microtasks, microtasks before timers");
  if (order != NULL) {
    printf("  order: %s\n", order);
  }
  free(order);
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

typedef struct {
  int count;
  uint64_t id;
} repeat_state;

static void repeat_callback(jsrt_loop_t *loop, void *arg) {
  repeat_state *state = arg;
  state->count++;
  if (state->count == 3) {
    check(jsrt_loop_cancel_timer(loop, state->id) == JSRT_OK,
          "periodic timer cancelled from its own callback");
  }
}

static void test_periodic_timer(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for periodic timer test");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);
  repeat_state state = {0, 0};
  state.id = jsrt_loop_add_timer(loop, 1, 1, repeat_callback, &state);
  check(state.id != 0, "periodic timer created");
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK, "loop ran");
  check(state.count == 3, "periodic timer fired exactly three times");
  check(!jsrt_loop_is_alive(loop), "loop has no pending work after cancel");
  check(jsrt_loop_cancel_timer(loop, state.id) == JSRT_ERR_NOT_FOUND,
        "cancelling a finished timer reports not-found");
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

typedef struct {
  int calls;
  char byte;
} io_state;

static void on_readable(jsrt_loop_t *loop, int fd, unsigned events, void *arg) {
  io_state *state = arg;
  state->calls++;
  check((events & JSRT_IO_READ) != 0, "JSRT_IO_READ reported for readable fd");
  ssize_t n = read(fd, &state->byte, 1);
  check(n == 1, "read callback consumed one byte");
  check(jsrt_loop_remove_fd(loop, fd) == JSRT_OK, "fd removed inside callback");
}

static void test_fd_readiness(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for fd test");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);
  int fds[2];
  check(pipe(fds) == 0, "pipe created");
  io_state state = {0, 0};
  check(jsrt_loop_add_fd(loop, fds[0], JSRT_IO_READ, on_readable, &state) == JSRT_OK,
        "read end registered with epoll");
  check(write(fds[1], "x", 1) == 1, "byte written to pipe");
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK, "loop ran for fd event");
  check(state.calls == 1, "read callback invoked exactly once");
  check(state.byte == 'x', "read callback saw the written byte");
  check(!jsrt_loop_is_alive(loop), "loop empty after fd removal");
  close(fds[0]);
  close(fds[1]);
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

typedef struct {
  jsrt_loop_t *loop;
  atomic_int executed;
} thread_state;

static void cross_thread_task(void *arg) {
  thread_state *state = arg;
  atomic_store(&state->executed, 1);
}

static void *poster_thread(void *arg) {
  thread_state *state = arg;
  usleep(20 * 1000);
  int rc = jsrt_loop_post_threadsafe(state->loop, cross_thread_task, state);
  (void)rc;
  return NULL;
}

static void keepalive_timer(jsrt_loop_t *loop, void *arg) {
  (void)loop;
  (void)arg;
}

static void test_threadsafe_post(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for thread-safe post test");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);
  thread_state state;
  state.loop = loop;
  atomic_init(&state.executed, 0);
  check(jsrt_loop_add_timer(loop, 120, 0, keepalive_timer, NULL) != 0,
        "keepalive timer scheduled");

  pthread_t thread;
  check(pthread_create(&thread, NULL, poster_thread, &state) == 0, "poster thread started");
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK, "loop ran while waiting for thread");
  pthread_join(thread, NULL);
  check(atomic_load(&state.executed) == 1,
        "task posted from another thread executed on the loop thread");
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

static void stop_callback(jsrt_loop_t *loop, void *arg) {
  (void)arg;
  jsrt_loop_stop(loop);
}

static void test_stop(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for stop test");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);
  check(jsrt_loop_add_timer(loop, 0, 0, stop_callback, NULL) != 0, "stopping timer added");
  check(jsrt_loop_add_timer(loop, 60000, 0, keepalive_timer, NULL) != 0,
        "long timer added to keep loop alive");
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK, "loop stopped by callback");
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

static void test_uncaught_microtask_exception(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for exception test");
  if (context == NULL) {
    return;
  }
  check(jsrt_context_eval(context, "boom.js",
                          "Promise.resolve().then(() => { throw new Error('boom'); });") == 0,
        "throwing microtask scheduled");
  check(jsrt_context_run(context) == -1,
        "uncaught microtask exception propagates out of the loop");
  jsrt_context_free(context);
}

int main(void) {
  test_ordering();
  test_periodic_timer();
  test_fd_readiness();
  test_threadsafe_post();
  test_stop();
  test_uncaught_microtask_exception();

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all event loop tests passed\n");
  return 0;
}
