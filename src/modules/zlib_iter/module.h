/* node:zlib/iter builtin module (internal install hook). */
#ifndef JSRT_MODULES_ZLIB_ITER_H
#define JSRT_MODULES_ZLIB_ITER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_zlib_iter_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
