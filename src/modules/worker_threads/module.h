/* node:worker_threads builtin module (internal install hook). */
#ifndef JSRT_MODULES_WORKER_THREADS_H
#define JSRT_MODULES_WORKER_THREADS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_worker_threads_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
