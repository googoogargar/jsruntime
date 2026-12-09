/* node:http builtin module (internal install hook). */
#ifndef JSRT_MODULES_HTTP_H
#define JSRT_MODULES_HTTP_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_http_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
