/* node:readline/promises builtin module (internal install hook). */
#ifndef JSRT_MODULES_READLINE_PROMISES_H
#define JSRT_MODULES_READLINE_PROMISES_H
#include "context.h"
#ifdef __cplusplus
extern "C" {
#endif
JSRT_INTERNAL_API int jsrt_readline_promises_install(jsrt_context_t *context);
#ifdef __cplusplus
}
#endif
#endif
