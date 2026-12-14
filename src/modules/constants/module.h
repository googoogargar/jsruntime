/* node:constants builtin module (internal install hook). */
#ifndef JSRT_MODULES_CONSTANTS_H
#define JSRT_MODULES_CONSTANTS_H
#include "context.h"
#ifdef __cplusplus
extern "C" {
#endif
JSRT_INTERNAL_API int jsrt_constants_install(jsrt_context_t *context);
#ifdef __cplusplus
}
#endif
#endif
