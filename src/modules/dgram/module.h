/* node:dgram builtin module (internal install hook). */
#ifndef JSRT_MODULES_DGRAM_H
#define JSRT_MODULES_DGRAM_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_dgram_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
