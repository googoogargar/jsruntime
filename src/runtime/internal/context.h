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
typedef struct jsrt_shadow_realm jsrt_shadow_realm;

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

/* Format an exception/rejection JS value as "Name: message\n<stack>".
 * Returns a malloc'd string (caller frees), or NULL on allocation failure. */
JSRT_INTERNAL_API char *jsrt_context_format_exception(JSContext *ctx,
                                                      JSValueConst value);

/* --- ShadowRealm support ------------------------------------------------- */

/* The runtime context that owns a JavaScript context (main or realm). */
JSRT_INTERNAL_API jsrt_context_t *jsrt_context_owner(JSContext *js_ctx);

/* Track a realm's JSContext so it is freed at safe points; registering also
 * makes it discoverable for teardown. */
JSRT_INTERNAL_API void jsrt_context_track_realm(jsrt_context_t *context,
                                                JSContext *realm_ctx);

/* Queue a realm context for deferred destruction (called from GC finalizers,
 * where freeing a context is not safe). */
JSRT_INTERNAL_API void jsrt_context_queue_dead_realm(jsrt_context_t *context,
                                                     JSContext *realm_ctx);

/* Free queued realm contexts and detach them from the live set. */
JSRT_INTERNAL_API void jsrt_context_collect_realms(jsrt_context_t *context);

/* Create and track a new realm JSContext on the same runtime (used by
 * ShadowRealm and vm). Returns NULL on failure. */
JSRT_INTERNAL_API JSContext *jsrt_context_create_realm(jsrt_context_t *context);

/* --- Cleanup hooks ------------------------------------------------------- */

typedef void (*jsrt_cleanup_fn)(void *arg);

/* Register a callback run during jsrt_context_free(), before the event loop is
 * destroyed. Used by modules that keep per-context native state (timers,
 * pending native callbacks, ...). */
JSRT_INTERNAL_API void jsrt_context_add_cleanup(jsrt_context_t *context,
                                                jsrt_cleanup_fn fn, void *arg);

/* --- Process exit -------------------------------------------------------- */

/* Request process termination with an exit code: stops the loop. */
JSRT_INTERNAL_API void jsrt_context_request_exit(jsrt_context_t *context,
                                                 int exit_code);
JSRT_INTERNAL_API bool jsrt_context_exit_requested(const jsrt_context_t *context);
JSRT_INTERNAL_API int jsrt_context_exit_code(const jsrt_context_t *context);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* JSRT_RUNTIME_CONTEXT_H */
