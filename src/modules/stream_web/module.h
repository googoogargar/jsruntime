/* node:stream/web builtin module (internal install hook). */
#ifndef JSRT_MODULES_STREAM_WEB_H
#define JSRT_MODULES_STREAM_WEB_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_stream_web_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
