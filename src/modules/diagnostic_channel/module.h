/* node:diagnostic_channel builtin module (internal install hook). */
#ifndef JSRT_MODULES_DIAGNOSTIC_CHANNEL_H
#define JSRT_MODULES_DIAGNOSTIC_CHANNEL_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_diagnostic_channel_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
