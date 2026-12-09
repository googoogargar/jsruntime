/*
 * Internal runtime context.
 *
 * Owns the QuickJS runtime/context and the event loop. This header is internal
 * to the repository: it is not installed. Modules and tests include it
 * directly; the only installed runtime header is jsrt/loop.h.
 */
#ifndef JSRT_RUNTIME_CONTEXT_H
#define JSRT_RUNTIME_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "jsrt/loop.h"
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Internal-but-exported symbols.
 *
 * The runtime shared library is built with hidden visibility; context helpers
 * used by the in-tree test suite opt into default visibility through this
 * macro. They are not part of the supported embedding API. */
#if defined(_WIN32)
#define JSRT_INTERNAL_API
#elif defined(__GNUC__) || defined(__clang__)
#define JSRT_INTERNAL_API __attribute__((visibility("default")))
#else
#define JSRT_INTERNAL_API
#endif

typedef struct jsrt_context jsrt_context_t;
typedef struct jsrt_threadpool jsrt_threadpool_t;

/* Create a context: QuickJS runtime + context, event loop, and the precompiled
 * JavaScript bootstrap. Returns NULL on failure. */
JSRT_INTERNAL_API jsrt_context_t *jsrt_context_new(void);
JSRT_INTERNAL_API void jsrt_context_free(jsrt_context_t *context);

JSRT_INTERNAL_API JSRuntime *jsrt_context_runtime(const jsrt_context_t *context);
JSRT_INTERNAL_API JSContext *jsrt_context_js(const jsrt_context_t *context);
JSRT_INTERNAL_API jsrt_loop_t *jsrt_context_loop(jsrt_context_t *context);

/* The context-owned general thread pool (2 workers), created on first use. */
JSRT_INTERNAL_API jsrt_threadpool_t *jsrt_context_threadpool(jsrt_context_t *context);

/* Evaluate a classic script in the global scope. Returns 0 on success and -1
 * on failure; a thrown exception is printed to stderr. */
JSRT_INTERNAL_API int jsrt_context_eval(jsrt_context_t *context, const char *filename,
                      const char *source);

/* Evaluate and return the completion value (caller owns it). On failure the
 * exception is printed and JS_UNDEFINED is returned. */
JSRT_INTERNAL_API JSValue jsrt_context_eval_value(jsrt_context_t *context, const char *filename,
                                const char *source);

/* Run the event loop until no work is left. Returns 0, or -1 if a microtask
 * raised an uncaught exception. */
JSRT_INTERNAL_API int jsrt_context_run(jsrt_context_t *context);

/* Print and clear the pending exception (if any), storing a copy of the
 * message as the context's last error. */
JSRT_INTERNAL_API void jsrt_context_dump_exception(jsrt_context_t *context);

/* Message of the most recent uncaught exception or unhandled rejection
 * (borrowed; owned by the context). NULL when nothing failed. */
JSRT_INTERNAL_API const char *jsrt_context_last_error(const jsrt_context_t *context);

/* Forget the stored error message. */
JSRT_INTERNAL_API void jsrt_context_clear_error(jsrt_context_t *context);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* JSRT_RUNTIME_CONTEXT_H */
