/* node:child_process builtin module (internal install hook). */
#ifndef JSRT_MODULES_CHILD_PROCESS_H
#define JSRT_MODULES_CHILD_PROCESS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_child_process_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
