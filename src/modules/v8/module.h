/* node:v8 builtin module (internal install hook). */
#ifndef JSRT_MODULES_V8_H
#define JSRT_MODULES_V8_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_v8_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
