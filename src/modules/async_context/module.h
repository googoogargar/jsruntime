/* node:async_context builtin module (internal install hook). */
#ifndef JSRT_MODULES_ASYNC_CONTEXT_H
#define JSRT_MODULES_ASYNC_CONTEXT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_async_context_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
