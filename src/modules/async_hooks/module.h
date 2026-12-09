/* node:async_hooks builtin module (internal install hook). */
#ifndef JSRT_MODULES_ASYNC_HOOKS_H
#define JSRT_MODULES_ASYNC_HOOKS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_async_hooks_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
