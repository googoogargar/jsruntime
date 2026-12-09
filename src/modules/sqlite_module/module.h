/* node:sqlite builtin module (internal install hook). */
#ifndef JSRT_MODULES_SQLITE_MODULE_H
#define JSRT_MODULES_SQLITE_MODULE_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_sqlite_module_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
