/* node:module_transform builtin module (internal install hook). */
#ifndef JSRT_MODULES_MODULE_TRANSFORM_H
#define JSRT_MODULES_MODULE_TRANSFORM_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

JSRT_INTERNAL_API int jsrt_module_transform_install(jsrt_context_t *context);

#ifdef __cplusplus
}
#endif

#endif
