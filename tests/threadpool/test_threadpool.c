/*
 * General thread pool tests: concurrency, loop-thread completion delivery,
 * JNI env bookkeeping (without a VM) and shutdown semantics.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "context.h"
#include "internal/threadpool.h"
#include "jsrt/loop.h"

static int failures;

static void check(bool condition, const char *what) {
  if (condition) {
    printf("ok - %s\n", what);
  } else {
    printf("not ok - %s\n", what);
    failures++;
  }
}

/* ------------------------------------------------------------------------- */

typedef struct {
  jsrt_loop_t *loop;
  pthread_t loop_thread;
  atomic_int started;
  atomic_int completions;
  atomic_int ok_statuses;
  atomic_int after_on_loop;
  atomic_int loop_timed_out;
  pthread_t work_threads[2];
} concurrent_state;

typedef struct {
  concurrent_state *state;
  int index;
} work_item;

static void concurrent_work(void *arg) {
  work_item *item = arg;
  concurrent_state *state = item->state;
  atomic_fetch_add(&state->started, 1);
  /* Both tasks must be running at the same time: this only completes
   * quickly when the pool really has two workers. */
  for (int i = 0; i < 500 && atomic_load(&state->started) < 2; i++) {
    usleep(1000);
  }
  state->work_threads[item->index] = pthread_self();
}

static void concurrent_after(void *arg, int status) {
  work_item *item = arg;
  concurrent_state *state = item->state;
  if (status == JSRT_THREADPOOL_OK) {
    atomic_fetch_add(&state->ok_statuses, 1);
  }
  if (pthread_equal(pthread_self(), state->loop_thread)) {
    atomic_fetch_add(&state->after_on_loop, 1);
  }
  if (atomic_fetch_add(&state->completions, 1) + 1 == 2) {
    jsrt_loop_stop(state->loop);
  }
}

static void loop_timeout(jsrt_loop_t *loop, void *arg) {
  (void)loop;
  concurrent_state *state = arg;
  atomic_store(&state->loop_timed_out, 1);
  jsrt_loop_stop(state->loop);
}

static void test_concurrent_workers(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);
  jsrt_threadpool_t *pool = jsrt_context_threadpool(context);
  check(pool != NULL, "context provides the general thread pool");
  check(pool == jsrt_context_threadpool(context), "pool is created once and cached");
  check(jsrt_threadpool_size() == 2, "pool size is 2");

  concurrent_state state;
  memset(&state, 0, sizeof(state));
  state.loop = loop;
  state.loop_thread = pthread_self();
  atomic_init(&state.started, 0);
  atomic_init(&state.completions, 0);
  atomic_init(&state.ok_statuses, 0);
  atomic_init(&state.after_on_loop, 0);
  atomic_init(&state.loop_timed_out, 0);

  work_item items[2] = {{&state, 0}, {&state, 1}};
  check(jsrt_threadpool_submit(pool, concurrent_work, concurrent_after, &items[0]) ==
            JSRT_OK,
        "first work item submitted");
  check(jsrt_threadpool_submit(pool, concurrent_work, concurrent_after, &items[1]) ==
            JSRT_OK,
        "second work item submitted");

  check(jsrt_loop_add_timer(loop, 5000, 0, loop_timeout, &state) != 0,
        "watchdog timer armed");
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK, "loop ran");
  check(!atomic_load(&state.loop_timed_out), "no watchdog timeout");
  check(atomic_load(&state.completions) == 2, "both completions delivered");
  check(atomic_load(&state.ok_statuses) == 2, "both completions report success");
  check(atomic_load(&state.after_on_loop) == 2, "after callbacks run on the loop thread");
  check(!pthread_equal(state.work_threads[0], state.loop_thread),
        "work does not run on the loop thread");
  check(!pthread_equal(state.work_threads[0], state.work_threads[1]),
        "two distinct pool threads executed the work");

  check(jsrt_threadpool_worker_env(pool, 0) == NULL,
        "no JNIEnv without a registered JavaVM");
  check(jsrt_threadpool_worker_env(pool, JSRT_THREADPOOL_SIZE) == NULL,
        "out-of-range worker index reported as NULL");
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

static atomic_int shutdown_ran;

static void slow_work(void *arg) {
  (void)arg;
  usleep(20 * 1000);
  atomic_fetch_add(&shutdown_ran, 1);
}

static void test_shutdown_drains_queue(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for shutdown test");
  if (context == NULL) {
    return;
  }
  jsrt_threadpool_t *pool = jsrt_threadpool_new(jsrt_context_loop(context));
  check(pool != NULL, "standalone pool created");
  atomic_init(&shutdown_ran, 0);
  for (int i = 0; i < 3; i++) {
    check(jsrt_threadpool_submit(pool, slow_work, NULL, NULL) == JSRT_OK,
          "work submitted before shutdown");
  }
  jsrt_threadpool_free(pool);
  check(atomic_load(&shutdown_ran) == 3,
        "queued work finished before the pool shut down");
  check(jsrt_threadpool_submit(NULL, slow_work, NULL, NULL) == JSRT_ERR_INVALID,
        "NULL pool rejected");
  check(jsrt_threadpool_submit(NULL, NULL, NULL, NULL) == JSRT_ERR_INVALID,
        "NULL work callback rejected");
  jsrt_context_free(context);
}

/* ------------------------------------------------------------------------- */

static atomic_int quick_delivered;

static void quick_work(void *arg) {
  (void)arg;
  usleep(10 * 1000);
}

static void quick_after(void *arg, int status) {
  (void)arg;
  (void)status;
  atomic_store(&quick_delivered, 1);
}

static void test_loop_lifetime(void) {
  jsrt_context_t *context = jsrt_context_new();
  check(context != NULL, "context created for loop lifetime test");
  if (context == NULL) {
    return;
  }
  jsrt_loop_t *loop = jsrt_context_loop(context);
  jsrt_threadpool_t *pool = jsrt_context_threadpool(context);
  check(pool != NULL, "pool exists");

  /* An idle pool must not keep the process alive: its completion pipe is
   * registered with epoll, but without the keep-alive flag. */
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK,
        "loop returns immediately with an idle pool");
  check(!jsrt_loop_is_alive(loop), "idle pool does not keep the loop alive");

  /* Pending work does keep the loop alive until its completion is delivered. */
  atomic_init(&quick_delivered, 0);
  check(jsrt_threadpool_submit(pool, quick_work, quick_after, NULL) == JSRT_OK,
        "work submitted without timers or fds");
  check(jsrt_loop_run(loop, JSRT_RUN_DEFAULT) == JSRT_OK,
        "loop waited for the pending work item");
  check(atomic_load(&quick_delivered) == 1, "completion delivered before loop exit");
  check(!jsrt_loop_is_alive(loop), "loop is idle again after the completion");
  jsrt_context_free(context);
}

int main(void) {
  test_concurrent_workers();
  test_shutdown_drains_queue();
  test_loop_lifetime();

  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all thread pool tests passed\n");
  return 0;
}
