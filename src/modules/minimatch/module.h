/* minimatch builtin module (bundled npm dependency, internal install hook). */
#ifndef JSRT_MODULES_MINIMATCH_H
#define JSRT_MODULES_MINIMATCH_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_minimatch_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
