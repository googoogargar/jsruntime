/*
 * General purpose thread pool (2 workers).
 *
 * Work is executed on the two pool threads; completion callbacks are delivered
 * on the event loop through a self-pipe registered with epoll (the pool owns
 * the pipe, the loop only watches it). Workers attach to the JVM once a
 * JavaVM has been registered, so every pool thread has a valid JNIEnv it can
 * reuse (crypto, dns, sqlite, zlib, N-API work).
 *
 * This header is internal to the repository; the only installed runtime header
 * is jsrt/loop.h.
 */
#ifndef JSRT_THREADPOOL_H
#define JSRT_THREADPOOL_H

#include <stddef.h>

#include "jsrt/loop.h"

#ifdef __cplusplus
extern "C" {
#endif

#define JSRT_THREADPOOL_SIZE 2

typedef struct jsrt_threadpool jsrt_threadpool_t;

/* Completion status values. */
#define JSRT_THREADPOOL_OK 0
#define JSRT_THREADPOOL_CANCELLED 1

/* Runs on a pool thread. Must not touch JavaScript or the loop. */
typedef void (*jsrt_threadpool_work_cb)(void *arg);

/* Runs on the loop thread after the work callback returned. */
typedef void (*jsrt_threadpool_after_cb)(void *arg, int status);

/* Create a pool bound to loop. Returns NULL on failure. */
jsrt_threadpool_t *jsrt_threadpool_new(jsrt_loop_t *loop);

/* Stop the workers and release the pool. Blocks until running work finishes.
 * Pending completion callbacks are discarded, so call this only when the loop
 * is no longer running. Must not be called from a pool thread. */
void jsrt_threadpool_free(jsrt_threadpool_t *pool);

size_t jsrt_threadpool_size(void);

/* Queue work. Returns JSRT_OK, JSRT_ERR_NOMEM or JSRT_ERR_STATE (shut down). */
int jsrt_threadpool_submit(jsrt_threadpool_t *pool, jsrt_threadpool_work_cb work,
                           jsrt_threadpool_after_cb after, void *arg);

/* Number of queued (not yet started) work items. */
size_t jsrt_threadpool_pending(const jsrt_threadpool_t *pool);

/* --- JNI ----------------------------------------------------------------- */

/* Register the JavaVM whose threads the workers attach to. May be called after
 * the pool was created; workers attach lazily on their next work item. */
int jsrt_threadpool_set_java_vm(jsrt_threadpool_t *pool, void *java_vm);

/* JNIEnv* of worker `index`, or NULL when not attached (no VM / not yet
 * attached). Safe to call from the loop thread. */
void *jsrt_threadpool_worker_env(jsrt_threadpool_t *pool, size_t index);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* JSRT_THREADPOOL_H */
