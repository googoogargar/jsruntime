/* acorn builtin module (bundled npm dependency, internal install hook). */
#ifndef JSRT_MODULES_ACORN_H
#define JSRT_MODULES_ACORN_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_acorn_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
